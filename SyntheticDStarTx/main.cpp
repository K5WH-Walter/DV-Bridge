// Integration-test helper: logs into a D-Star reflector module as a
// separate station and transmits a synthetic (all-zero AMBE / "silence")
// voice transmission with correct 20ms pacing. Meant to be run alongside
// BridgeTestTool (connected to the same module) to exercise the bridge's
// D-Star -> YSF accumulation/pacing logic end-to-end against real reflector
// infrastructure without needing a human with a radio.
//
// Usage: SyntheticDStarTx.exe <host> <module> <callsign> [frameCount]

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/DStar/DExtraClient.h"

using namespace Bridge;
using namespace Bridge::DStar;

namespace {
void ConsoleLogSink(LogLevel level, const std::wstring& message) {
    const wchar_t* prefix = L"[INFO] ";
    if (level == LogLevel::Warning) prefix = L"[WARN] ";
    if (level == LogLevel::Error) prefix = L"[ERROR] ";
    std::fwprintf(stdout, L"%ls%ls\n", prefix, message.c_str());
}
} // namespace

int wmain(int argc, wchar_t* argv[]) {
    Logger::Instance().SetSink(ConsoleLogSink);

    if (argc < 4) {
        std::fwprintf(stderr, L"Usage: %ls <host> <module> <callsign> [frameCount]\n", argv[0]);
        return 1;
    }
    std::wstring host = argv[1];
    char module = static_cast<char>(argv[2][0]);
    std::wstring callsignArg = argv[3];
    std::string callsign;
    for (wchar_t ch : callsignArg) callsign.push_back(static_cast<char>(ch));
    int frameCount = argc >= 5 ? std::wcstol(argv[4], nullptr, 10) : 100; // 100 * 20ms = 2s

    DExtraClient client;
    Logger::Instance().Info(L"Connecting to " + host + L" module " + std::wstring(1, module) + L"...");
    if (!client.Connect(host, callsign, module)) {
        Logger::Instance().Error(L"Connect failed.");
        return 1;
    }

    auto start = std::chrono::steady_clock::now();
    while (!client.IsLinked()) {
        client.Tick();
        if (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() > 10) {
            Logger::Instance().Error(L"No ACK within 10s, giving up.");
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Logger::Instance().Info(L"Linked. Sending header + " + std::to_wstring(frameCount) + L" synthetic voice frames...");

    Header header;
    header.rpt1 = PadCallsign8(callsign);
    header.rpt1[7] = module;
    header.rpt2 = PadCallsign8(callsign);
    header.rpt2[7] = 'G';
    header.myCall1 = PadCallsign8(callsign);
    header.myCall2 = PadCallsign4("");
    header.urCall = PadCallsign8("CQCQCQ");
    client.SendHeader(header);

    for (int i = 0; i < frameCount; ++i) {
        VoiceFrame frame;
        frame.ambe.fill(0x00); // synthetic "silence" - not true AMBE silence, but a deterministic, valid-length payload
        frame.slowData[0] = kNullSlowData[0];
        frame.slowData[1] = kNullSlowData[1];
        frame.slowData[2] = kNullSlowData[2];
        frame.endOfTransmission = (i == frameCount - 1);
        client.SendVoiceFrame(frame);
        client.Tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    Logger::Instance().Info(L"Transmission complete. Disconnecting...");
    client.Disconnect();
    return 0;
}
