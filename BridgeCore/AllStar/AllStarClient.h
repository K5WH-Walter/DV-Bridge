#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../Bridge/PcmLinkClient.h"
#include "../Common/Sockets.h"
#include "AllStarDirectory.h"
#include "AllStarTypes.h"
#include "IaxPackets.h"

namespace Bridge::AllStar {

// The AllStar side of the bridge: an IAX2 link to one other AllStar node.
//  - a worker thread registers this node with AllStarLink (HTTPS, every minute or so)
//    and looks up the target node's address,
//  - the engine thread (Tick) runs the IAX2 call itself: call token, NEW/ACCEPT,
//    acknowledgements, keep-alives, and 8 kHz mu-law audio in 20 ms frames.
// Looks to the other node like any other connecting AllStar node.
class AllStarClient : public IPcmLinkClient {
public:
    explicit AllStarClient(Settings settings);
    ~AllStarClient() override;

    void SetFrameCallback(FrameCallback callback) override { m_callback = std::move(callback); }
    void SetTarget(const std::string& target) override { m_settings.target = target; }
    bool Connect() override;
    void Disconnect() override;
    void Tick() override;
    bool IsLinked() const override { return m_linked; }

    void BeginTransmit(const std::string& caller) override;
    void SendFrame(const int16_t* pcm160) override;
    void EndTransmit() override;

    std::wstring StatusText() const override;

private:
    enum class CallState { None, Resolving, Calling, Up };

    struct Pending {
        uint8_t outSeq = 0;
        std::vector<uint8_t> frame; // as sent (R bit clear)
        std::chrono::steady_clock::time_point nextRetry;
        int tries = 0;
    };

    struct Call {
        CallState state = CallState::None;
        uint16_t localNo = 0;
        uint16_t remoteNo = 0;
        uint8_t outSeq = 0;
        uint8_t inSeq = 0;
        UdpEndpoint peer;
        std::string peerIp;
        std::string peerNode;
        std::chrono::steady_clock::time_point started;
        std::chrono::steady_clock::time_point lastRx;
        std::chrono::steady_clock::time_point lastPing;
        std::vector<Pending> pending;
        bool answered = false;
        bool sentNewKey = false;
        bool tokenSent = false;
        std::vector<uint8_t> newIes; // the NEW's information elements (without the call token)
        bool sentFullVoice = false;
        uint32_t lastFullVoiceTs = 0;
    };

    // ---- worker thread: registration + address lookup ----
    void WorkerLoop();
    void WakeWorker();

    // ---- engine thread ----
    void StartCall();
    void PollSocket();
    void HandlePacket(const Iax::Packet& p, const std::string& fromIp, uint16_t fromPort);
    void HandleIax(const Iax::Packet& p);
    void HandleControl(const Iax::Packet& p);
    void HandleVoice(const uint8_t* ulaw, size_t size);
    void Maintain();
    void EndCall(const wchar_t* why, bool sendHangup);
    void FinishReceiving();

    uint32_t ElapsedMs() const;
    void SendReliable(uint8_t type, uint32_t subclass, const std::vector<uint8_t>& payload);
    void SendAck(const Iax::Packet& p);
    void SendRaw(const std::vector<uint8_t>& frame);
    void AckUpTo(uint8_t inSeq);
    void SendNew(const std::string& token);

    Settings m_settings;
    FrameCallback m_callback;
    UdpSocket m_socket;
    bool m_running = false;
    bool m_boundToConfiguredPort = false;

    // worker state
    std::thread m_worker;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stopWorker = false;
    bool m_resolveRequested = false;
    bool m_resolveDone = false;
    bool m_resolveOk = false;
    Directory::Address m_resolved;
    std::string m_resolveError;
    std::wstring m_registrationText;
    std::wstring m_callText; // guarded by m_mutex

    // call state (engine thread)
    Call m_call;
    std::atomic<bool> m_linked{false};
    std::chrono::steady_clock::time_point m_nextAttempt;

    // receive side
    bool m_receiving = false;
    std::chrono::steady_clock::time_point m_lastAudioRx;
    std::vector<int16_t> m_rxBuffer;
    std::string m_rxCaller;
    bool m_warnedFormat = false;

    // transmit side
    bool m_transmitting = false;
    uint32_t m_txBaseMs = 0;
    uint32_t m_txFrames = 0;
};

} // namespace Bridge::AllStar
