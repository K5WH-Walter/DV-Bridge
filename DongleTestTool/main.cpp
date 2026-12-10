// Phase 1 diagnostic tool: exercises the DVSI dongle (ThumbDV/DV3000/
// DVstick-33) in isolation, with no networking involved. Confirms:
//   1. The serial connection opens and the chip answers a PRODID query.
//   2. Setting the D-Star rate profile succeeds.
//   3. A known-silent AMBE frame round-trips through decode without error.
//   4. A known-silent PCM frame round-trips through encode without error.
//
// Usage: DongleTestTool.exe COM7

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../BridgeCore/Codec2/Codec2Vocoder.h"
#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/Common/SerialPort.h"
#include "../BridgeCore/Dongle/Ambe3000Protocol.h"
#include "../BridgeCore/Dongle/DongleDevice.h"
#include "../BridgeCore/Ysf/Golay24128.h"
#include "../BridgeCore/Ysf/YsfBits.h"
#include "../BridgeCore/Ysf/YsfVdMode2Payload.h"

using namespace Bridge;

namespace {

void ConsoleLogSink(LogLevel level, const std::wstring& message) {
    const wchar_t* prefix = L"[INFO] ";
    if (level == LogLevel::Warning) prefix = L"[WARN] ";
    if (level == LogLevel::Error) prefix = L"[ERROR] ";
    std::fwprintf(stdout, L"%ls%ls\n", prefix, message.c_str());
}

// Synthetic sustained-vowel-like tone: a fundamental in typical male voice
// pitch range plus a couple of harmonics, with an attack/decay envelope so
// there's no click at the start/end. Not real speech, but voiced/periodic
// content the vocoder's pitch tracking can actually engage with, unlike
// arbitrary/random AMBE bit patterns.
PcmSamples GenerateVowelTone(int totalSamples, int sampleRate) {
    PcmSamples samples(totalSamples);
    constexpr double kFundamentalHz = 140.0;
    constexpr double kPeakAmplitude = 9000.0;
    for (int i = 0; i < totalSamples; ++i) {
        double t = static_cast<double>(i) / sampleRate;
        double envelope = std::min(1.0, std::min(t / 0.05, (totalSamples - i) / (0.05 * sampleRate)));
        double wave = std::sin(2.0 * 3.14159265358979 * kFundamentalHz * t) +
                      0.5 * std::sin(2.0 * 3.14159265358979 * kFundamentalHz * 2 * t) +
                      0.25 * std::sin(2.0 * 3.14159265358979 * kFundamentalHz * 3 * t);
        samples[i] = static_cast<int16_t>(kPeakAmplitude * envelope * wave / 1.75);
    }
    return samples;
}

bool WriteWavFile(const std::wstring& path, const PcmSamples& samples, uint32_t sampleRate) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;

    uint32_t dataBytes = static_cast<uint32_t>(samples.size() * 2);
    uint32_t byteRate = sampleRate * 2;
    uint16_t blockAlign = 2;
    uint16_t bitsPerSample = 16;
    uint16_t audioFormat = 1; // PCM
    uint16_t numChannels = 1;
    uint32_t fmtChunkSize = 16;
    uint32_t riffChunkSize = 4 + (8 + fmtChunkSize) + (8 + dataBytes);

    out.write("RIFF", 4);
    out.write(reinterpret_cast<const char*>(&riffChunkSize), 4);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    out.write(reinterpret_cast<const char*>(&fmtChunkSize), 4);
    out.write(reinterpret_cast<const char*>(&audioFormat), 2);
    out.write(reinterpret_cast<const char*>(&numChannels), 2);
    out.write(reinterpret_cast<const char*>(&sampleRate), 4);
    out.write(reinterpret_cast<const char*>(&byteRate), 4);
    out.write(reinterpret_cast<const char*>(&blockAlign), 2);
    out.write(reinterpret_cast<const char*>(&bitsPerSample), 2);
    out.write("data", 4);
    out.write(reinterpret_cast<const char*>(&dataBytes), 4);
    out.write(reinterpret_cast<const char*>(samples.data()), dataBytes);
    return out.good();
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    Logger::Instance().SetSink(ConsoleLogSink);

    if (argc >= 2 && std::wstring(argv[1]) == L"codec2test") {
        // Offline check of the software Codec 2 3200 vocoder used for M17:
        // encodes an 8 kHz mono 16-bit WAV frame by frame, decodes it again,
        // reports level and speed, and writes the result for listening.
        // Usage: DongleTestTool.exe codec2test <in.wav> <out.wav>
        if (argc < 4) { std::wprintf(L"usage: codec2test <in.wav> <out.wav>\n"); return 1; }
        std::ifstream in(argv[2], std::ios::binary);
        std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t pos = 12, dataStart = 0, dataLen = 0;
        while (pos + 8 <= file.size()) {
            uint32_t len = *reinterpret_cast<uint32_t*>(&file[pos + 4]);
            if (std::string(&file[pos], 4) == "data") { dataStart = pos + 8; dataLen = std::min<size_t>(len, file.size() - dataStart); break; }
            pos += 8 + len + (len & 1);
        }
        if (dataStart == 0) { std::wprintf(L"no data chunk in %ls\n", argv[2]); return 1; }
        PcmSamples pcm(dataLen / 2);
        std::memcpy(pcm.data(), &file[dataStart], pcm.size() * 2);

        Codec2Vocoder c2;
        if (!c2.IsValid()) { std::wprintf(L"codec2_create failed\n"); return 1; }
        PcmSamples outPcm;
        double inE = 0, outE = 0;
        auto t0 = std::chrono::steady_clock::now();
        size_t frames = pcm.size() / Codec2Vocoder::kSamplesPerFrame;
        for (size_t f = 0; f < frames; ++f) {
            uint8_t bits[Codec2Vocoder::kBytesPerFrame];
            int16_t dec[Codec2Vocoder::kSamplesPerFrame];
            c2.Encode(&pcm[f * Codec2Vocoder::kSamplesPerFrame], bits);
            c2.Decode(bits, dec);
            for (int i = 0; i < Codec2Vocoder::kSamplesPerFrame; ++i) {
                double a = pcm[f * Codec2Vocoder::kSamplesPerFrame + i];
                inE += a * a; outE += double(dec[i]) * dec[i];
                outPcm.push_back(dec[i]);
            }
            if (f == 0 || f == 50) {
                std::wprintf(L"frame %zu bits:", f);
                for (uint8_t b : bits) std::wprintf(L" %02X", b);
                std::wprintf(L"\n");
            }
        }
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::wprintf(L"%zu frames (%.1f s of audio) encoded+decoded in %.1f ms (%.3f ms/frame)\n", frames, frames * 0.02, ms, ms / frames);
        std::wprintf(L"RMS in %.0f  out %.0f  (ratio %.2f)\n", std::sqrt(inE / (frames * 160.0)), std::sqrt(outE / (frames * 160.0)), std::sqrt(outE / inE));
        bool ok = WriteWavFile(argv[3], outPcm, 8000);
        std::wprintf(L"wrote %ls: %ls\n", argv[3], ok ? L"ok" : L"FAILED");
        return ok ? 0 : 1;
    }

    if (argc >= 2 && std::wstring(argv[1]) == L"dumpmodes") {
        // Encodes the SAME audio on two chips - one in the 72-bit 3600x2450
        // profile (layout known and verified) and one in the 49-bit no-FEC 2450
        // profile - and dumps both, so an offline script can work out how the
        // 2450 profile's 49 bits map onto the 72-bit frame's data bits.
        // Usage: DongleTestTool.exe dumpmodes <target72> <target49> <out72.bin> <out49.bin>
        if (argc < 6) {
            std::fwprintf(stderr, L"Usage: %ls dumpmodes <target72> <target49> <out72.bin> <out49.bin>\n", argv[0]);
            return 1;
        }
        DongleDevice chip72, chip49;
        if (!chip72.Open(argv[2]) || chip72.QueryProductId().empty() || !chip49.Open(argv[3]) || chip49.QueryProductId().empty()) {
            Logger::Instance().Error(L"Open/PRODID failed on one of the targets");
            return 1;
        }
        constexpr int kFrames = 400;
        PcmSamples sig(kFrames * 160);
        uint32_t lcg = 987654321u;
        double phase = 0.0;
        for (size_t i = 0; i < sig.size(); ++i) {
            double t = static_cast<double>(i) / 8000.0;
            // wide variety: pitch sweeps, formant-ish harmonics, level changes, noise bursts, silence gaps
            double f = 90.0 + 140.0 * (0.5 + 0.5 * std::sin(2 * 3.14159265358979 * 0.31 * t)) + 30.0 * std::sin(2 * 3.14159265358979 * 3.7 * t);
            phase += 2 * 3.14159265358979 * f / 8000.0;
            double env = 0.5 + 0.5 * std::sin(2 * 3.14159265358979 * 0.9 * t + 1.0);
            env *= (std::sin(2 * 3.14159265358979 * 0.23 * t) > -0.6) ? 1.0 : 0.05;
            double voiced = std::sin(phase) + 0.7 * std::sin(2 * phase + 0.5) + 0.5 * std::sin(3 * phase + 1.1) + 0.3 * std::sin(5 * phase);
            lcg = lcg * 1664525u + 1013904223u;
            double noise = ((lcg >> 16) & 0xFFFF) / 32768.0 - 1.0;
            double fric = (std::sin(2 * 3.14159265358979 * 0.47 * t + 2.0) > 0.5) ? 0.5 : 0.08;
            sig[i] = static_cast<int16_t>(7000.0 * (env * voiced * 0.5 + noise * fric));
        }
        std::vector<PcmSamples> frames(kFrames);
        for (int i = 0; i < kFrames; ++i) frames[i].assign(sig.begin() + i * 160, sig.begin() + (i + 1) * 160);

        chip72.SetRateProfile(VocoderProfile::YsfVdMode1);
        chip49.SetRateProfile(VocoderProfile::YsfVdMode2);
        auto e72 = chip72.EncodeBatch(frames);
        auto e49 = chip49.EncodeBatch(frames);

        std::ofstream o72(argv[4], std::ios::binary), o49(argv[5], std::ios::binary);
        int kept = 0;
        for (int i = 0; i < kFrames; ++i) {
            if (e72[i].size() >= 9 && e49[i].size() >= 7) {
                o72.write(reinterpret_cast<const char*>(e72[i].data()), 9);
                o49.write(reinterpret_cast<const char*>(e49[i].data()), 7);
                ++kept;
            }
        }
        Logger::Instance().Info(L"dumpmodes: wrote " + std::to_wstring(kept) + L" frame pairs");
        return 0;
    }

    if (argc >= 2 && std::wstring(argv[1]) == L"decode2450") {
        // Decodes a raw dump of YSF V/D Mode 2 voice payloads (7 bytes = 49 bits
        // per 20 ms segment, as extracted from real traffic by YSFClientTestTool)
        // through the chip's 2450 no-FEC profile into a WAV - listens to real
        // speech taken straight off a real radio/app, with D-Star not involved.
        // Usage: DongleTestTool.exe decode2450 <target> <inputBinPath> <outputWavPath>
        if (argc < 5) {
            std::fwprintf(stderr, L"Usage: %ls decode2450 <COMn|host:port> <inputBinPath> <outputWavPath>\n", argv[0]);
            return 1;
        }
        std::wstring target = argv[2];
        std::ifstream in(argv[3], std::ios::binary);
        if (!in) {
            Logger::Instance().Error(L"Failed to open input file");
            return 1;
        }
        ByteBuffer raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t frameCount = raw.size() / 7;
        std::vector<ByteBuffer> frames(frameCount);
        // Optional 5th argument "natural": the file holds the bits in natural
        // on-air order (as captured before the chip-order conversion existed),
        // so convert each record to the order the chip expects first.
        bool convertNatural = (argc >= 6 && std::wstring(argv[5]) == L"natural");
        for (size_t i = 0; i < frameCount; ++i) {
            frames[i].assign(raw.begin() + i * 7, raw.begin() + i * 7 + 7);
            if (convertNatural) {
                ByteBuffer chip(7, 0);
                Ysf::VdMode2Payload::NaturalToChipOrder(frames[i].data(), chip.data());
                frames[i] = chip;
            }
        }
        Logger::Instance().Info(L"Read " + std::to_wstring(frameCount) + L" segments of 49 bits" +
                                 (convertNatural ? L" (converting natural -> chip order)" : L""));

        DongleDevice dongle;
        if (!dongle.Open(target) || dongle.QueryProductId().empty()) {
            Logger::Instance().Error(L"Open/PRODID failed: " + dongle.LastError());
            return 1;
        }
        dongle.SetRateProfile(VocoderProfile::YsfVdMode2);
        auto decoded = dongle.DecodeBatch(frames, Ambe3000::kYsfVdMode2ChannelBits);

        PcmSamples flat;
        int missing = 0;
        for (const auto& pcm : decoded) {
            if (pcm.empty()) { ++missing; flat.insert(flat.end(), 160, 0); }
            else flat.insert(flat.end(), pcm.begin(), pcm.end());
        }
        Logger::Instance().Info(L"Decoded, missing=" + std::to_wstring(missing) + L"/" + std::to_wstring(frameCount));
        bool ok = WriteWavFile(argv[4], flat, 8000);
        Logger::Instance().Info(std::wstring(L"Wrote ") + argv[4] + L": " + (ok ? L"OK" : L"FAILED"));
        return 0;
    }

    if (argc >= 2 && std::wstring(argv[1]) == L"decodefile") {
        // Decodes a raw binary dump of 9-byte YSF VD Mode 1 AMBE frames
        // (as captured directly off a real YSF reflector by YSFClientTestTool's
        // raw-capture mode) into a WAV - the most direct possible test of
        // "does what actually traveled over the network sound right",
        // independent of the bridge's own internal encode/redecode captures.
        // Usage: DongleTestTool.exe decodefile COMn <inputBinPath> <outputWavPath>
        if (argc < 5) {
            std::fwprintf(stderr, L"Usage: %ls decodefile COMn <inputBinPath> <outputWavPath>\n", argv[0]);
            return 1;
        }
        std::wstring devComPort = argv[2];
        std::wstring inputPath = argv[3];
        std::wstring outputPath = argv[4];

        std::ifstream in(inputPath, std::ios::binary);
        if (!in) {
            Logger::Instance().Error(L"Failed to open input file: " + inputPath);
            return 1;
        }
        ByteBuffer raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (raw.size() % 9 != 0) {
            Logger::Instance().Error(L"Input size " + std::to_wstring(raw.size()) + L" is not a multiple of 9");
        }
        size_t frameCount = raw.size() / 9;
        std::vector<ByteBuffer> frames(frameCount);
        for (size_t i = 0; i < frameCount; ++i) {
            frames[i].assign(raw.begin() + i * 9, raw.begin() + i * 9 + 9);
        }
        Logger::Instance().Info(L"Read " + std::to_wstring(frameCount) + L" frames from " + inputPath);

        DongleDevice dongle;
        if (!dongle.Open(devComPort)) {
            Logger::Instance().Error(L"Open failed: " + dongle.LastError());
            return 1;
        }
        if (dongle.QueryProductId().empty()) {
            Logger::Instance().Error(L"PRODID query failed: " + dongle.LastError());
            return 1;
        }
        dongle.SetRateProfile(VocoderProfile::YsfVdMode1);
        auto decoded = dongle.DecodeBatch(frames, Ambe3000::kYsfVdMode1ChannelBits);

        PcmSamples flat;
        flat.reserve(frameCount * 160);
        int missing = 0;
        for (const auto& pcm : decoded) {
            if (pcm.empty()) {
                ++missing;
                flat.insert(flat.end(), 160, 0);
            } else {
                flat.insert(flat.end(), pcm.begin(), pcm.end());
            }
        }
        Logger::Instance().Info(L"Decoded, missing=" + std::to_wstring(missing) + L"/" + std::to_wstring(frameCount));

        bool ok = WriteWavFile(outputPath, flat, 8000);
        Logger::Instance().Info(L"Wrote " + outputPath + L": " + std::wstring(ok ? L"OK" : L"FAILED"));
        return 0;
    }

    if (argc < 2) {
        std::fwprintf(stderr, L"Usage: %ls COMn [baudRate]\n", argv[0]);
        return 1;
    }
    std::wstring comPort = argv[1];
    uint32_t baudRate = argc >= 3 ? static_cast<uint32_t>(std::wcstoul(argv[2], nullptr, 10)) : 460800;

    if (argc >= 4 && (std::wstring(argv[3]) == L"raw" || std::wstring(argv[3]) == L"rawflow")) {
        bool useFlow = std::wstring(argv[3]) == L"rawflow";
        Logger::Instance().Info(L"Raw capture mode: opening " + comPort + L" at " + std::to_wstring(baudRate) +
                                 L" baud (RTS/CTS flow=" + std::wstring(useFlow ? L"on" : L"off") +
                                 L") and listening for 3s with nothing sent...");
        // Bypass DongleDevice's framing to see literally whatever bytes
        // arrive, to distinguish "wrong baud rate" (garbled bytes) from
        // "no data at all" (something else is wrong).
        SerialPort raw;
        if (!raw.Open(comPort, baudRate, useFlow)) {
            Logger::Instance().Error(L"Open failed: " + raw.LastError());
            return 1;
        }
        ByteBuffer data;
        raw.Read(data, 512, 3000);
        std::fwprintf(stdout, L"Unsolicited: got %zu bytes:", data.size());
        for (Byte b : data) std::fwprintf(stdout, L" %02X", b);
        std::fwprintf(stdout, L"\n");

        ByteBuffer request = Ambe3000::BuildProdIdRequestPacket();
        std::fwprintf(stdout, L"Sending PRODID request:");
        for (Byte b : request) std::fwprintf(stdout, L" %02X", b);
        std::fwprintf(stdout, L"\n");
        bool writeOk = raw.Write(request);
        std::fwprintf(stdout, L"Write returned: %ls (lastError='%ls')\n", writeOk ? L"true" : L"false",
                       raw.LastError().c_str());

        ByteBuffer response;
        raw.Read(response, 512, 2000);
        std::fwprintf(stdout, L"Response: got %zu bytes:", response.size());
        for (Byte b : response) std::fwprintf(stdout, L" %02X", b);
        std::fwprintf(stdout, L"\n");
        return 0;
    }

    if (argc >= 4 && std::wstring(argv[3]) == L"ambeorder") {
        // Determines the bit layout of the chip's 72-bit "3600x2450" (DMR / YSF V/D
        // Mode 1) channel output, relative to the on-air DMR/YSF-DN layout.
        //
        // MMDVMHost's regenerateYSFDN() reads the on-air 72 bits as three FEC words
        // through the DMR_A/B/C interleave tables (A=24 bits, B=23, C=25). Earlier
        // bridge versions put the chip's bytes straight into the YSF frame, which
        // is only right if the chip already emits that on-air order. A valid
        // Golay(24,12) 'A' word is a strong fingerprint: the right layout yields a
        // valid codeword for (nearly) every frame, a wrong one almost never.
        DongleDevice dongle;
        if (!dongle.Open(comPort, baudRate) || dongle.QueryProductId().empty()) {
            Logger::Instance().Error(L"Open/PRODID failed: " + dongle.LastError());
            return 1;
        }
        dongle.SetRateProfile(VocoderProfile::YsfVdMode1);

        constexpr int kFrames = 150;
        PcmSamples sig(kFrames * 160);
        uint32_t lcg = 12345;
        double phase = 0.0;
        for (size_t i = 0; i < sig.size(); ++i) {
            double t = static_cast<double>(i) / 8000.0;
            double f = 120.0 + 60.0 * std::sin(2 * 3.14159265358979 * 0.7 * t) + 40.0 * std::sin(2 * 3.14159265358979 * 2.3 * t);
            phase += 2 * 3.14159265358979 * f / 8000.0;
            double env = 0.5 + 0.5 * std::sin(2 * 3.14159265358979 * 1.3 * t);
            double voiced = std::sin(phase) + 0.5 * std::sin(2 * phase) + 0.3 * std::sin(3 * phase);
            lcg = lcg * 1664525u + 1013904223u;
            double noise = ((lcg >> 16) & 0xFFFF) / 32768.0 - 1.0;
            double mix = env * voiced * 0.6 + noise * 0.15 * (0.5 + 0.5 * std::sin(2 * 3.14159265358979 * 0.4 * t));
            sig[i] = static_cast<int16_t>(8000.0 * mix);
        }
        std::vector<PcmSamples> frames(kFrames);
        for (int i = 0; i < kFrames; ++i) frames[i].assign(sig.begin() + i * 160, sig.begin() + (i + 1) * 160);
        auto encoded = dongle.EncodeBatch(frames);

        const unsigned kA[24] = {0,4,8,12,16,20,24,28,32,36,40,44,48,52,56,60,64,68,1,5,9,13,17,21};

        auto bitAt = [](const Byte* p, unsigned i, bool lsbFirst) -> bool {
            return lsbFirst ? (((p[i >> 3] >> (i & 7)) & 1) != 0) : Ysf::ReadBit(p, i);
        };
        auto goodA = [](uint32_t a) { return Ysf::Golay24128::Encode((a >> 12) & 0xFFF) == a; };

        int total = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;
        for (const auto& e : encoded) {
            if (e.size() < 9) continue;
            ++total;
            for (int variant = 0; variant < 4; ++variant) {
                bool lsb = (variant >= 2);
                bool table = (variant == 1 || variant == 3);
                uint32_t a = 0;
                for (unsigned i = 0; i < 24; ++i) {
                    unsigned pos = table ? kA[i] : i;
                    a = (a << 1) | (bitAt(e.data(), pos, lsb) ? 1u : 0u);
                }
                if (goodA(a)) {
                    if (variant == 0) ++h1; else if (variant == 1) ++h2; else if (variant == 2) ++h3; else ++h4;
                }
            }
        }
        Logger::Instance().Info(L"AMBEORDER: " + std::to_wstring(total) + L" encoded frames");
        Logger::Instance().Info(L"  H1 chip bytes = A|B|C concatenated, MSB-first : A valid in " + std::to_wstring(h1) + L"/" + std::to_wstring(total));
        Logger::Instance().Info(L"  H2 chip bytes = on-air DMR order (A table)     : A valid in " + std::to_wstring(h2) + L"/" + std::to_wstring(total));
        Logger::Instance().Info(L"  H3 as H1 but LSB-first within bytes            : A valid in " + std::to_wstring(h3) + L"/" + std::to_wstring(total));
        Logger::Instance().Info(L"  H4 as H2 but LSB-first within bytes            : A valid in " + std::to_wstring(h4) + L"/" + std::to_wstring(total));
        for (int i = 20; i < 24 && i < static_cast<int>(encoded.size()); ++i) {
            std::wstring hex;
            for (Byte b : encoded[i]) { wchar_t buf[8]; swprintf_s(buf, L"%02X ", b); hex += buf; }
            Logger::Instance().Info(L"  sample frame " + std::to_wstring(i) + L": " + hex);
        }
        return 0;
    }

    if (argc >= 4 && std::wstring(argv[3]) == L"sweep") {
        // Finds the largest pipelined batch size the chip actually sustains
        // without silently dropping requests, since DecodeBatch(100) showed
        // a hard cliff (frames 61-99 all missing) that SetupComm's larger
        // Windows-driver buffer didn't fix - pointing at a chip-side, not
        // driver-side, limit. Determines a safe kMaxBatchSize for
        // DongleWorker empirically instead of guessing.
        DongleDevice dongle;
        Logger::Instance().Info(L"Opening " + comPort + L" at " + std::to_wstring(baudRate) + L" baud...");
        if (!dongle.Open(comPort, baudRate)) {
            Logger::Instance().Error(L"Open failed: " + dongle.LastError());
            return 1;
        }
        if (dongle.QueryProductId().empty()) {
            Logger::Instance().Error(L"PRODID query failed: " + dongle.LastError());
            return 1;
        }

        ByteBuffer silentAmbe(9, 0x00);
        for (int n : {10, 20, 30, 40, 50, 60, 70, 80, 100}) {
            dongle.SetRateProfile(VocoderProfile::DStar);
            std::vector<ByteBuffer> input(n, silentAmbe);
            auto result = dongle.DecodeBatch(input, Ambe3000::kDStarChannelBits);
            int firstMissing = -1;
            int missingCount = 0;
            for (int i = 0; i < n; ++i) {
                if (result[i].empty()) {
                    ++missingCount;
                    if (firstMissing < 0) firstMissing = i;
                }
            }
            Logger::Instance().Info(L"SWEEP: n=" + std::to_wstring(n) + L" missing=" + std::to_wstring(missingCount) +
                                     L" firstMissingIndex=" + std::to_wstring(firstMissing));
        }
        return 0;
    }

    if (argc >= 4 && std::wstring(argv[3]) == L"encodesweep") {
        // Same threshold-finding as "sweep", but for EncodeBatch. Encode
        // requests (Speech packets, ~326 bytes for 160 samples) are ~20x
        // larger than decode requests (Channel packets, ~15 bytes) - if the
        // chip's internal limit is about buffered bytes rather than request
        // count, encode's safe depth could be far lower than decode's ~59-60.
        DongleDevice dongle;
        Logger::Instance().Info(L"Opening " + comPort + L" at " + std::to_wstring(baudRate) + L" baud...");
        if (!dongle.Open(comPort, baudRate)) {
            Logger::Instance().Error(L"Open failed: " + dongle.LastError());
            return 1;
        }
        if (dongle.QueryProductId().empty()) {
            Logger::Instance().Error(L"PRODID query failed: " + dongle.LastError());
            return 1;
        }

        dongle.SetRateProfile(VocoderProfile::DStar);
        ByteBuffer silentAmbe(9, 0x00);
        PcmSamples samples = dongle.Decode(silentAmbe, Ambe3000::kDStarChannelBits);
        dongle.SetRateProfile(VocoderProfile::YsfVdMode1);

        for (int n : {5, 10, 15, 20, 25, 30, 40, 50, 60, 80, 100}) {
            dongle.SetRateProfile(VocoderProfile::YsfVdMode1);
            std::vector<PcmSamples> input(n, samples);
            auto result = dongle.EncodeBatch(input);
            int firstMissing = -1;
            int missingCount = 0;
            for (int i = 0; i < n; ++i) {
                if (result[i].empty()) {
                    ++missingCount;
                    if (firstMissing < 0) firstMissing = i;
                }
            }
            Logger::Instance().Info(L"ENCODESWEEP: n=" + std::to_wstring(n) + L" missing=" +
                                     std::to_wstring(missingCount) + L" firstMissingIndex=" +
                                     std::to_wstring(firstMissing));
        }
        return 0;
    }

    if (argc >= 4 && std::wstring(argv[3]) == L"quality") {
        // Isolates whether cross-mode transcoding (D-Star profile -> PCM ->
        // YSF profile) is inherently rougher than a same-profile round trip,
        // using a synthetic voiced tone instead of random bits so the
        // vocoder's pitch tracking has real periodic content to work with.
        // Both paths branch from the SAME decoded PCM so they only differ in
        // which profile the re-encode step uses - a fair, isolated
        // comparison. Writes two WAV files for a human to actually judge,
        // since "smooth" is a perceptual question no automated check answers.
        DongleDevice dongle;
        Logger::Instance().Info(L"Opening " + comPort + L" at " + std::to_wstring(baudRate) + L" baud...");
        if (!dongle.Open(comPort, baudRate)) {
            Logger::Instance().Error(L"Open failed: " + dongle.LastError());
            return 1;
        }
        std::wstring prodId = dongle.QueryProductId();
        if (prodId.empty()) {
            Logger::Instance().Error(L"PRODID query failed: " + dongle.LastError());
            return 1;
        }
        Logger::Instance().Info(L"Dongle product ID: " + prodId);

        constexpr int kSampleRate = 8000;
        constexpr int kFrameSamples = 160; // 20ms
        constexpr int kFrameCount = 100;   // 2 seconds
        PcmSamples tone = GenerateVowelTone(kFrameSamples * kFrameCount, kSampleRate);

        std::vector<PcmSamples> inputFrames(kFrameCount);
        for (int i = 0; i < kFrameCount; ++i) {
            inputFrames[i].assign(tone.begin() + i * kFrameSamples, tone.begin() + (i + 1) * kFrameSamples);
        }

        Logger::Instance().Info(L"Encoding synthetic tone as D-Star (simulates the original radio transmission)...");
        dongle.SetRateProfile(VocoderProfile::DStar);
        auto ambeDStar = dongle.EncodeBatch(inputFrames);
        {
            std::wstring missingIdx;
            int n = 0;
            for (int i = 0; i < kFrameCount; ++i) {
                if (ambeDStar[i].empty()) {
                    missingIdx += std::to_wstring(i) + L" ";
                    ++n;
                }
            }
            Logger::Instance().Info(L"Initial EncodeBatch missing: " + std::to_wstring(n) + L"/" +
                                     std::to_wstring(kFrameCount) + L" -> [" + missingIdx + L"]");
        }

        Logger::Instance().Info(L"Decoding once (shared starting point for both paths, exactly as the bridge does)...");
        dongle.SetRateProfile(VocoderProfile::DStar);
        auto decodedShared = dongle.DecodeBatch(ambeDStar, Ambe3000::kDStarChannelBits);
        {
            std::wstring missingIdx;
            int n = 0;
            for (int i = 0; i < kFrameCount; ++i) {
                if (decodedShared[i].empty()) {
                    missingIdx += std::to_wstring(i) + L" ";
                    ++n;
                }
            }
            Logger::Instance().Info(L"Shared DecodeBatch missing: " + std::to_wstring(n) + L"/" +
                                     std::to_wstring(kFrameCount) + L" -> [" + missingIdx + L"]");
        }

        Logger::Instance().Info(L"Path A: re-encode + re-decode as D-Star (same profile - control)...");
        dongle.SetRateProfile(VocoderProfile::DStar);
        auto ambeA = dongle.EncodeBatch(decodedShared);
        dongle.SetRateProfile(VocoderProfile::DStar);
        auto pcmA = dongle.DecodeBatch(ambeA, Ambe3000::kDStarChannelBits);

        Logger::Instance().Info(L"Path B: re-encode + re-decode as YSF V/D Mode 1 (cross-mode - the actual bridge path)...");
        dongle.SetRateProfile(VocoderProfile::YsfVdMode1);
        auto ambeB = dongle.EncodeBatch(decodedShared);
        dongle.SetRateProfile(VocoderProfile::YsfVdMode1);
        auto pcmB = dongle.DecodeBatch(ambeB, Ambe3000::kYsfVdMode1ChannelBits);

        PcmSamples flatA, flatB;
        flatA.reserve(kFrameSamples * kFrameCount);
        flatB.reserve(kFrameSamples * kFrameCount);
        int missingA = 0, missingB = 0;
        for (int i = 0; i < kFrameCount; ++i) {
            if (pcmA[i].empty()) {
                ++missingA;
                flatA.insert(flatA.end(), kFrameSamples, 0);
            } else {
                flatA.insert(flatA.end(), pcmA[i].begin(), pcmA[i].end());
            }
            if (pcmB[i].empty()) {
                ++missingB;
                flatB.insert(flatB.end(), kFrameSamples, 0);
            } else {
                flatB.insert(flatB.end(), pcmB[i].begin(), pcmB[i].end());
            }
        }
        Logger::Instance().Info(L"Path A missing frames: " + std::to_wstring(missingA) + L"/" +
                                 std::to_wstring(kFrameCount));
        Logger::Instance().Info(L"Path B missing frames: " + std::to_wstring(missingB) + L"/" +
                                 std::to_wstring(kFrameCount));

        std::wstring pathA = L"C:\\Users\\walterh\\AppData\\Local\\Temp\\claude\\C--Users-walterh--claude\\"
                              L"7396f01d-e884-4ef3-866e-a91e6dafd0fd\\scratchpad\\dstar_roundtrip.wav";
        std::wstring pathB = L"C:\\Users\\walterh\\AppData\\Local\\Temp\\claude\\C--Users-walterh--claude\\"
                              L"7396f01d-e884-4ef3-866e-a91e6dafd0fd\\scratchpad\\cross_mode_roundtrip.wav";
        bool okA = WriteWavFile(pathA, flatA, kSampleRate);
        bool okB = WriteWavFile(pathB, flatB, kSampleRate);
        Logger::Instance().Info(L"Wrote " + pathA + L": " + std::wstring(okA ? L"OK" : L"FAILED"));
        Logger::Instance().Info(L"Wrote " + pathB + L": " + std::wstring(okB ? L"OK" : L"FAILED"));
        return 0;
    }

    DongleDevice dongle;
    Logger::Instance().Info(L"Opening " + comPort + L" at " + std::to_wstring(baudRate) + L" baud...");
    if (!dongle.Open(comPort, baudRate)) {
        Logger::Instance().Error(L"Open failed: " + dongle.LastError());
        return 1;
    }
    Logger::Instance().Info(L"Serial port opened.");

    std::wstring prodId = dongle.QueryProductId();
    if (prodId.empty()) {
        Logger::Instance().Error(L"PRODID query failed: " + dongle.LastError());
        Logger::Instance().Error(L"This likely means the AMBE3000 packet framing or "
                                  L"COM port/baud settings need adjustment - see "
                                  L"Ambe3000Protocol.h for what to check first.");
        return 1;
    }
    Logger::Instance().Info(L"Dongle product ID: " + prodId);

    Logger::Instance().Info(L"Setting D-Star rate profile...");
    if (!dongle.SetRateProfile(VocoderProfile::DStar)) {
        Logger::Instance().Error(L"SetRateProfile(DStar) failed: " + dongle.LastError());
        return 1;
    }

    // A silent D-Star AMBE frame (all-zero channel bits is not necessarily
    // "true silence" to the vocoder, but it's a well-defined, deterministic
    // input for a round-trip smoke test - we're checking the chip responds
    // with *a* valid Speech packet, not verifying audio quality here).
    ByteBuffer silentAmbe(9, 0x00);
    Logger::Instance().Info(L"Decoding a test AMBE frame...");
    PcmSamples pcm = dongle.Decode(silentAmbe, Ambe3000::kDStarChannelBits);
    if (pcm.empty()) {
        Logger::Instance().Error(L"Decode failed: " + dongle.LastError());
        return 1;
    }
    Logger::Instance().Info(L"Decode OK, got " + std::to_wstring(pcm.size()) + L" PCM samples.");

    Logger::Instance().Info(L"Setting YSF V/D Mode 1 rate profile...");
    if (!dongle.SetRateProfile(VocoderProfile::YsfVdMode1)) {
        Logger::Instance().Error(L"SetRateProfile(YsfVdMode1) failed: " + dongle.LastError());
        return 1;
    }

    Logger::Instance().Info(L"Encoding the decoded PCM back through the YSF profile...");
    ByteBuffer ysfBits = dongle.Encode(pcm);
    if (ysfBits.empty()) {
        Logger::Instance().Error(L"Encode failed: " + dongle.LastError());
        return 1;
    }
    Logger::Instance().Info(L"Encode OK, got " + std::to_wstring(ysfBits.size()) + L" packed bytes.");

    Logger::Instance().Info(L"All checks passed - dongle serial protocol appears functional.");

    // Timing measurement: isolate pure per-operation serial round-trip
    // latency, independent of any network/reflector variability, to check
    // the effect of the FTDI USB latency timer setting.
    using clock = std::chrono::steady_clock;

    auto rateStart = clock::now();
    dongle.SetRateProfile(VocoderProfile::DStar);
    auto rateMs = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - rateStart).count();
    Logger::Instance().Info(L"TIMING: single SetRateProfile call took " + std::to_wstring(rateMs) + L"ms");

    constexpr int kIterations = 20;
    auto decodeStart = clock::now();
    for (int i = 0; i < kIterations; ++i) {
        dongle.Decode(silentAmbe, Ambe3000::kDStarChannelBits);
    }
    auto decodeMs = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - decodeStart).count();
    Logger::Instance().Info(L"TIMING: " + std::to_wstring(kIterations) + L" Decode() calls took " +
                             std::to_wstring(decodeMs) + L"ms total, " +
                             std::to_wstring(decodeMs / kIterations) + L"ms average");

    PcmSamples samples = dongle.Decode(silentAmbe, Ambe3000::kDStarChannelBits);
    auto encodeStart = clock::now();
    for (int i = 0; i < kIterations; ++i) {
        dongle.Encode(samples);
    }
    auto encodeMs = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - encodeStart).count();
    Logger::Instance().Info(L"TIMING: " + std::to_wstring(kIterations) + L" Encode() calls took " +
                             std::to_wstring(encodeMs) + L"ms total, " +
                             std::to_wstring(encodeMs / kIterations) + L"ms average");

    // Pipelined comparison: same kIterations frames, but all requests written
    // before any response is read, instead of one write-then-wait round trip
    // per frame. Directly answers whether the ~75ms/op above is fixed
    // USB/serial round-trip overhead (this should be dramatically faster) or
    // genuine chip DSP compute time (this would be about the same).
    dongle.SetRateProfile(VocoderProfile::DStar);
    std::vector<ByteBuffer> decodeBatchInput(kIterations, silentAmbe);
    auto pipelinedDecodeStart = clock::now();
    auto pipelinedDecoded = dongle.DecodeBatch(decodeBatchInput, Ambe3000::kDStarChannelBits);
    auto pipelinedDecodeMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - pipelinedDecodeStart).count();
    size_t decodeOk = 0;
    for (const auto& pcm : pipelinedDecoded) {
        if (!pcm.empty()) ++decodeOk;
    }
    Logger::Instance().Info(L"TIMING: pipelined DecodeBatch of " + std::to_wstring(kIterations) + L" took " +
                             std::to_wstring(pipelinedDecodeMs) + L"ms total, " +
                             std::to_wstring(pipelinedDecodeMs / kIterations) + L"ms average (" +
                             std::to_wstring(decodeOk) + L"/" + std::to_wstring(kIterations) + L" succeeded)");

    dongle.SetRateProfile(VocoderProfile::YsfVdMode1);
    std::vector<PcmSamples> encodeBatchInput(kIterations, samples);
    auto pipelinedEncodeStart = clock::now();
    auto pipelinedEncoded = dongle.EncodeBatch(encodeBatchInput);
    auto pipelinedEncodeMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - pipelinedEncodeStart).count();
    size_t encodeOk = 0;
    for (const auto& bits : pipelinedEncoded) {
        if (!bits.empty()) ++encodeOk;
    }
    Logger::Instance().Info(L"TIMING: pipelined EncodeBatch of " + std::to_wstring(kIterations) + L" took " +
                             std::to_wstring(pipelinedEncodeMs) + L"ms total, " +
                             std::to_wstring(pipelinedEncodeMs / kIterations) + L"ms average (" +
                             std::to_wstring(encodeOk) + L"/" + std::to_wstring(kIterations) + L" succeeded)");

    // Correctness check: the timing runs above used identical input for
    // every slot, so they couldn't have detected the pipelined batch
    // returning responses out of order or cross-contaminated between slots -
    // every slot's expected output was the same, so a shuffle would have
    // been invisible. Here each slot gets a DISTINCT input, and the
    // pipelined batch result is compared byte-for-byte against a reference
    // produced by the already-trusted one-at-a-time Decode()/Encode() calls.
    Logger::Instance().Info(L"Verifying pipelined batch preserves per-slot correctness (distinct inputs)...");

    dongle.SetRateProfile(VocoderProfile::DStar);
    constexpr int kVerifyCount = 10;
    std::vector<ByteBuffer> distinctAmbe;
    distinctAmbe.reserve(kVerifyCount);
    for (int i = 0; i < kVerifyCount; ++i) {
        ByteBuffer bits(9, 0x00);
        bits[0] = static_cast<Byte>(i * 17 + 1); // arbitrary, distinct, nonzero per slot
        bits[4] = static_cast<Byte>(0xA0 ^ i);
        distinctAmbe.push_back(bits);
    }

    std::vector<PcmSamples> referenceDecoded;
    referenceDecoded.reserve(kVerifyCount);
    for (int i = 0; i < kVerifyCount; ++i) {
        referenceDecoded.push_back(dongle.Decode(distinctAmbe[i], Ambe3000::kDStarChannelBits));
    }

    // Control: run the exact same sequential (non-pipelined, non-batched)
    // decode a second time. If even THIS doesn't reproduce the first
    // reference run, the chip's internal codec state isn't fully reset by
    // SetRateProfile and carries adaptive history across calls regardless of
    // pipelining - meaning any mismatch below would prove nothing about
    // pipelining specifically.
    dongle.SetRateProfile(VocoderProfile::DStar);
    std::vector<PcmSamples> referenceDecoded2;
    referenceDecoded2.reserve(kVerifyCount);
    for (int i = 0; i < kVerifyCount; ++i) {
        referenceDecoded2.push_back(dongle.Decode(distinctAmbe[i], Ambe3000::kDStarChannelBits));
    }
    int controlMismatches = 0;
    for (int i = 0; i < kVerifyCount; ++i) {
        if (referenceDecoded2[i] != referenceDecoded[i]) ++controlMismatches;
    }
    Logger::Instance().Info(L"VERIFY: CONTROL (sequential run #2 vs #1, no pipelining involved) " +
                             std::to_wstring(kVerifyCount - controlMismatches) + L"/" +
                             std::to_wstring(kVerifyCount) + L" slots matched");

    // Re-set the rate profile so the batch run starts from the same clean
    // state the reference run did - AMBE+2 is very likely stateful/
    // differentially coded across frames, so without this reset the batch
    // run would start from whatever state the 10 reference decodes left
    // behind, making any mismatch meaningless (comparing decodes of the same
    // bits from two different starting states, not testing pipelining itself).
    dongle.SetRateProfile(VocoderProfile::DStar);
    auto batchDecoded = dongle.DecodeBatch(distinctAmbe, Ambe3000::kDStarChannelBits);

    int decodeMismatches = 0;
    for (int i = 0; i < kVerifyCount; ++i) {
        if (batchDecoded[i] != referenceDecoded[i]) {
            ++decodeMismatches;
            Logger::Instance().Error(L"VERIFY: DecodeBatch slot " + std::to_wstring(i) +
                                      L" does NOT match single-call reference (sizes " +
                                      std::to_wstring(batchDecoded[i].size()) + L" vs " +
                                      std::to_wstring(referenceDecoded[i].size()) + L")");
        }
    }
    Logger::Instance().Info(L"VERIFY: DecodeBatch " + std::to_wstring(kVerifyCount - decodeMismatches) + L"/" +
                             std::to_wstring(kVerifyCount) + L" slots matched single-call reference");

    // Every slot mismatching is too uniform to be random corruption - check
    // whether it's actually a clean off-by-one (an extra/missing packet
    // somewhere shifting every response by one slot) rather than scrambled
    // data, since those point at very different bugs.
    int shiftPlus1 = 0, shiftMinus1 = 0;
    for (int i = 0; i < kVerifyCount; ++i) {
        if (i + 1 < kVerifyCount && batchDecoded[i] == referenceDecoded[i + 1]) ++shiftPlus1;
        if (i - 1 >= 0 && batchDecoded[i] == referenceDecoded[i - 1]) ++shiftMinus1;
    }
    Logger::Instance().Info(L"VERIFY: shift check - batch[i]==reference[i+1] for " + std::to_wstring(shiftPlus1) +
                             L"/9, batch[i]==reference[i-1] for " + std::to_wstring(shiftMinus1) + L"/9");
    for (int i = 0; i < 3; ++i) {
        std::wstring refHex, batchHex;
        for (int b = 0; b < 8 && b < static_cast<int>(referenceDecoded[i].size()); ++b) {
            wchar_t buf[8];
            swprintf_s(buf, L"%04X ", static_cast<uint16_t>(referenceDecoded[i][b]));
            refHex += buf;
        }
        for (int b = 0; b < 8 && b < static_cast<int>(batchDecoded[i].size()); ++b) {
            wchar_t buf[8];
            swprintf_s(buf, L"%04X ", static_cast<uint16_t>(batchDecoded[i][b]));
            batchHex += buf;
        }
        Logger::Instance().Info(L"VERIFY: slot " + std::to_wstring(i) + L" reference PCM[0..7]=" + refHex);
        Logger::Instance().Info(L"VERIFY: slot " + std::to_wstring(i) + L" batch     PCM[0..7]=" + batchHex);
    }

    dongle.SetRateProfile(VocoderProfile::YsfVdMode1);
    std::vector<PcmSamples> distinctPcm;
    distinctPcm.reserve(kVerifyCount);
    for (int i = 0; i < kVerifyCount; ++i) {
        PcmSamples s = referenceDecoded[i].empty() ? samples : referenceDecoded[i];
        if (!s.empty()) {
            s[0] = static_cast<int16_t>(s[0] + i); // nudge each slot to be distinguishable
        }
        distinctPcm.push_back(s);
    }

    std::vector<ByteBuffer> referenceEncoded;
    referenceEncoded.reserve(kVerifyCount);
    for (int i = 0; i < kVerifyCount; ++i) {
        referenceEncoded.push_back(dongle.Encode(distinctPcm[i]));
    }

    dongle.SetRateProfile(VocoderProfile::YsfVdMode1); // same reset rationale as the decode side above
    auto batchEncoded = dongle.EncodeBatch(distinctPcm);

    int encodeMismatches = 0;
    for (int i = 0; i < kVerifyCount; ++i) {
        if (batchEncoded[i] != referenceEncoded[i]) {
            ++encodeMismatches;
            Logger::Instance().Error(L"VERIFY: EncodeBatch slot " + std::to_wstring(i) +
                                      L" does NOT match single-call reference (sizes " +
                                      std::to_wstring(batchEncoded[i].size()) + L" vs " +
                                      std::to_wstring(referenceEncoded[i].size()) + L")");
        }
    }
    Logger::Instance().Info(L"VERIFY: EncodeBatch " + std::to_wstring(kVerifyCount - encodeMismatches) + L"/" +
                             std::to_wstring(kVerifyCount) + L" slots matched single-call reference");

    return 0;
}
