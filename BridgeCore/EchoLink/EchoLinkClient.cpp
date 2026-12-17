#include "EchoLinkClient.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "../Common/Logger.h"

namespace Bridge::EchoLink {

using namespace std::chrono;
using Packets::kAudioPort;
using Packets::kControlPort;

namespace {

std::wstring Wide(const std::string& s) {
    std::wstring w;
    w.reserve(s.size());
    for (char c : s) w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    return w;
}

std::string Upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string TrimSpaces(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// "W1AW-R" -> "W1AW": the callsign without its -L / -R tag.
std::string BaseOf(const std::string& call) {
    std::string up = Upper(call);
    size_t dash = up.find('-');
    return dash == std::string::npos ? up : up.substr(0, dash);
}

constexpr auto kSdesRetry = seconds(4);
constexpr int kMaxConnectTries = 6;
constexpr auto kKeepAlive = seconds(10);
constexpr auto kPeerTimeout = seconds(50);
constexpr auto kAudioGap = milliseconds(300); // no audio for this long = the other station let go
constexpr auto kReconnectDelay = seconds(30);

} // namespace

EchoLinkClient::EchoLinkClient(Settings settings) : m_settings(std::move(settings)) {
    m_settings.callsign = Upper(m_settings.callsign);
}

EchoLinkClient::~EchoLinkClient() { Disconnect(); }

// ---------------------------------------------------------------------------
// connect / disconnect
// ---------------------------------------------------------------------------

bool EchoLinkClient::Connect() {
    if (m_running) return true;
    if (m_settings.callsign.empty() || m_settings.password.empty()) {
        Logger::Instance().Error(L"EchoLink: enter your EchoLink callsign and password first.");
        return false;
    }
    if (m_settings.useProxy) {
        if (m_settings.proxyHost.empty()) {
            Logger::Instance().Error(L"EchoLink: the proxy is switched on but no proxy host is set (EchoLink > Settings).");
            return false;
        }
        m_proxy.Start(m_settings.proxyHost, m_settings.proxyPort, m_settings.callsign, m_settings.proxyPassword);
    } else if (!m_audioSocket.Open(kAudioPort) || !m_ctrlSocket.Open(kControlPort)) {
        Logger::Instance().Error(L"EchoLink: cannot open UDP ports 5198/5199 - is the EchoLink program (or another "
                                 L"EchoLink gateway) running on this PC?");
        m_audioSocket.Close();
        m_ctrlSocket.Close();
        return false;
    }

    m_peer = Peer{};
    m_peerConnected = false;
    m_receiving = false;
    m_transmitting = false;
    m_txFrameCount = 0;
    m_nextOutboundAttempt = steady_clock::now();
    m_registered = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopDirectory = false;
        m_listRequested = true;
        m_directoryMessage = L"logging in...";
        m_peerText.clear();
        m_stations = Directory::LoadCache(); // something to resolve names against until the download is done
    }
    m_running = true;
    m_directoryThread = std::thread([this] { DirectoryLoop(); });
    Logger::Instance().Info(L"EchoLink: logging in to the directory as " + Wide(m_settings.callsign) +
                             (m_settings.target.empty() ? L"" : L", will connect to " + Wide(m_settings.target)));
    return true;
}

void EchoLinkClient::Disconnect() {
    if (!m_running) return;
    if (m_peer.state != PeerState::None) DropPeer(L"link closed", true);
    m_running = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopDirectory = true;
    }
    m_wake.notify_all();
    if (m_directoryThread.joinable()) m_directoryThread.join();
    m_registered = false;
    m_proxy.Stop();
    m_audioSocket.Close();
    m_ctrlSocket.Close();
}

bool EchoLinkClient::IsLinked() const { return m_running && m_registered; }

std::vector<Station> EchoLinkClient::Stations() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_stations;
}

std::wstring EchoLinkClient::StatusText() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::wstring text = m_registered ? L"logged in" : (L"not logged in: " + m_directoryMessage);
    if (!m_peerText.empty()) text += L"; " + m_peerText;
    return text;
}

// ---------------------------------------------------------------------------
// directory worker thread
// ---------------------------------------------------------------------------

void EchoLinkClient::WakeDirectory() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listRequested = true;
    }
    m_wake.notify_all();
}

void EchoLinkClient::DirectoryLoop() {
    const TcpExchangeFn exchange = m_settings.useProxy ? m_proxy.Exchange() : Directory::DirectExchange();
    std::string lastMessage;

    for (;;) {
        if (m_settings.useProxy) {
            // Nothing works until the proxy is up; keep trying quietly.
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_directoryMessage = L"waiting for the proxy (" + m_proxy.Status() + L")";
                m_wake.wait_for(lock, std::chrono::milliseconds(m_proxy.Ready() ? 0 : 1000), [this] { return m_stopDirectory; });
                if (m_stopDirectory) break;
            }
            if (!m_proxy.Ready()) continue;
        }
        Directory::Result login = Directory::Login(m_settings, Presence::Online, exchange);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_stopDirectory) break;
            m_directoryMessage = Wide(login.message);
        }
        if (login.message != lastMessage || login.ok != m_registered.load()) {
            lastMessage = login.message;
            if (login.ok) {
                Logger::Instance().Info(L"EchoLink: logged in to the directory");
            } else {
                Logger::Instance().Error(L"EchoLink: directory login failed: " + Wide(login.message));
            }
        }
        m_registered = login.ok;

        bool wantList;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            wantList = login.ok && (m_listRequested || steady_clock::now() - m_listFetchedAt > minutes(10));
        }
        if (wantList) {
            std::vector<Station> list;
            Directory::Result fetched = Directory::FetchStations(m_settings, exchange, list);
            if (fetched.ok && !list.empty()) {
                Directory::SaveCache(list);
                std::lock_guard<std::mutex> lock(m_mutex);
                m_stations = std::move(list);
                m_listFetchedAt = steady_clock::now();
                m_listRequested = false;
                Logger::Instance().Info(L"EchoLink: station list updated (" + std::to_wstring(m_stations.size()) +
                                         L" stations online)");
            } else {
                Logger::Instance().Warning(L"EchoLink: could not download the station list: " + Wide(fetched.message));
            }
        }

        // Stay listed: log in again every 5 minutes (sooner after a failure).
        std::unique_lock<std::mutex> lock(m_mutex);
        auto wait = login.ok ? minutes(5) : seconds(login.message.find("validat") != std::string::npos ? 300 : 30);
        m_wake.wait_for(lock, wait, [this] { return m_stopDirectory; });
        if (m_stopDirectory) break;
    }

    if (m_registered) Directory::Login(m_settings, Presence::Offline, exchange, 3000);
}

// ---------------------------------------------------------------------------
// sockets
// ---------------------------------------------------------------------------

void EchoLinkClient::SendControl(const std::string& ip, const std::vector<uint8_t>& packet) {
    if (m_settings.useProxy) return m_proxy.SendControl(ip, packet);
    m_ctrlSocket.SendTo(UdpEndpoint{Wide(ip), static_cast<uint16_t>(kControlPort)}, ByteBuffer(packet.begin(), packet.end()));
}

void EchoLinkClient::SendAudio(const std::string& ip, const std::vector<uint8_t>& packet) {
    if (m_settings.useProxy) return m_proxy.SendAudio(ip, packet);
    m_audioSocket.SendTo(UdpEndpoint{Wide(ip), static_cast<uint16_t>(kAudioPort)}, ByteBuffer(packet.begin(), packet.end()));
}

void EchoLinkClient::SendSdes(const std::string& ip) {
    SendControl(ip, Packets::BuildSdes(m_settings.callsign, m_settings.description));
    m_peer.lastSdesSent = steady_clock::now();
}

namespace {
// Packet-level trace of the first few packets, to diagnose connection problems.
std::wstring Describe(const char* kind, const std::string& ip, uint16_t port, const std::vector<uint8_t>& d) {
    std::wstring s = std::wstring(L"EchoLink rx ") + std::wstring(kind, kind + strlen(kind)) + L" from " +
                     std::wstring(ip.begin(), ip.end()) + L":" + std::to_wstring(port) + L", " + std::to_wstring(d.size()) +
                     L" bytes:";
    const wchar_t* hex = L"0123456789abcdef";
    for (size_t i = 0; i < d.size() && i < 24; ++i) {
        s += L' ';
        s += hex[d[i] >> 4];
        s += hex[d[i] & 15];
    }
    return s;
}
} // namespace

void EchoLinkClient::PollSockets() {
    if (m_settings.useProxy) {
        ProxyConnection::UdpPacket packet;
        for (int i = 0; i < 64 && m_proxy.PopControl(packet); ++i) HandleControl(packet.ip, packet.data);
        for (int i = 0; i < 64 && m_proxy.PopAudio(packet); ++i) HandleAudio(packet.ip, packet.data);
        return;
    }
    for (int i = 0; i < 64; ++i) {
        ByteBuffer data;
        UdpEndpoint from;
        if (!m_ctrlSocket.RecvFrom(data, from, 0) || data.empty()) break;
        std::string ip(from.host.begin(), from.host.end());
        if (m_traceCount < 40) {
            ++m_traceCount;
            Logger::Instance().Info(Describe("ctrl", ip, from.port, std::vector<uint8_t>(data.begin(), data.end())));
        }
        HandleControl(ip, std::vector<uint8_t>(data.begin(), data.end()));
    }
    for (int i = 0; i < 64; ++i) {
        ByteBuffer data;
        UdpEndpoint from;
        if (!m_audioSocket.RecvFrom(data, from, 0) || data.empty()) break;
        std::string ip(from.host.begin(), from.host.end());
        if (m_traceCount < 40 && !(data.size() > 100 && data[0] == 0xC0)) {
            ++m_traceCount;
            Logger::Instance().Info(Describe("audio", ip, from.port, std::vector<uint8_t>(data.begin(), data.end())));
        }
        HandleAudio(ip, std::vector<uint8_t>(data.begin(), data.end()));
    }
}

// ---------------------------------------------------------------------------
// connection handling
// ---------------------------------------------------------------------------

void EchoLinkClient::Tick() {
    if (!m_running) return;
    PollSockets();
    MaintainPeer();
    if (m_receiving && steady_clock::now() - m_lastAudioRx > kAudioGap) FinishReceiving(true);
}

void EchoLinkClient::HandleControl(const std::string& fromIp, const std::vector<uint8_t>& data) {
    const uint8_t* p = data.data();
    const bool fromPeer = m_peer.state != PeerState::None && fromIp == m_peer.ip;

    if (!fromPeer) {
        if (Packets::IsSdes(p, data.size())) HandleIncomingRequest(fromIp, data);
        return;
    }

    m_peer.lastRx = steady_clock::now();
    if (Packets::IsBye(p, data.size())) {
        DropPeer(L"the other station disconnected", false);
        return;
    }
    if (Packets::IsSdes(p, data.size())) {
        std::string call, name;
        Packets::SplitName(Packets::GetSdesItem(p, data.size(), Packets::kSdesName), call, name);
        if (!call.empty()) m_peer.callsign = call;
        if (!name.empty()) m_peer.name = TrimSpaces(name);

        if (m_peer.state == PeerState::Connecting) {
            m_peer.state = PeerState::Connected;
            m_peer.retries = 0;
            m_peerConnected = true;
            Logger::Instance().Info(L"EchoLink: connected to " + Wide(m_peer.callsign) +
                                     (m_peer.name.empty() ? L"" : L" (" + Wide(m_peer.name) + L")"));
            SendAudio(m_peer.ip, Packets::BuildInfoPacket("DV-Bridge by K5WH\n" + m_settings.description + "\n"));
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_peerText = L"connected to " + Wide(m_peer.callsign);
    }
}

void EchoLinkClient::HandleIncomingRequest(const std::string& fromIp, const std::vector<uint8_t>& data) {
    std::string call, name;
    Packets::SplitName(Packets::GetSdesItem(data.data(), data.size(), Packets::kSdesName), call, name);
    name = TrimSpaces(name);

    auto refuse = [&](const std::wstring& why) {
        Logger::Instance().Info(L"EchoLink: refused a connection from " + Wide(call.empty() ? fromIp : call) + L" (" +
                                 Wide(fromIp) + L"): " + why);
        SendControl(fromIp, Packets::BuildBye());
    };

    if (!m_settings.allowIncoming) return refuse(L"incoming connections are switched off");
    if (call.empty()) return refuse(L"no callsign in the request");
    if (m_peer.state != PeerState::None) return refuse(L"busy with another station");

    // EchoLink stations prove who they are by being in the directory with this address.
    std::vector<Station> list = Stations();
    if (list.empty()) return refuse(L"the station list has not been downloaded yet");
    const Station* st = FindStation(call, list);
    if (!st) return refuse(L"not found in the EchoLink directory");
    if (st->ip != fromIp) return refuse(L"the address does not match the directory entry (" + Wide(st->ip) + L")");
    if (!CallerAllowed(call)) return refuse(L"not on the allowed list");

    m_peer = Peer{};
    m_peer.state = PeerState::Connected;
    m_peer.ip = fromIp;
    m_peer.callsign = call;
    m_peer.name = name;
    m_peer.inbound = true;
    m_peer.lastRx = steady_clock::now();
    m_peerConnected = true;
    SendSdes(fromIp);
    SendAudio(fromIp, Packets::BuildInfoPacket("DV-Bridge by K5WH\n" + m_settings.description + "\n"));
    Logger::Instance().Info(L"EchoLink: accepted a connection from " + Wide(call) +
                             (name.empty() ? L"" : L" (" + Wide(name) + L")"));
    std::lock_guard<std::mutex> lock(m_mutex);
    m_peerText = L"connected to " + Wide(call) + L" (incoming)";
}

void EchoLinkClient::HandleAudio(const std::string& fromIp, const std::vector<uint8_t>& data) {
    if (m_peer.state != PeerState::Connected || fromIp != m_peer.ip) return;
    m_peer.lastRx = steady_clock::now();

    const uint8_t* payload = Packets::VoicePayload(data.data(), data.size());
    if (!payload) return; // info / chat text, or a codec we do not speak

    if (!m_callback) return;
    m_lastAudioRx = steady_clock::now();
    m_receiving = true;
    for (size_t i = 0; i < Packets::kGsmFramesPerPacket; ++i) {
        int16_t pcm[GsmCodec::kSamplesPerFrame];
        if (!m_decoder.Decode(payload + i * Packets::kGsmFrameBytes, pcm)) continue;
        m_callback(m_peer.callsign, pcm, false);
    }
}

void EchoLinkClient::FinishReceiving(bool sendEnd) {
    if (!m_receiving) return;
    m_receiving = false;
    if (sendEnd && m_callback) {
        int16_t silence[GsmCodec::kSamplesPerFrame] = {};
        m_callback(m_peer.callsign, silence, true);
    }
}

void EchoLinkClient::MaintainPeer() {
    const auto now = steady_clock::now();
    switch (m_peer.state) {
        case PeerState::None:
            if (!m_settings.target.empty() && m_registered && now >= m_nextOutboundAttempt) StartOutbound();
            break;

        case PeerState::Connecting:
            if (now - m_peer.lastSdesSent >= kSdesRetry) {
                if (++m_peer.retries >= kMaxConnectTries) {
                    DropPeer(L"no answer from the station", false);
                } else {
                    SendSdes(m_peer.ip);
                }
            }
            break;

        case PeerState::Connected:
            if (now - m_peer.lastSdesSent >= kKeepAlive) SendSdes(m_peer.ip);
            if (now - m_peer.lastRx > kPeerTimeout) DropPeer(L"the connection timed out", true);
            break;
    }
}

const Station* EchoLinkClient::FindStation(const std::string& callsign, const std::vector<Station>& list) const {
    const std::string want = Upper(callsign);
    const std::string starred = "*" + want + "*";
    for (const Station& st : list) {
        std::string have = Upper(st.callsign);
        if (have == want || have == starred) return &st;
    }
    return nullptr;
}

void EchoLinkClient::StartOutbound() {
    const auto now = steady_clock::now();
    std::vector<Station> list = Stations();
    const Station* st = FindStation(m_settings.target, list);
    if (!st) {
        m_nextOutboundAttempt = now + kReconnectDelay;
        Logger::Instance().Warning(L"EchoLink: " + Wide(m_settings.target) +
                                    L" is not in the directory (not online?) - will look again in 30 s");
        return;
    }
    m_peer = Peer{};
    m_peer.state = PeerState::Connecting;
    m_peer.ip = st->ip;
    m_peer.callsign = st->callsign;
    m_peer.lastRx = now;
    Logger::Instance().Info(L"EchoLink: connecting to " + Wide(st->callsign) + L" at " + Wide(st->ip));
    SendSdes(st->ip);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_peerText = L"connecting to " + Wide(st->callsign);
}

void EchoLinkClient::DropPeer(const wchar_t* why, bool sendBye) {
    if (m_peer.state == PeerState::None) return;
    FinishReceiving(true);
    if (sendBye) SendControl(m_peer.ip, Packets::BuildBye());
    Logger::Instance().Info(L"EchoLink: disconnected from " + Wide(m_peer.callsign) + L" - " + why);
    const bool wasInbound = m_peer.inbound;
    m_peer = Peer{};
    m_peerConnected = false;
    m_transmitting = false;
    m_txFrameCount = 0;
    m_nextOutboundAttempt = steady_clock::now() + (wasInbound ? seconds(5) : kReconnectDelay);
    std::lock_guard<std::mutex> lock(m_mutex);
    m_peerText.clear();
}

bool EchoLinkClient::CallerAllowed(const std::string& callsign) const {
    if (TrimSpaces(m_settings.allowedCallers).empty()) return true;
    const std::string base = BaseOf(callsign);
    const std::string full = Upper(callsign);
    size_t pos = 0;
    const std::string& list = m_settings.allowedCallers;
    while (pos <= list.size()) {
        size_t comma = list.find_first_of(",; ", pos);
        std::string item = TrimSpaces(list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
        if (!item.empty() && (Upper(item) == full || Upper(item) == base)) return true;
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return false;
}

// ---------------------------------------------------------------------------
// transmit toward the remote station
// ---------------------------------------------------------------------------

void EchoLinkClient::BeginTransmit(const std::string& /*caller*/) {
    m_encoder.Reset();
    m_txFrameCount = 0;
    m_transmitting = m_peer.state == PeerState::Connected;
}

void EchoLinkClient::SendFrame(const int16_t* pcm160) {
    if (!m_transmitting || m_peer.state != PeerState::Connected) return;
    m_encoder.Encode(pcm160, m_txFrames + m_txFrameCount * Packets::kGsmFrameBytes);
    if (++m_txFrameCount == Packets::kGsmFramesPerPacket) {
        SendAudio(m_peer.ip, Packets::BuildVoicePacket(m_txSequence++, m_txFrames));
        m_txFrameCount = 0;
    }
}

void EchoLinkClient::EndTransmit() {
    if (m_transmitting && m_txFrameCount > 0 && m_peer.state == PeerState::Connected) {
        const int16_t silence[GsmCodec::kSamplesPerFrame] = {};
        while (m_txFrameCount < Packets::kGsmFramesPerPacket) {
            m_encoder.Encode(silence, m_txFrames + m_txFrameCount * Packets::kGsmFrameBytes);
            ++m_txFrameCount;
        }
        SendAudio(m_peer.ip, Packets::BuildVoicePacket(m_txSequence++, m_txFrames));
    }
    m_txFrameCount = 0;
    m_transmitting = false;
}

} // namespace Bridge::EchoLink
