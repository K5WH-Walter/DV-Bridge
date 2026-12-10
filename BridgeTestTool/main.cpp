// Phase 4 diagnostic tool: wires the dongle + DExtra client + YSF client
// together through BridgeEngine and runs live against real infrastructure.
// Logs state transitions and per-transmission activity so the pipeline's
// behavior can be inspected without needing a GUI yet. Final audio-quality
// verification still requires a real D-Star device on one end and a real
// YSF device on the other - this tool proves the plumbing runs without
// crashing/stalling and reacts correctly to real transmissions, not that
// the resulting audio sounds right.
//
// Usage: BridgeTestTool.exe <comPort> <dstarHost> <dstarModule> <ysfHost> <ourCallsign> [seconds]

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#include "../BridgeCore/Bridge/BridgeEngine.h"
#include "../BridgeCore/Common/Logger.h"
#include "../BridgeCore/DStar/DExtraClient.h"

using namespace Bridge;

namespace {

void ConsoleLogSink(LogLevel level, const std::wstring& message) {
    const wchar_t* prefix = L"[INFO] ";
    if (level == LogLevel::Warning) prefix = L"[WARN] ";
    if (level == LogLevel::Error) prefix = L"[ERROR] ";
    std::fwprintf(stdout, L"%ls%ls\n", prefix, message.c_str());
}

const wchar_t* StateName(BridgeState state) {
    switch (state) {
        case BridgeState::Idle: return L"Idle";
        case BridgeState::DStarLinking: return L"DStarLinking";
        case BridgeState::DStarLinked: return L"DStarLinked";
        case BridgeState::YsfLinking: return L"YsfLinking";
        case BridgeState::YsfLinked: return L"YsfLinked";
        case BridgeState::BridgeActive: return L"BridgeActive";
        case BridgeState::TxFromDStar: return L"TxFromDStar";
        case BridgeState::TxFromYsf: return L"TxFromYsf";
        case BridgeState::M17Linking: return L"M17Linking";
        case BridgeState::TxFromM17: return L"TxFromM17";
        case BridgeState::Error: return L"Error";
    }
    return L"Unknown";
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    Logger::Instance().SetSink(ConsoleLogSink);

    if (argc < 6) {
        std::fwprintf(stderr, L"Usage: %ls <comPort> <dstarHost> <dstarModule> <ysfHost> <ourCallsign> [seconds]\n", argv[0]);
        return 1;
    }
    std::wstring comPort = argv[1];
    std::wstring dstarHost = argv[2];
    char dstarModule = static_cast<char>(argv[3][0]);
    std::wstring ysfHost = argv[4];
    std::wstring callsignArg = argv[5];
    std::string ourCallsign;
    for (wchar_t ch : callsignArg) ourCallsign.push_back(static_cast<char>(ch));
    int runSeconds = argc >= 7 ? std::wcstol(argv[6], nullptr, 10) : 120;

    DongleSet dongle;
    Logger::Instance().Info(L"Opening dongle on " + comPort + L"...");
    if (!dongle.Open(comPort)) {
        Logger::Instance().Error(L"Dongle open failed: " + dongle.LastError());
        return 1;
    }
    std::wstring prodId = dongle.QueryProductId();
    if (prodId.empty()) {
        Logger::Instance().Error(L"Dongle PRODID query failed: " + dongle.LastError());
        return 1;
    }
    Logger::Instance().Info(L"Dongle ready: " + prodId);

    auto dstarClient = std::make_unique<DStar::DExtraClient>();
    BridgeEngine engine(std::move(dstarClient), dongle);

    Logger::Instance().Info(L"Connecting bridge: D-Star " + dstarHost + L" module " +
                             std::wstring(1, dstarModule) + L", YSF " + ysfHost + L"...");
    BridgeSettings settings;
    settings.callsign = ourCallsign;
    settings.dstarHost = dstarHost;
    settings.dstarModule = dstarModule;
    settings.ysfHost = ysfHost;
    if (argc >= 9) { // optional: <m17host> <m17module> as the 7th and 8th arguments after the run time
        settings.m17Enabled = true;
        settings.m17Host = argv[7];
        settings.m17Module = static_cast<char>(argv[8][0]);
    }
    if (!engine.Connect(settings)) {
        Logger::Instance().Error(L"BridgeEngine::Connect failed.");
        return 1;
    }

    Logger::Instance().Info(L"Running for " + std::to_wstring(runSeconds) +
                             L" seconds. Key up on either side to exercise the bridge.");

    BridgeState lastState = BridgeState::Idle;
    auto start = std::chrono::steady_clock::now();
    while (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() < runSeconds) {
        engine.Tick();
        BridgeState state = engine.GetState();
        if (state != lastState) {
            Logger::Instance().Info(L"State: " + std::wstring(StateName(lastState)) + L" -> " + std::wstring(StateName(state)));
            lastState = state;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    Logger::Instance().Info(L"Disconnecting...");
    engine.Disconnect();
    return 0;
}
