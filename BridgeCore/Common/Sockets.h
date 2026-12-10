#pragma once

#include <cstdint>
#include <string>

#include "Types.h"

namespace Bridge {

struct UdpEndpoint {
    std::wstring host;
    uint16_t port = 0;
};

// RAII wrapper around a Winsock2 UDP socket. One process-wide WSAStartup is
// managed internally via a reference-counted static; callers just construct
// UdpSocket instances as needed.
class UdpSocket {
public:
    UdpSocket();
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    // Binds to INADDR_ANY on localPort (0 = let the OS pick an ephemeral port).
    bool Open(uint16_t localPort = 0);
    void Close();
    bool IsOpen() const { return m_socket != InvalidSocketValue(); }

    bool SendTo(const UdpEndpoint& dest, const ByteBuffer& data);

    // Non-blocking-ish receive: waits up to timeoutMs for a datagram via
    // select(). Returns true (with outData possibly empty) on timeout;
    // false only on a hard socket error.
    bool RecvFrom(ByteBuffer& outData, UdpEndpoint& fromWho, uint32_t timeoutMs);

    // The raw OS socket handle, exposed so worker threads can wait on it with
    // WSAEventSelect/WaitForMultipleObjects alongside a stop-event.
    uintptr_t NativeHandle() const { return m_socket; }

    std::wstring LastError() const { return m_lastError; }

private:
    static uintptr_t InvalidSocketValue();

    uintptr_t m_socket;
    std::wstring m_lastError;
};

} // namespace Bridge
