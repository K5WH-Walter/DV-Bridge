#pragma once

#include <chrono>
#include <deque>
#include <future>
#include <mutex>
#include <string>

#include "../Bridge/DmrIdLookup.h"
#include "../Bridge/PcmLinkClient.h"
#include "../Common/Sockets.h"
#include "DmrFrames.h"

namespace Bridge {
namespace Dmr {

struct Settings {
    std::string callsign;     // the bridge operator's callsign (sent in the configuration message)
    uint32_t repeaterId = 0;  // the ID this "hotspot" logs in as: a DMR ID, optionally with a 2-digit suffix
    uint32_t ownerId = 0;     // the operator's own DMR ID: used as the source of traffic whose speaker has none
    std::string password;     // the master's password for that ID
    std::string master;       // master server host name or address
    uint16_t port = 62031;
    int colorCode = 1;
    int slot = 2;             // 1 or 2: the time slot this link uses
    std::string options;      // optional options string sent to the master (static talkgroups ...)
    uint16_t localPort = 0;   // 0 = any
    std::string defaultTalkgroup;
    // Kept for the settings dialog / config file (the client itself only uses repeaterId):
    std::string network = "TGIF";
    int suffix = 0;           // the 2-digit hotspot suffix appended to ownerId (0 = none)
};

// A DMR network link as a hotspot ("Homebrew"/MMDVM master protocol: BrandMeister, TGIF, FreeDMR,
// DMR+ ...). It logs in to a master, relays one talkgroup in both directions on one time slot, and
// converts between DMR bursts (3 AMBE+2 frames each, 60 ms) and the bridge's 20 ms frames.
class DmrClient : public IAmbeLinkClient {
public:
    explicit DmrClient(const Settings& settings);
    ~DmrClient() override;

    void SetFrameCallback(FrameCallback callback) override { m_callback = std::move(callback); }
    void SetTarget(const std::string& talkgroup) override;
    bool Connect() override;
    void Disconnect() override;
    void Tick() override;
    bool IsLinked() const override { return m_state == State::Running; }
    void BeginTransmit(const std::string& caller) override;
    void SendFrame(const uint8_t* ambe9) override;
    void EndTransmit() override;
    std::wstring StatusText() const override;

private:
    enum class State { Idle, Login, Auth, Config, Options, Running, Waiting };

    void StartLogin();
    void Fail(const std::wstring& why, std::chrono::seconds retryIn);
    void SendRaw(const uint8_t* data, size_t len);
    void SendLogin();
    void SendAuth();
    void SendConfig();
    void SendOptions();
    void SendPing();
    void SendBurst(uint8_t flags, const Payload& payload);
    void HandlePacket(const uint8_t* data, size_t len);
    void HandleVoicePacket(const uint8_t* data, size_t len);
    void EndRxStream();
    void TickTransmit(std::chrono::steady_clock::time_point now);
    void SetStatus(const std::wstring& text);

    Settings m_settings;
    FrameCallback m_callback;
    uint32_t m_talkgroup = 0;

    UdpSocket m_socket;
    UdpEndpoint m_masterEndpoint;
    std::string m_masterIp;
    State m_state = State::Idle;
    bool m_wanted = false;
    uint8_t m_salt[4] = {};
    int m_configTry = 0; // which RPTC variant (frequency) is being tried
    std::chrono::steady_clock::time_point m_stepSent;
    std::chrono::steady_clock::time_point m_loginStarted;
    std::chrono::steady_clock::time_point m_nextAttempt;
    std::chrono::steady_clock::time_point m_lastPing;
    std::chrono::steady_clock::time_point m_lastFromMaster;

    // ---- receive (master -> bridge) ----
    bool m_rxActive = false;
    uint32_t m_rxStream = 0;
    std::string m_rxCaller;
    std::chrono::steady_clock::time_point m_rxLast;

    // ---- transmit (bridge -> master) ----
    struct Tx {
        bool active = false;
        bool ending = false;
        bool headerSent = false;
        uint32_t src = 0;
        uint32_t stream = 0;
        uint8_t seq = 0;
        int burstN = 0;
        bool primed = false;       // the cushion of frames has built up and the burst clock is running
        int bursts = 0;            // statistics for the log line at the end of a call
        int underruns = 0;
        long long worstLateMs = 0;
        std::deque<AmbeFrame> frames;
        std::chrono::steady_clock::time_point next;
        std::chrono::steady_clock::time_point lastFrame;
        // The speaker's DMR ID, looked up from the callsign when it is not known yet.
        std::string caller;
        bool idPending = false;
        std::future<uint32_t> idFuture;
    } m_tx;
    DmrIdLookup m_ids;

    mutable std::mutex m_statusMutex;
    std::wstring m_status;
};

} // namespace Dmr
} // namespace Bridge
