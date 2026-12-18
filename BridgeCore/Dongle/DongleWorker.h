#pragma once

#include <atomic>
#include <functional>

#include "../Codec2/Codec2Vocoder.h"
#include "../Common/RingBuffer.h"
#include "../Common/WorkerThread.h"
#include "DongleDevice.h"
#include "DongleSet.h"

namespace Bridge {

// The networks the bridge joins.
enum class Link {
    DStar = 0,
    Ysf = 1,
    M17 = 2,
    EchoLink = 3,
    AllStar = 4,
    Dmr = 5,
};
constexpr int kLinkCount = 6;
constexpr int kFirstPcmLink = 3; // EchoLink, AllStar (plain 8 kHz audio: the client does its own GSM / mu-law) and DMR (AMBE frames) are client-driven links
constexpr bool IsPcmLink(Link link) { return static_cast<int>(link) >= kFirstPcmLink; }
constexpr uint32_t LinkBit(Link link) { return 1u << static_cast<int>(link); }

// The voice format a frame is carried in on the wire.
enum class AudioFormat {
    DStar,      // 9 bytes, AMBE+2 3600x2400
    YsfVdMode1, // 9 bytes, AMBE+2 3600x2450 (YSF "DN")
    YsfVdMode2, // 7 bytes, AMBE+2 2450, no internal FEC (YSF "VW")
    M17,        // 8 bytes, Codec 2 3200 (software)
    Dmr,        // 9 bytes, AMBE+2 3600x2450 on-air bit order: the same vocoder profile as YSF V/D Mode 1
    Pcm,        // 320 bytes: 160 samples of 8 kHz 16-bit little-endian PCM (EchoLink, AllStar)
};
constexpr size_t kPcmFrameBytes = 320;

// What the bridge transmits toward YSF (received YSF traffic may be either mode).
constexpr VocoderProfile kYsfTransmitProfile = VocoderProfile::YsfVdMode2;

struct TranscodeJob {
    AudioFormat sourceFormat = AudioFormat::DStar;
    // Every link that should get this frame, as an OR of LinkBit(). The frame
    // is decoded to PCM once and encoded once per destination.
    uint32_t destMask = 0;
    ByteBuffer sourceBits;
    bool endOfTransmission = false;
    // First frame of a transmission: the software codec's history is cleared.
    bool newStream = false;
    // Skip the vocoders: emit each destination's standard silence frame (used to
    // close a transmission whose source has no voice in its end marker).
    bool silence = false;
};

struct TranscodeResult {
    Link dest = Link::DStar;
    ByteBuffer destBits; // 9 bytes D-Star / 7 bytes YSF Mode 2 / 8 bytes M17 / 320 bytes PCM / 9 bytes DMR
    bool endOfTransmission = false;
};

// Drains the job queue fed by the three network threads and runs the vocoders:
// AMBE through the DVSI chip(s) (see DongleSet), Codec 2 in software. Results
// arrive in submission order per destination.
class DongleWorker : public WorkerThread {
public:
    using ResultCallback = std::function<void(const TranscodeResult&)>;

    explicit DongleWorker(DongleSet& dongles);

    void SetResultCallback(ResultCallback callback);
    void Submit(TranscodeJob job);

    // Software gain applied to audio on its way to `dest`, in dB (clamped to
    // -20..+24; 0 = unchanged). Samples clip at full scale, so very high values
    // distort loud speech.
    void SetGainDb(Link dest, double gainDb);

protected:
    void RunLoop() override;

private:
    DongleSet& m_dongles;
    std::atomic<int> m_gainTenthsDb[kLinkCount] = {0, 0, 0, 0, 0, 0}; // indexed by Link
    RingBuffer<TranscodeJob> m_jobs;
    ResultCallback m_resultCallback;
    Codec2Vocoder m_codec2;
};

} // namespace Bridge
