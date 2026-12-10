#include "M17Client.h"

#include <cstring>

#include "../Common/Logger.h"

namespace Bridge {
namespace M17 {

using namespace std::chrono;

namespace {
constexpr int kReconnectSeconds = 10;     // resend CONN until ACKN (mrefd: M17_RECONNECT_PERIOD)
constexpr int kKeepaliveSeconds = 3;      // mrefd pings every 3 s and expects a PONG back
constexpr int kInactivitySeconds = 30;    // mrefd: 10 x keepalive period
} // namespace

M17Client::M17Client() = default;

ByteBuffer M17Client::BuildLinkPacket(const char* magic, bool withModule) const {
    ByteBuffer packet(withModule ? 11 : 10, 0);
    std::memcpy(packet.data(), magic, 4);
    std::memcpy(packet.data() + 4, m_ourAddress.data(), 6);
    if (withModule) packet[10] = static_cast<uint8_t>(m_module);
    return packet;
}

bool M17Client::Connect(const std::wstring& host, uint16_t port, const std::string& ourCallsign, char module,
                        bool listenOnly) {
    m_ourCallsign = ourCallsign;
    m_ourAddress = EncodeAddress(ourCallsign);
    m_module = module;
    m_listenOnly = listenOnly;
    m_reflector = UdpEndpoint{host, port};
    m_linked = false;
    m_refused = false;

    if (!m_socket.Open(0)) {
        Logger::Instance().Error(L"M17Client: failed to open UDP socket: " + m_socket.LastError());
        return false;
    }
    SendConnect();
    auto now = steady_clock::now();
    m_lastConnectSent = now;
    m_lastRecvTime = now;
    m_lastPingSent = now;
    Logger::Instance().Info(L"M17Client: " + std::wstring(listenOnly ? L"LSTN" : L"CONN") + L" sent to " + host + L":" +
                             std::to_wstring(port) + L" module " + std::wstring(1, static_cast<wchar_t>(module)));
    return true;
}

void M17Client::SendConnect() {
    m_socket.SendTo(m_reflector, BuildLinkPacket(m_listenOnly ? "LSTN" : "CONN", true));
}

void M17Client::Disconnect() {
    if (m_socket.IsOpen()) {
        m_socket.SendTo(m_reflector, BuildLinkPacket("DISC", false));
        m_socket.Close();
    }
    m_linked = false;
}

void M17Client::Tick() {
    if (!m_socket.IsOpen()) return;

    for (int i = 0; i < 64; ++i) {
        ByteBuffer data;
        UdpEndpoint from;
        if (!m_socket.RecvFrom(data, from, 0)) {
            Logger::Instance().Error(L"M17Client: socket error on recv: " + m_socket.LastError());
            break;
        }
        if (data.empty()) break;
        HandlePacket(data);
    }

    auto now = steady_clock::now();
    if (!m_linked && !m_refused && duration_cast<seconds>(now - m_lastConnectSent).count() >= kReconnectSeconds) {
        SendConnect();
        m_lastConnectSent = now;
    }
    if (m_linked && duration_cast<seconds>(now - m_lastRecvTime).count() >= kInactivitySeconds) {
        Logger::Instance().Warning(L"M17Client: no traffic from the reflector for 30 s, relinking");
        m_linked = false;
        SendConnect();
        m_lastConnectSent = now;
    }
}

void M17Client::HandlePacket(const ByteBuffer& data) {
    m_lastRecvTime = steady_clock::now();
    if (data.size() < 4) return;

    if (std::memcmp(data.data(), "M17 ", 4) == 0) {
        StreamFrame frame;
        if (!ParseStreamPacket(data, frame)) {
            Logger::Instance().Warning(L"M17Client: dropped a stream packet with a bad size/CRC");
            return;
        }
        if (m_streamCallback) m_streamCallback(frame);
    } else if (std::memcmp(data.data(), "ACKN", 4) == 0) {
        if (!m_linked) {
            m_linked = true;
            Logger::Instance().Info(L"M17Client: reflector ACKed link request");
        }
    } else if (std::memcmp(data.data(), "NACK", 4) == 0) {
        m_linked = false;
        m_refused = true;
        Logger::Instance().Error(L"M17Client: reflector refused the link (NACK) - bad module, or this callsign is blocked");
    } else if (std::memcmp(data.data(), "PING", 4) == 0) {
        m_socket.SendTo(m_reflector, BuildLinkPacket("PONG", false));
    } else if (std::memcmp(data.data(), "DISC", 4) == 0) {
        Logger::Instance().Warning(L"M17Client: reflector disconnected us");
        m_linked = false;
    }
    // "M17P" (packet mode) and anything else is ignored.
}

void M17Client::SendVoice(uint16_t streamId, const std::string& srcCallsign, uint16_t frameNumber, bool last,
                          const uint8_t* payload16) {
    if (!m_socket.IsOpen() || !m_linked || m_listenOnly) return;
    StreamFrame frame;
    frame.streamId = streamId;
    frame.dst = BroadcastAddress();
    Address src = EncodeAddress(srcCallsign);
    bool empty = true;
    for (uint8_t b : src) if (b) empty = false;
    frame.src = empty ? m_ourAddress : src;
    frame.type = kTypeVoiceStream;
    frame.frameNumber = frameNumber;
    frame.lastFrame = last;
    std::memcpy(frame.payload.data(), payload16, kPayloadBytes);
    m_socket.SendTo(m_reflector, BuildStreamPacket(frame));
}

} // namespace M17
} // namespace Bridge
