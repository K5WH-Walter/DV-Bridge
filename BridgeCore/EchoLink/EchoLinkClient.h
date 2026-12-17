#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../Bridge/PcmLinkClient.h"
#include "../Common/GsmCodec.h"
#include "../Common/Sockets.h"
#include "EchoLinkDirectory.h"
#include "EchoLinkPackets.h"
#include "EchoLinkProxy.h"
#include "EchoLinkTypes.h"

namespace Bridge::EchoLink {

// The EchoLink side of the bridge. It
//  - keeps the station logged in to the EchoLink directory (a worker thread),
//  - holds a connection to one chosen station or conference (outbound), and
//  - accepts connections from other stations (inbound), one at a time.
// Audio is GSM 06.10 in 80 ms RTP packets on UDP 5198, control (RTCP) on 5199.
class EchoLinkClient : public IPcmLinkClient {
public:
    explicit EchoLinkClient(Settings settings);
    ~EchoLinkClient() override;

    void SetFrameCallback(FrameCallback callback) override { m_callback = std::move(callback); }
    void SetTarget(const std::string& target) override { m_settings.target = target; }
    bool Connect() override;
    void Disconnect() override;
    void Tick() override;
    bool IsLinked() const override;

    void BeginTransmit(const std::string& caller) override;
    void SendFrame(const int16_t* pcm160) override;
    void EndTransmit() override;

    std::wstring StatusText() const override;

    // Latest station list (empty until the first download finishes).
    std::vector<Station> Stations() const;

private:
    enum class PeerState { None, Connecting, Connected };

    struct Peer {
        PeerState state = PeerState::None;
        std::string ip;
        std::string callsign;
        std::string name;
        bool inbound = false;
        std::chrono::steady_clock::time_point lastRx;
        std::chrono::steady_clock::time_point lastSdesSent;
        int retries = 0;
    };

    // ---- directory worker thread ----
    void DirectoryLoop();
    void WakeDirectory();

    // ---- packet handling (engine thread) ----
    void PollSockets();
    void HandleControl(const std::string& fromIp, const std::vector<uint8_t>& data);
    void HandleAudio(const std::string& fromIp, const std::vector<uint8_t>& data);
    void HandleIncomingRequest(const std::string& fromIp, const std::vector<uint8_t>& data);
    void MaintainPeer();
    void StartOutbound();
    void DropPeer(const wchar_t* why, bool sendBye);
    void FinishReceiving(bool sendEnd);

    void SendControl(const std::string& ip, const std::vector<uint8_t>& packet);
    void SendAudio(const std::string& ip, const std::vector<uint8_t>& packet);
    void SendSdes(const std::string& ip);

    bool CallerAllowed(const std::string& callsign) const;
    const Station* FindStation(const std::string& callsign, const std::vector<Station>& list) const;

    Settings m_settings;
    FrameCallback m_callback;

    UdpSocket m_audioSocket;
    UdpSocket m_ctrlSocket;
    ProxyConnection m_proxy; // used instead of the two sockets when the proxy is switched on
    bool m_running = false;
    int m_traceCount = 0;

    // directory state (shared with the worker thread)
    std::thread m_directoryThread;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stopDirectory = false;
    bool m_listRequested = true;
    std::vector<Station> m_stations;
    std::atomic<bool> m_registered{false};
    std::wstring m_directoryMessage;
    std::chrono::steady_clock::time_point m_listFetchedAt;

    // connection state (engine thread only, except where noted)
    Peer m_peer;
    std::chrono::steady_clock::time_point m_nextOutboundAttempt;
    std::atomic<bool> m_peerConnected{false};
    std::wstring m_peerText; // guarded by m_mutex

    // receive side
    GsmCodec m_decoder;
    bool m_receiving = false;
    std::chrono::steady_clock::time_point m_lastAudioRx;

    // transmit side
    GsmCodec m_encoder;
    uint8_t m_txFrames[Packets::kGsmFramesPerPacket * Packets::kGsmFrameBytes] = {};
    size_t m_txFrameCount = 0;
    uint16_t m_txSequence = 0;
    bool m_transmitting = false;
};

} // namespace Bridge::EchoLink
