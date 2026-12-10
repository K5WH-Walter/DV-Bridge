// Phase 2 diagnostic tool: logs into a real DExtra (XRF) reflector module and
// prints received header/voice frame info to the console. No dongle or YSF
// side involved yet - this isolates D-Star login/poll/keepalive timing and
// DSVT frame parsing against live traffic.
//
// Usage: DStarClientTestTool.exe <host> <module> <ourCallsign>
// Example: DStarClientTestTool.exe xrf001.example.net C N0CALL

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/DStar/DExtraClient.h"
#include "../BridgeCore/DStar/DStarFrame.h"

using namespace Bridge;
using namespace Bridge::DStar;

namespace {

void ConsoleLogSink(LogLevel level, const std::wstring& message) {
    const wchar_t* prefix = L"[INFO] ";
    if (level == LogLevel::Warning) prefix = L"[WARN] ";
    if (level == LogLevel::Error) prefix = L"[ERROR] ";
    std::fwprintf(stdout, L"%ls%ls\n", prefix, message.c_str());
}

std::wstring ToWide(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    Logger::Instance().SetSink(ConsoleLogSink);

    if (argc < 4) {
        std::fwprintf(stderr, L"Usage: %ls <host> <module> <ourCallsign>\n", argv[0]);
        return 1;
    }
    std::wstring host = argv[1];
    std::wstring moduleArg = argv[2];
    std::wstring callsignArg = argv[3];

    if (moduleArg.empty()) {
        std::fwprintf(stderr, L"Module must be a single letter A-Z\n");
        return 1;
    }
    char module = static_cast<char>(moduleArg[0]);
    std::string ourCallsign;
    ourCallsign.reserve(callsignArg.size());
    for (wchar_t ch : callsignArg) {
        ourCallsign.push_back(static_cast<char>(ch));
    }

    int runSeconds = argc >= 5 ? static_cast<int>(std::wcstol(argv[4], nullptr, 10)) : 60;

    int headers = 0, voiceFrames = 0, endFrames = 0, seq0Frames = 0, seq0WithSync = 0, headerCrcOk = 0;
    DExtraClient client;
    client.SetHeaderCallback([&](const Header& header) {
        // Show the raw fields (non-printables as '?') and whether the CRC the
        // reflector forwarded is valid - for traffic that originated from OUR
        // bridge, this is exactly what a downstream hotspot/gateway receives.
        auto field = [](const char* p, size_t n) {
            std::wstring s;
            for (size_t i = 0; i < n; ++i) s.push_back(p[i] >= 32 && p[i] < 127 ? static_cast<wchar_t>(p[i]) : L'?');
            return s;
        };
        uint16_t computed = ComputeHeaderCrc(header);
        ++headers;
        if (computed == header.crc) ++headerCrcOk;
        wchar_t crcText[80];
        swprintf_s(crcText, L" CRC stored=%04X computed=%04X (%s) flags=%02X %02X %02X", header.crc, computed,
                   computed == header.crc ? L"ok" : L"BAD", header.flag1, header.flag2, header.flag3);
        Logger::Instance().Info(L"HEADER  RPT1='" + field(header.rpt1.data(), 8) + L"' RPT2='" +
                                 field(header.rpt2.data(), 8) + L"' UR='" + field(header.urCall.data(), 8) +
                                 L"' MY='" + field(header.myCall1.data(), 8) + L"/" + field(header.myCall2.data(), 4) +
                                 L"'" + crcText);
    });
    client.SetVoiceFrameCallback([&](const VoiceFrame& frame) {
        ++voiceFrames;
        if (frame.endOfTransmission) ++endFrames;
        bool isSync = frame.slowData[0] == kSyncSlowData[0] && frame.slowData[1] == kSyncSlowData[1] &&
                      frame.slowData[2] == kSyncSlowData[2];
        if (frame.sequence == 0) {
            ++seq0Frames;
            if (isSync) ++seq0WithSync;
        }
        // Log every 21st frame (the sync frame) plus end frames, with raw bytes.
        if (frame.sequence == 0 || frame.endOfTransmission) {
            wchar_t text[160];
            swprintf_s(text, L"VOICE   seq=%d end=%s ambe=%02X%02X%02X%02X%02X%02X%02X%02X%02X slow=%02X %02X %02X%s",
                       frame.sequence, frame.endOfTransmission ? L"yes" : L"no",
                       frame.ambe[0], frame.ambe[1], frame.ambe[2], frame.ambe[3], frame.ambe[4], frame.ambe[5],
                       frame.ambe[6], frame.ambe[7], frame.ambe[8], frame.slowData[0], frame.slowData[1],
                       frame.slowData[2], (frame.sequence == 0 && isSync) ? L" (sync ok)" : L"");
            Logger::Instance().Info(text);
        }
    });

    Logger::Instance().Info(L"Connecting to " + host + L", module " + moduleArg + L"...");
    if (!client.Connect(host, ourCallsign, module)) {
        Logger::Instance().Error(L"Connect() failed to send the initial request.");
        return 1;
    }

    Logger::Instance().Info(L"Running for " + std::to_wstring(runSeconds) + L" seconds - watching for link ACK and any traffic.");
    auto start = std::chrono::steady_clock::now();
    bool loggedLinked = false;
    while (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() < runSeconds) {
        client.Tick();
        if (client.IsLinked() && !loggedLinked) {
            Logger::Instance().Info(L"Link is UP.");
            loggedLinked = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    if (!loggedLinked) {
        Logger::Instance().Warning(L"Never received an ACK from the reflector within 60s.");
    }

    Logger::Instance().Info(L"Disconnecting...");
    client.Disconnect();

    Logger::Instance().Info(L"=== SUMMARY: headers=" + std::to_wstring(headers) + L" (valid CRC " + std::to_wstring(headerCrcOk) +
                             L"), voice frames=" + std::to_wstring(voiceFrames) + L", end frames=" + std::to_wstring(endFrames) +
                             L", seq-0 frames=" + std::to_wstring(seq0Frames) + L" (with sync bytes " + std::to_wstring(seq0WithSync) + L")");
    return 0;
}
