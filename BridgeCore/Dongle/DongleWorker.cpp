#include "DongleWorker.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "../Common/Logger.h"

namespace Bridge {

namespace {

// Cap on how many same-source jobs are processed in one go. With the vocoder
// chips pinned to a profile each (see DongleSet) a batch no longer costs a
// profile switch, so this only trades latency against how much the pipelined
// chip protocol can overlap. (100 was tried in the single-chip days and was
// worse in live use; 25 stays.)
constexpr size_t kMaxBatchSize = 25;

// Deep enough to hold ~20 s of audio at 50 frames/s, so a slow patch (network
// AMBE server hiccup) delays audio instead of dropping it.
constexpr size_t kJobQueueCapacity = 1000;

bool IsAmbe(AudioFormat format) {
    return format == AudioFormat::DStar || format == AudioFormat::YsfVdMode1 || format == AudioFormat::YsfVdMode2 ||
           format == AudioFormat::Dmr;
}

VocoderProfile ProfileFor(AudioFormat format) {
    switch (format) {
        case AudioFormat::DStar: return VocoderProfile::DStar;
        case AudioFormat::YsfVdMode1:
        case AudioFormat::Dmr: return VocoderProfile::YsfVdMode1;
        case AudioFormat::YsfVdMode2: return VocoderProfile::YsfVdMode2;
        case AudioFormat::M17:
        case AudioFormat::Pcm: break;
    }
    return VocoderProfile::DStar;
}

int ChannelBitsFor(AudioFormat format) {
    switch (format) {
        case AudioFormat::DStar: return Ambe3000::kDStarChannelBits;
        case AudioFormat::YsfVdMode1:
        case AudioFormat::Dmr: return Ambe3000::kYsfVdMode1ChannelBits;
        case AudioFormat::YsfVdMode2: return Ambe3000::kYsfVdMode2ChannelBits;
        case AudioFormat::M17:
        case AudioFormat::Pcm: break;
    }
    return 0;
}

// The format a destination link is sent in.
AudioFormat DestFormat(Link link) {
    switch (link) {
        case Link::DStar: return AudioFormat::DStar;
        case Link::Ysf: return kYsfTransmitProfile == VocoderProfile::YsfVdMode2 ? AudioFormat::YsfVdMode2
                                                                                  : AudioFormat::YsfVdMode1;
        case Link::M17: return AudioFormat::M17;
        case Link::EchoLink:
        case Link::AllStar: return AudioFormat::Pcm;
        case Link::Dmr: return AudioFormat::Dmr;
    }
    return AudioFormat::DStar;
}

// Standard "no speech" frame of each destination format, used to close a
// transmission and to stand in for a frame whose transcode failed.
ByteBuffer SilenceFor(Link link) {
    switch (link) {
        case Link::DStar: return {0x9E, 0x8D, 0x32, 0x88, 0x26, 0x1A, 0x3F, 0x61, 0xE8};
        case Link::Ysf: return ByteBuffer(DestFormat(Link::Ysf) == AudioFormat::YsfVdMode2 ? 7 : 9, 0x00);
        case Link::M17: return {0x01, 0x00, 0x09, 0x43, 0x9C, 0xE4, 0x21, 0x08}; // Codec 2 3200 silence (as mrefd sends)
        case Link::EchoLink:
        case Link::AllStar: return ByteBuffer(kPcmFrameBytes, 0x00);
        // AMBE+2 "no speech" frame in on-air bit order (a = 0xF00292, b = 0x0E0B20, c = 0)
        case Link::Dmr: return {0xF0, 0x02, 0x92, 0x1C, 0x16, 0x40, 0x00, 0x00, 0x00};
    }
    return {};
}

void ApplyGain(PcmSamples& pcm, int tenthsDb) {
    if (tenthsDb == 0) return;
    const double gain = std::pow(10.0, tenthsDb / 200.0); // tenths of dB -> amplitude ratio
    for (int16_t& sample : pcm) {
        double v = sample * gain;
        sample = static_cast<int16_t>(v > 32767.0 ? 32767 : (v < -32768.0 ? -32768 : std::lround(v)));
    }
}

} // namespace

DongleWorker::DongleWorker(DongleSet& dongles) : m_dongles(dongles), m_jobs(kJobQueueCapacity) {}

void DongleWorker::SetResultCallback(ResultCallback callback) {
    m_resultCallback = std::move(callback);
}

void DongleWorker::SetGainDb(Link dest, double gainDb) {
    gainDb = std::max(-20.0, std::min(24.0, gainDb));
    m_gainTenthsDb[static_cast<int>(dest)] = static_cast<int>(std::lround(gainDb * 10.0));
}

void DongleWorker::Submit(TranscodeJob job) {
    m_jobs.Push(std::move(job));
}

void DongleWorker::RunLoop() {
    using namespace std::chrono_literals;
    constexpr Link kAllLinks[kLinkCount] = {Link::DStar, Link::Ysf, Link::M17, Link::EchoLink, Link::AllStar, Link::Dmr};

    auto emit = [this](Link dest, ByteBuffer bits, bool end) {
        TranscodeResult result;
        result.dest = dest;
        result.destBits = std::move(bits);
        result.endOfTransmission = end;
        if (m_resultCallback) m_resultCallback(result);
    };

    while (!StopRequested()) {
        auto firstOpt = m_jobs.Pop(200ms);
        if (!firstOpt.has_value()) {
            continue;
        }

        if (firstOpt->newStream) {
            m_codec2.Reset();
        }

        if (firstOpt->silence) {
            // Close a transmission without pushing a zero frame through a
            // decoder (which is audible noise).
            for (Link dest : kAllLinks) {
                if (firstOpt->destMask & LinkBit(dest)) emit(dest, SilenceFor(dest), firstOpt->endOfTransmission);
            }
            continue;
        }

        // Batch consecutive jobs with the same source format and destinations,
        // so the chip protocol can pipeline them.
        std::vector<TranscodeJob> batch;
        batch.push_back(std::move(*firstOpt));
        while (batch.size() < kMaxBatchSize) {
            auto nextOpt = m_jobs.Pop(0ms);
            if (!nextOpt.has_value()) {
                break;
            }
            if (nextOpt->silence || nextOpt->newStream || nextOpt->sourceFormat != batch.front().sourceFormat ||
                nextOpt->destMask != batch.front().destMask) {
                m_jobs.Push(std::move(*nextOpt)); // handled on the next pass
                break;
            }
            batch.push_back(std::move(*nextOpt));
        }

        auto batchStart = std::chrono::steady_clock::now();
        size_t queueDepthAtStart = m_jobs.Size();
        const AudioFormat sourceFormat = batch.front().sourceFormat;
        const uint32_t destMask = batch.front().destMask;

        // ---- decode every frame of the batch to PCM (empty = failed) --------
        std::vector<PcmSamples> decoded(batch.size());
        if (IsAmbe(sourceFormat)) {
            DongleDevice& decoder = m_dongles.For(ProfileFor(sourceFormat));
            if (decoder.SetRateProfile(ProfileFor(sourceFormat))) {
                std::vector<ByteBuffer> bitsList;
                bitsList.reserve(batch.size());
                for (const auto& job : batch) bitsList.push_back(job.sourceBits);
                decoded = decoder.DecodeBatch(bitsList, ChannelBitsFor(sourceFormat));
                decoded.resize(batch.size());
            } else {
                Logger::Instance().Error(L"DongleWorker: failed to set the decoder rate profile");
            }
        } else if (sourceFormat == AudioFormat::Pcm) {
            for (size_t i = 0; i < batch.size(); ++i) {
                if (batch[i].sourceBits.size() < kPcmFrameBytes) continue;
                PcmSamples pcm(kPcmFrameBytes / 2);
                for (size_t s = 0; s < pcm.size(); ++s) {
                    pcm[s] = static_cast<int16_t>(batch[i].sourceBits[2 * s] | (batch[i].sourceBits[2 * s + 1] << 8));
                }
                decoded[i] = std::move(pcm);
            }
        } else {
            for (size_t i = 0; i < batch.size(); ++i) {
                if (batch[i].sourceBits.size() < Codec2Vocoder::kBytesPerFrame) continue;
                PcmSamples pcm(Codec2Vocoder::kSamplesPerFrame);
                if (m_codec2.Decode(batch[i].sourceBits.data(), pcm.data())) decoded[i] = std::move(pcm);
            }
        }
        for (const auto& pcm : decoded) {
            if (pcm.empty()) {
                Logger::Instance().Error(L"DongleWorker: decode failed/timed out");
                break;
            }
        }

        // ---- encode for each destination ------------------------------------
        for (Link dest : kAllLinks) {
            if (!(destMask & LinkBit(dest))) continue;
            const int gainTenths = m_gainTenthsDb[static_cast<int>(dest)].load();
            const AudioFormat destFormat = DestFormat(dest);

            // Only frames that decoded go to the encoder; a failed one would
            // desync the chip's FIFO response order for every entry after it.
            std::vector<PcmSamples> inputs;
            inputs.reserve(decoded.size());
            for (const auto& pcm : decoded) {
                if (pcm.empty()) continue;
                inputs.push_back(pcm);
                ApplyGain(inputs.back(), gainTenths);
            }

            std::vector<ByteBuffer> encoded;
            if (destFormat == AudioFormat::M17) {
                for (const auto& pcm : inputs) {
                    ByteBuffer bits(Codec2Vocoder::kBytesPerFrame);
                    if (!m_codec2.Encode(pcm.data(), bits.data())) bits.clear();
                    encoded.push_back(std::move(bits));
                }
            } else if (destFormat == AudioFormat::Pcm) {
                for (const auto& pcm : inputs) {
                    ByteBuffer bits(kPcmFrameBytes);
                    for (size_t s = 0; s < pcm.size() && s < kPcmFrameBytes / 2; ++s) {
                        bits[2 * s] = static_cast<Byte>(pcm[s] & 0xFF);
                        bits[2 * s + 1] = static_cast<Byte>((static_cast<uint16_t>(pcm[s]) >> 8) & 0xFF);
                    }
                    encoded.push_back(std::move(bits));
                }
            } else {
                DongleDevice& encoder = m_dongles.For(ProfileFor(destFormat));
                if (encoder.SetRateProfile(ProfileFor(destFormat))) {
                    encoded = encoder.EncodeBatch(inputs);
                } else {
                    Logger::Instance().Error(L"DongleWorker: failed to set the encoder rate profile");
                }
                encoded.resize(inputs.size());
            }

            // A frame that failed anywhere still gets answered (with silence)
            // so the stream keeps its timing and its end marker.
            size_t encodePos = 0;
            for (size_t i = 0; i < batch.size(); ++i) {
                ByteBuffer bits;
                if (!decoded[i].empty()) {
                    bits = std::move(encoded[encodePos++]);
                    if (bits.empty()) Logger::Instance().Error(L"DongleWorker: encode failed/timed out");
                }
                if (bits.empty()) bits = SilenceFor(dest);
                emit(dest, std::move(bits), batch[i].endOfTransmission);
            }
        }

        auto batchMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - batchStart).count();
        if (batchMs > 100 || queueDepthAtStart > 10) {
            // Only worth a line when a batch was slow or a backlog is building.
            Logger::Instance().Info(L"DongleWorker: batch of " + std::to_wstring(batch.size()) + L" took " +
                                     std::to_wstring(batchMs) + L"ms, queue depth was " +
                                     std::to_wstring(queueDepthAtStart));
        }
    }
}

} // namespace Bridge
