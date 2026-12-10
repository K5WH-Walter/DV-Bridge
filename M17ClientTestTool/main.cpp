// M17ClientTestTool - listen-only monitor for an M17 reflector module.
//
// Links with LSTN (receive only: this tool can never transmit), prints every
// stream it hears (callsigns, TYPE, frame count, CRC-checked) and decodes the
// Codec 2 3200 audio to a WAV file so the M17 receive path can be checked
// offline before it is wired into the bridge.
//
// Usage: M17ClientTestTool.exe <host> <port> <module> <callsign> [seconds] [out.wav]
//   e.g. M17ClientTestTool.exe m17.ne5ie.com 17000 A K5WH 120 m17_rx.wav

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "../BridgeCore/Codec2/Codec2Vocoder.h"
#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/M17/M17Client.h"

using namespace Bridge;

namespace {

void ConsoleLogSink(LogLevel level, const std::wstring& message) {
    const wchar_t* tag = level == LogLevel::Error ? L"ERROR" : level == LogLevel::Warning ? L"WARN" : L"INFO";
    std::wprintf(L"[%ls] %ls\n", tag, message.c_str());
    std::fflush(stdout);
}

bool WriteWav(const std::wstring& path, const PcmSamples& samples) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    uint32_t dataBytes = static_cast<uint32_t>(samples.size() * 2);
    uint32_t riff = 36 + dataBytes, fmt = 16, rate = 8000, byteRate = 16000;
    uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    out.write("RIFF", 4); out.write(reinterpret_cast<char*>(&riff), 4); out.write("WAVE", 4);
    out.write("fmt ", 4); out.write(reinterpret_cast<char*>(&fmt), 4);
    out.write(reinterpret_cast<char*>(&pcm), 2); out.write(reinterpret_cast<char*>(&ch), 2);
    out.write(reinterpret_cast<char*>(&rate), 4); out.write(reinterpret_cast<char*>(&byteRate), 4);
    out.write(reinterpret_cast<char*>(&align), 2); out.write(reinterpret_cast<char*>(&bits), 2);
    out.write("data", 4); out.write(reinterpret_cast<char*>(&dataBytes), 4);
    out.write(reinterpret_cast<const char*>(samples.data()), dataBytes);
    return out.good();
}

struct StreamStats {
    std::string src, dst;
    uint16_t type = 0;
    int frames = 0;
    uint16_t lastFn = 0;
    int gaps = 0;
    bool ended = false;
};

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    Logger::Instance().SetSink(ConsoleLogSink);
    if (argc >= 2 && std::wstring(argv[1]) == L"selftest") {
        // Spec test values: CRC of "123456789" = 0x772B; "AB1CD" encodes to 0x9FDD51;
        // plus a build/parse round trip of a stream packet.
        const char* msg = "123456789";
        uint16_t crc = M17::Crc16(reinterpret_cast<const uint8_t*>(msg), 9);
        M17::Address a1 = M17::EncodeAddress("AB1CD");
        uint32_t v = (a1[3] << 16) | (a1[4] << 8) | a1[5];
        std::wprintf(L"CRC(123456789) = 0x%04X (expect 0x772B) %ls\n", crc, crc == 0x772B ? L"OK" : L"FAIL");
        std::wprintf(L"encode(AB1CD)  = 0x%06X (expect 0x9FDD51) %ls\n", v, v == 0x9FDD51 ? L"OK" : L"FAIL");
        std::string back = M17::DecodeAddress(M17::EncodeAddress("K5WH"));
        std::wprintf(L"decode(encode(K5WH)) = %hs %ls\n", back.c_str(), back == "K5WH" ? L"OK" : L"FAIL");
        std::wprintf(L"decode(M17-555 A)    = %hs\n", M17::DecodeAddress(M17::EncodeAddress("M17-555 A")).c_str());
        M17::StreamFrame f;
        f.streamId = 0x1234; f.src = M17::EncodeAddress("K5WH"); f.dst = M17::BroadcastAddress();
        f.frameNumber = 7; f.lastFrame = true; f.payload.fill(0xA5);
        M17::StreamFrame g;
        bool ok = M17::ParseStreamPacket(M17::BuildStreamPacket(f), g) && g.streamId == 0x1234 && g.frameNumber == 7 &&
                  g.lastFrame && g.payload[15] == 0xA5 && M17::DecodeAddress(g.dst) == "@ALL";
        std::wprintf(L"stream packet build/parse round trip: %ls\n", ok ? L"OK" : L"FAIL");
        return 0;
    }
    if (argc < 5) {
        std::wprintf(L"usage: M17ClientTestTool <host> <port> <module> <callsign> [seconds] [out.wav]\n");
        return 1;
    }
    std::wstring host = argv[1];
    uint16_t port = static_cast<uint16_t>(_wtoi(argv[2]));
    char module = static_cast<char>(argv[3][0]);
    std::wstring callWide = argv[4];
    std::string callsign(callWide.begin(), callWide.end());
    int seconds = argc >= 6 ? _wtoi(argv[5]) : 60;
    std::wstring wavPath = argc >= 7 ? argv[6] : L"";

    M17::M17Client client;
    Codec2Vocoder codec;
    PcmSamples audio;
    std::map<uint16_t, StreamStats> streams;
    int packets = 0;
    int badType = 0;

    client.SetStreamCallback([&](const M17::StreamFrame& f) {
        ++packets;
        StreamStats& s = streams[f.streamId];
        if (s.frames == 0) {
            s.src = M17::DecodeAddress(f.src);
            s.dst = M17::DecodeAddress(f.dst);
            s.type = f.type;
            wchar_t line[200];
            swprintf_s(line, L"stream 0x%04X START src=%hs dst=%hs TYPE=0x%04X", f.streamId, s.src.c_str(), s.dst.c_str(), f.type);
            Logger::Instance().Info(line);
            if (f.type != M17::kTypeVoiceStream) {
                Logger::Instance().Warning(L"  TYPE is not plain 3200 voice - audio from this stream is not decoded");
            }
        } else if (f.frameNumber != static_cast<uint16_t>(s.lastFn + 1)) {
            ++s.gaps;
        }
        s.lastFn = f.frameNumber;
        ++s.frames;
        if (f.type == M17::kTypeVoiceStream) {
            for (int half = 0; half < 2; ++half) {
                int16_t pcm[Codec2Vocoder::kSamplesPerFrame];
                codec.Decode(f.payload.data() + half * 8, pcm);
                audio.insert(audio.end(), pcm, pcm + Codec2Vocoder::kSamplesPerFrame);
            }
        } else {
            ++badType;
        }
        if (f.lastFrame) {
            s.ended = true;
            wchar_t line[200];
            swprintf_s(line, L"stream 0x%04X END   src=%hs frames=%d (%.1f s) sequence gaps=%d", f.streamId, s.src.c_str(), s.frames, s.frames * 0.04, s.gaps);
            Logger::Instance().Info(line);
            codec.Reset();
        }
    });

    if (!client.Connect(host, port, callsign, module, /*listenOnly=*/true)) return 1;

    auto start = std::chrono::steady_clock::now();
    bool reportedLink = false;
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(seconds)) {
        client.Tick();
        if (client.IsLinked() && !reportedLink) {
            reportedLink = true;
            Logger::Instance().Info(L"linked - listening");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    client.Disconnect();

    std::wprintf(L"\nsummary: linked=%ls, %d stream packets in %zu stream(s), %.1f s of decoded audio\n",
                 reportedLink ? L"yes" : L"NO", packets, streams.size(), audio.size() / 8000.0);
    if (!wavPath.empty() && !audio.empty()) {
        std::wprintf(L"wrote %ls: %ls\n", wavPath.c_str(), WriteWav(wavPath, audio) ? L"ok" : L"FAILED");
    }
    return reportedLink ? 0 : 2;
}
