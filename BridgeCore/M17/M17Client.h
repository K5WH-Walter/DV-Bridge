#pragma once

#include <chrono>
#include <functional>
#include <string>

#include "../Common/Sockets.h"
#include "M17Frame.h"

namespace Bridge {
namespace M17 {

// M17 reflector client (UDP). Links to one module of an M17 reflector
// (e.g. M17-555 module A), answers its keepalives, delivers received voice
// stream packets and sends the bridge's own.
class M17Client {
public:
    M17Client();

    // listenOnly: use LSTN instead of CONN (receive only; used by the monitor tool).
    bool Connect(const std::wstring& host, uint16_t port, const std::string& ourCallsign, char module,
                 bool listenOnly = false);
    void Disconnect();
    bool IsLinked() const { return m_linked; }
    void Tick();

    using StreamCallback = std::function<void(const StreamFrame&)>;
    void SetStreamCallback(StreamCallback callback) { m_streamCallback = std::move(callback); }

    // Sends one 40 ms voice frame of a stream. `srcCallsign` names the
    // originating station (falls back to the bridge's own callsign if it
    // can't be encoded); `streamId` must be non-zero and constant for a stream.
    void SendVoice(uint16_t streamId, const std::string& srcCallsign, uint16_t frameNumber, bool last,
                   const uint8_t* payload16);

private:
    ByteBuffer BuildLinkPacket(const char* magic, bool withModule) const;
    void HandlePacket(const ByteBuffer& data);
    void SendConnect();

    UdpSocket m_socket;
    UdpEndpoint m_reflector;
    std::string m_ourCallsign;
    Address m_ourAddress{};
    char m_module = 'A';
    bool m_listenOnly = false;
    bool m_linked = false;
    bool m_refused = false;

    std::chrono::steady_clock::time_point m_lastConnectSent;
    std::chrono::steady_clock::time_point m_lastRecvTime;
    std::chrono::steady_clock::time_point m_lastPingSent;

    StreamCallback m_streamCallback;
};

} // namespace M17
} // namespace Bridge
