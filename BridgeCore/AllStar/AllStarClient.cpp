#define NOMINMAX
#include "AllStarClient.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <random>

#include "../Common/Logger.h"

using namespace std::chrono;

namespace Bridge::AllStar {

namespace {

std::wstring Wide(const std::string& s) {
    std::wstring w;
    for (char c : s) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    return w;
}

constexpr auto kRetryBase = milliseconds(700);
constexpr int kMaxTries = 7;
constexpr auto kNoTrafficTimeout = seconds(40);
constexpr auto kPingInterval = seconds(10);
constexpr auto kAudioGap = milliseconds(300);
constexpr auto kReconnectDelay = seconds(30);

} // namespace

AllStarClient::AllStarClient(Settings settings) : m_settings(std::move(settings)) {}

AllStarClient::~AllStarClient() { Disconnect(); }

// ---------------------------------------------------------------------------
// start / stop
// ---------------------------------------------------------------------------

bool AllStarClient::Connect() {
    if (m_running) return true;
    if (m_settings.node.empty()) {
        Logger::Instance().Error(L"AllStar: no node number set - open AllStar > Settings.");
        return false;
    }
    m_boundToConfiguredPort = m_socket.Open(m_settings.localPort);
    if (!m_boundToConfiguredPort) {
        // Probably a real AllStar node (Asterisk) is running on this PC. We can still call out.
        Logger::Instance().Warning(L"AllStar: UDP port " + std::to_wstring(m_settings.localPort) +
                                   L" is in use (another AllStar node on this PC?) - using another port; "
                                   L"this link can call out but cannot be registered or called.");
        if (!m_socket.Open(0)) {
            Logger::Instance().Error(L"AllStar: cannot open a UDP socket.");
            return false;
        }
    }
    m_running = true;
    m_linked = false;
    m_call = Call{};
    m_nextAttempt = steady_clock::time_point{};
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopWorker = false;
        m_resolveRequested = m_resolveDone = false;
        m_registrationText = (m_settings.register_ && !m_settings.password.empty() && m_boundToConfiguredPort)
                                 ? L"registering..." : L"not registered";
        m_callText = m_settings.target.empty() ? L"no node chosen" : L"starting";
    }
    m_worker = std::thread([this] { WorkerLoop(); });
    Logger::Instance().Info(L"AllStar: node " + Wide(m_settings.node) +
                            (m_settings.target.empty() ? L"" : L", will link to node " + Wide(m_settings.target)));
    return true;
}

void AllStarClient::Disconnect() {
    if (!m_running) return;
    if (m_call.state == CallState::Up || m_call.state == CallState::Calling) EndCall(L"unlinked", true);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopWorker = true;
    }
    m_wake.notify_all();
    if (m_worker.joinable()) m_worker.join();
    m_running = false;
    m_linked = false;
    m_socket.Close();
}

void AllStarClient::WakeWorker() { m_wake.notify_all(); }

std::wstring AllStarClient::StatusText() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_callText + L"  |  " + m_registrationText;
}

// ---------------------------------------------------------------------------
// worker thread
// ---------------------------------------------------------------------------

void AllStarClient::WorkerLoop() {
    const bool wantRegistration = m_settings.register_ && !m_settings.password.empty() && m_boundToConfiguredPort;
    auto nextRegister = steady_clock::now();
    bool lastRegisteredOk = false;

    for (;;) {
        bool doResolve = false;
        bool doRegister = false;
        std::string target;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait_until(lock, wantRegistration ? nextRegister : steady_clock::now() + seconds(5),
                              [this] { return m_stopWorker || m_resolveRequested; });
            if (m_stopWorker) return;
            doResolve = m_resolveRequested;
            m_resolveRequested = false;
            target = m_settings.target;
            doRegister = wantRegistration && steady_clock::now() >= nextRegister;
        }

        if (doResolve) {
            Directory::Address addr;
            std::string error;
            bool ok = Directory::ResolveNode(target, addr, error);
            std::lock_guard<std::mutex> lock(m_mutex);
            m_resolveOk = ok;
            m_resolved = addr;
            m_resolveError = error;
            m_resolveDone = true;
        }

        if (doRegister) {
            Directory::RegisterResult r = Directory::Register(m_settings);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (r.ok) {
                    m_registrationText = L"registered as node " + Wide(m_settings.node) +
                                         (r.perceivedIp.empty() ? L"" : L" (" + Wide(r.perceivedIp) + L")");
                } else {
                    m_registrationText = L"registration failed: " + Wide(r.message);
                }
            }
            if (r.ok && !lastRegisteredOk) {
                Logger::Instance().Info(L"AllStar: registered node " + Wide(m_settings.node) + L" with AllStarLink" +
                                        (r.perceivedIp.empty() ? L"" : L" (seen as " + Wide(r.perceivedIp) + L")"));
            } else if (!r.ok) {
                Logger::Instance().Warning(L"AllStar: registration failed: " + Wide(r.message));
            }
            lastRegisteredOk = r.ok;
            nextRegister = steady_clock::now() + seconds(r.ok ? r.refreshSeconds : 60);
        }
    }
}

// ---------------------------------------------------------------------------
// outgoing call
// ---------------------------------------------------------------------------

uint32_t AllStarClient::ElapsedMs() const {
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now() - m_call.started).count());
}

void AllStarClient::SendRaw(const std::vector<uint8_t>& frame) {
    m_socket.SendTo(m_call.peer, ByteBuffer(frame.begin(), frame.end()));
}

void AllStarClient::SendReliable(uint8_t type, uint32_t subclass, const std::vector<uint8_t>& payload) {
    Pending p;
    p.outSeq = m_call.outSeq;
    p.frame = Iax::BuildFull(m_call.localNo, m_call.remoteNo, false, ElapsedMs(), m_call.outSeq, m_call.inSeq, type, subclass, payload);
    ++m_call.outSeq;
    p.nextRetry = steady_clock::now() + kRetryBase;
    SendRaw(p.frame);
    // Audio is not worth retransmitting late; everything else is.
    if (type != Iax::kVoice) m_call.pending.push_back(std::move(p));
}

void AllStarClient::SendAck(const Iax::Packet& p) {
    // An ACK carries our current sequence numbers without using one up.
    SendRaw(Iax::BuildFull(m_call.localNo, m_call.remoteNo ? m_call.remoteNo : p.sourceCall, false, p.timestamp, m_call.outSeq,
                           m_call.inSeq, Iax::kIax, Iax::kAck, {}));
}

void AllStarClient::AckUpTo(uint8_t inSeq) {
    // The peer has seen every frame of ours numbered below inSeq.
    auto& pending = m_call.pending;
    pending.erase(std::remove_if(pending.begin(), pending.end(),
                                 [&](const Pending& p) {
                                     const uint8_t ahead = static_cast<uint8_t>(inSeq - p.outSeq);
                                     return ahead >= 1 && ahead <= 128;
                                 }),
                  pending.end());
}

void AllStarClient::SendNew(const std::string& token) {
    std::vector<uint8_t> payload = m_call.newIes;
    Iax::IeWriter tail;
    if (token.empty()) tail.Empty(Iax::kIeCallToken);
    else tail.Str(Iax::kIeCallToken, token);
    payload.insert(payload.end(), tail.Data().begin(), tail.Data().end());
    m_call.outSeq = 0;
    m_call.inSeq = 0;
    m_call.pending.clear();
    SendReliable(Iax::kIax, Iax::kNew, payload);
}

void AllStarClient::StartCall() {
    // The target address has been looked up; place the call.
    Directory::Address addr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        addr = m_resolved;
        m_resolveDone = false;
        m_callText = L"calling node " + Wide(m_settings.target) + L" at " + Wide(addr.ip);
    }

    static std::mt19937 rng{std::random_device{}()};
    m_call = Call{};
    m_call.localNo = static_cast<uint16_t>(1 + rng() % 30000);
    m_call.peerIp = addr.ip;
    m_call.peer = UdpEndpoint{Wide(addr.ip), addr.port};
    m_call.peerNode = m_settings.target;
    m_call.started = steady_clock::now();
    m_call.lastRx = m_call.started;
    m_call.lastPing = m_call.started;
    m_call.state = CallState::Calling;

    Iax::IeWriter ies;
    ies.U16(Iax::kIeVersion, 2);
    ies.Str(Iax::kIeCalledNumber, m_settings.target);
    ies.Str(Iax::kIeCallingNumber, m_settings.node);
    ies.Str(Iax::kIeCallingName, m_settings.callsign.empty() ? m_settings.node : m_settings.callsign);
    ies.Str(Iax::kIeUsername, "radio");
    ies.U32(Iax::kIeFormat, Iax::kFormatUlaw);
    ies.U32(Iax::kIeCapability, Iax::kFormatUlaw);
    m_call.newIes = ies.Data();
    SendNew(""); // an empty call token asks the other node for one
}

void AllStarClient::EndCall(const wchar_t* why, bool sendHangup) {
    if (m_call.state == CallState::None) return;
    if (sendHangup && m_call.remoteNo != 0) {
        Iax::IeWriter ies;
        ies.Str(Iax::kIeCause, "Normal Clearing");
        std::vector<uint8_t> frame = Iax::BuildFull(m_call.localNo, m_call.remoteNo, false, ElapsedMs(), m_call.outSeq,
                                                    m_call.inSeq, Iax::kIax, Iax::kHangup, ies.Data());
        SendRaw(frame);
    }
    if (m_receiving) FinishReceiving();
    if (m_transmitting) m_transmitting = false;
    const bool wasUp = m_call.state == CallState::Up;
    m_call = Call{};
    m_linked = false;
    m_nextAttempt = steady_clock::now() + kReconnectDelay;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_callText = std::wstring(L"not linked (") + why + L")";
    }
    Logger::Instance().Info(std::wstring(L"AllStar: ") + (wasUp ? L"disconnected from node " : L"link to node ") + Wide(m_settings.target) +
                            L" ended - " + why);
}

// ---------------------------------------------------------------------------
// incoming packets
// ---------------------------------------------------------------------------

void AllStarClient::PollSocket() {
    for (int i = 0; i < 128; ++i) {
        ByteBuffer data;
        UdpEndpoint from;
        if (!m_socket.RecvFrom(data, from, 0) || data.empty()) break;
        Iax::Packet p;
        if (!Iax::Parse(data.data(), data.size(), p)) continue;
        std::string ip(from.host.begin(), from.host.end());
        HandlePacket(p, ip, from.port);
    }
}

void AllStarClient::HandlePacket(const Iax::Packet& p, const std::string& fromIp, uint16_t fromPort) {
    if (m_call.state != CallState::Calling && m_call.state != CallState::Up) return;
    if (fromIp != m_call.peerIp) return; // not our peer

    if (!p.full) { // mini voice frame
        if (m_call.state == CallState::Up && p.sourceCall == m_call.remoteNo) {
            m_call.lastRx = steady_clock::now();
            HandleVoice(p.payload.data(), p.payload.size());
        }
        return;
    }
    if (p.destCall != m_call.localNo) return;
    m_call.lastRx = steady_clock::now();
    m_call.peer.port = fromPort; // follow the peer if it answers from another port

    if (p.type == Iax::kIax) {
        if (p.subclass == Iax::kCallToken) {
            Iax::IeMap ies;
            if (Iax::ParseIes(p.payload, ies) && Iax::IePresent(ies, Iax::kIeCallToken) && !m_call.tokenSent) {
                m_call.tokenSent = true;
                SendNew(Iax::IeString(ies, Iax::kIeCallToken));
            }
            return;
        }
        if (p.subclass == Iax::kAck || p.subclass == Iax::kInval || p.subclass == Iax::kVnak) {
            AckUpTo(p.inSeq);
            if (p.subclass == Iax::kInval) EndCall(L"the other node did not recognise the call", false);
            return;
        }
    }

    // Every other full frame is numbered: take it in order, acknowledge it, and ack-count ours.
    AckUpTo(p.inSeq);
    if (m_call.remoteNo == 0) m_call.remoteNo = p.sourceCall;
    if (p.outSeq != m_call.inSeq) {
        const uint8_t behind = static_cast<uint8_t>(m_call.inSeq - p.outSeq);
        if (behind >= 1 && behind <= 128) SendAck(p); // a repeat of something we already have
        return;                                       // (a frame from the future is dropped; the peer resends)
    }
    ++m_call.inSeq;
    SendAck(p);

    switch (p.type) {
        case Iax::kIax: HandleIax(p); break;
        case Iax::kControl: HandleControl(p); break;
        case Iax::kVoice:
            if (p.subclass == Iax::kFormatUlaw) {
                HandleVoice(p.payload.data(), p.payload.size());
            } else if (!m_warnedFormat) {
                m_warnedFormat = true;
                Logger::Instance().Warning(L"AllStar: the other node is sending audio in a format this bridge does not "
                                           L"decode (code " + std::to_wstring(p.subclass) + L").");
            }
            break;
        default: break; // text and everything else: nothing needed
    }
}

void AllStarClient::HandleIax(const Iax::Packet& p) {
    switch (p.subclass) {
        case Iax::kAccept: {
            if (m_call.state != CallState::Calling) break;
            m_call.state = CallState::Up;
            m_linked = true;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_callText = L"linked to node " + Wide(m_settings.target);
            }
            Logger::Instance().Info(L"AllStar: linked to node " + Wide(m_settings.target));
            break;
        }
        case Iax::kPing:
            SendRaw(Iax::BuildFull(m_call.localNo, m_call.remoteNo, false, p.timestamp, m_call.outSeq, m_call.inSeq, Iax::kIax, Iax::kPong, {}));
            break;
        case Iax::kLagRq:
            SendRaw(Iax::BuildFull(m_call.localNo, m_call.remoteNo, false, p.timestamp, m_call.outSeq, m_call.inSeq, Iax::kIax, Iax::kLagRp, {}));
            break;
        case Iax::kHangup: EndCall(L"the other node hung up", false); break;
        case Iax::kReject: {
            Iax::IeMap ies;
            Iax::ParseIes(p.payload, ies);
            std::string cause = Iax::IeString(ies, Iax::kIeCause);
            EndCall((L"the other node refused the connection" + (cause.empty() ? std::wstring() : L": " + Wide(cause))).c_str(), false);
            break;
        }
        case Iax::kAuthReq:
            EndCall(L"the other node asks for a password (not supported)", true);
            break;
        default: break;
    }
}

void AllStarClient::HandleControl(const Iax::Packet& p) {
    switch (p.subclass) {
        case Iax::kCtlAnswer:
            m_call.answered = true;
            if (!m_call.sentNewKey) {
                m_call.sentNewKey = true;
                const std::string key = "!NEWKEY1!";
                std::vector<uint8_t> text(key.begin(), key.end());
                text.push_back(0); // text frames carry the terminating NUL
                SendReliable(Iax::kText, 0, text);
            }
            break;
        case Iax::kCtlRadioUnkey:
            if (m_receiving) FinishReceiving();
            break;
        case Iax::kCtlHangup:
        case Iax::kCtlBusy:
        case Iax::kCtlCongestion:
            EndCall(L"the other node is busy or unavailable", true);
            break;
        default: break;
    }
}

void AllStarClient::HandleVoice(const uint8_t* ulaw, size_t size) {
    if (!m_callback || size == 0) return;
    if (!m_receiving) {
        m_receiving = true;
        m_rxBuffer.clear();
        m_rxCaller = "node " + m_settings.target;
    }
    m_lastAudioRx = steady_clock::now();
    for (size_t i = 0; i < size; ++i) m_rxBuffer.push_back(Iax::UlawToLinear(ulaw[i]));
    while (m_rxBuffer.size() >= kSamplesPerFrame) {
        m_callback(m_rxCaller, m_rxBuffer.data(), false);
        m_rxBuffer.erase(m_rxBuffer.begin(), m_rxBuffer.begin() + kSamplesPerFrame);
    }
}

void AllStarClient::FinishReceiving() {
    if (!m_receiving) return;
    m_receiving = false;
    int16_t silence[kSamplesPerFrame] = {};
    if (m_callback) {
        // Pad out a partial frame so no audio is lost, then mark the end.
        if (!m_rxBuffer.empty()) {
            m_rxBuffer.resize(kSamplesPerFrame, 0);
            m_callback(m_rxCaller, m_rxBuffer.data(), false);
        }
        m_callback(m_rxCaller, silence, true);
    }
    m_rxBuffer.clear();
}

// ---------------------------------------------------------------------------
// housekeeping (engine thread, every tick)
// ---------------------------------------------------------------------------

void AllStarClient::Maintain() {
    const auto now = steady_clock::now();

    // Resend frames the peer has not acknowledged; give up after a while.
    for (Pending& p : m_call.pending) {
        if (now < p.nextRetry) continue;
        if (p.tries >= kMaxTries) {
            EndCall(m_call.state == CallState::Calling ? L"no answer from the other node" : L"the other node stopped answering", false);
            return;
        }
        ++p.tries;
        std::vector<uint8_t> again = p.frame;
        again[2] |= 0x80; // the "retransmission" flag
        SendRaw(again);
        p.nextRetry = now + kRetryBase * (1 << std::min(p.tries, 2));
    }

    if (m_call.state == CallState::Up) {
        if (now - m_call.lastPing > kPingInterval) {
            m_call.lastPing = now;
            SendReliable(Iax::kIax, Iax::kPing, {});
        }
        if (now - m_call.lastRx > kNoTrafficTimeout) {
            EndCall(L"no traffic from the other node", true);
            return;
        }
        if (m_receiving && now - m_lastAudioRx > kAudioGap) FinishReceiving();
    }
}

void AllStarClient::Tick() {
    if (!m_running) return;
    const auto now = steady_clock::now();

    if (m_call.state == CallState::None) {
        if (m_settings.target.empty() || now < m_nextAttempt) return;
        // Look the node up (worker thread); the call is placed when the answer is in.
        m_call.state = CallState::Resolving;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_resolveRequested = true;
            m_resolveDone = false;
            m_callText = L"looking up node " + Wide(m_settings.target);
        }
        WakeWorker();
        return;
    }

    if (m_call.state == CallState::Resolving) {
        bool done, ok;
        std::string error;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            done = m_resolveDone;
            ok = m_resolveOk;
            error = m_resolveError;
        }
        if (!done) return;
        if (!ok) {
            m_call = Call{};
            m_nextAttempt = now + kReconnectDelay;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_callText = L"cannot link: " + Wide(error);
                m_resolveDone = false;
            }
            Logger::Instance().Warning(L"AllStar: " + Wide(error));
            return;
        }
        StartCall();
        return;
    }

    PollSocket();
    if (m_call.state == CallState::Calling || m_call.state == CallState::Up) Maintain();
}

// ---------------------------------------------------------------------------
// audio toward the other node
// ---------------------------------------------------------------------------

void AllStarClient::BeginTransmit(const std::string& /*caller*/) {
    if (m_call.state != CallState::Up) return;
    m_transmitting = true;
    m_txBaseMs = ElapsedMs();
    m_txFrames = 0;
    m_call.sentFullVoice = false;
    // Harmless to nodes that go by the audio itself; required by nodes that wait for the key-up.
    SendReliable(Iax::kControl, Iax::kCtlRadioKey, {});
}

void AllStarClient::SendFrame(const int16_t* pcm160) {
    if (m_call.state != CallState::Up || !m_transmitting) return;
    uint8_t ulaw[kSamplesPerFrame];
    for (int i = 0; i < kSamplesPerFrame; ++i) ulaw[i] = Iax::LinearToUlaw(pcm160[i]);

    const uint32_t ts = m_txBaseMs + m_txFrames * 20;
    ++m_txFrames;
    // A full frame to start with, and whenever the 16-bit mini timestamp wraps.
    if (!m_call.sentFullVoice || (ts >> 16) != (m_call.lastFullVoiceTs >> 16)) {
        m_call.sentFullVoice = true;
        m_call.lastFullVoiceTs = ts;
        std::vector<uint8_t> frame = Iax::BuildFull(m_call.localNo, m_call.remoteNo, false, ts, m_call.outSeq, m_call.inSeq,
                                                    Iax::kVoice, Iax::kFormatUlaw, std::vector<uint8_t>(ulaw, ulaw + kSamplesPerFrame));
        ++m_call.outSeq;
        SendRaw(frame);
    } else {
        SendRaw(Iax::BuildMini(m_call.localNo, static_cast<uint16_t>(ts & 0xFFFF), ulaw, kSamplesPerFrame));
    }
}

void AllStarClient::EndTransmit() {
    if (!m_transmitting) return;
    m_transmitting = false;
    if (m_call.state == CallState::Up) SendReliable(Iax::kControl, Iax::kCtlRadioUnkey, {});
}

} // namespace Bridge::AllStar
