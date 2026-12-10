#include "Sockets.h"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#ifndef SIO_UDP_CONNRESET
// Defined in mstcpip.h in principle, but pulling that header in reliably
// across SDK versions has been inconsistent; the value itself is a stable
// part of the Winsock2 vendor IOCTL numbering (_WSAIOW(IOC_VENDOR, 12)).
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

#include <mutex>

#pragma comment(lib, "ws2_32.lib")

namespace Bridge {

namespace {

std::once_flag g_wsaInitFlag;

void EnsureWsaStarted() {
    std::call_once(g_wsaInitFlag, [] {
        WSADATA wsaData{};
        WSAStartup(MAKEWORD(2, 2), &wsaData);
    });
}

} // namespace

uintptr_t UdpSocket::InvalidSocketValue() {
    return static_cast<uintptr_t>(INVALID_SOCKET);
}

UdpSocket::UdpSocket() : m_socket(InvalidSocketValue()) {
    EnsureWsaStarted();
}

UdpSocket::~UdpSocket() {
    Close();
}

bool UdpSocket::Open(uint16_t localPort) {
    Close();

    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        m_lastError = L"socket() failed";
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(localPort);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        m_lastError = L"bind() failed";
        closesocket(s);
        return false;
    }

    // Windows-specific: without this, an ICMP Port Unreachable received in
    // response to an earlier sendto() surfaces as WSAECONNRESET on a later
    // recvfrom() on this same UDP socket, and the socket keeps erroring on
    // every subsequent read. Not an actual error condition for a UDP client
    // that expects to probe/retry against reflectors that may not (yet) be
    // listening on the expected port.
    DWORD bytesReturned = 0;
    BOOL enableConnReset = FALSE;
    WSAIoctl(s, SIO_UDP_CONNRESET, &enableConnReset, sizeof(enableConnReset),
             nullptr, 0, &bytesReturned, nullptr, nullptr);

    m_socket = static_cast<uintptr_t>(s);
    return true;
}

void UdpSocket::Close() {
    if (m_socket != InvalidSocketValue()) {
        closesocket(static_cast<SOCKET>(m_socket));
        m_socket = InvalidSocketValue();
    }
}

bool UdpSocket::SendTo(const UdpEndpoint& dest, const ByteBuffer& data) {
    if (m_socket == InvalidSocketValue()) {
        return false;
    }

    int hostUtf8Len = WideCharToMultiByte(CP_UTF8, 0, dest.host.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string hostUtf8(hostUtf8Len > 0 ? hostUtf8Len - 1 : 0, '\0');
    if (hostUtf8Len > 0) {
        WideCharToMultiByte(CP_UTF8, 0, dest.host.c_str(), -1, hostUtf8.data(), hostUtf8Len, nullptr, nullptr);
    }

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* result = nullptr;
    if (getaddrinfo(hostUtf8.c_str(), nullptr, &hints, &result) != 0 || result == nullptr) {
        m_lastError = L"getaddrinfo failed for " + dest.host;
        return false;
    }

    sockaddr_in addr = *reinterpret_cast<sockaddr_in*>(result->ai_addr);
    addr.sin_port = htons(dest.port);
    freeaddrinfo(result);

    int sent = sendto(static_cast<SOCKET>(m_socket),
                       reinterpret_cast<const char*>(data.data()),
                       static_cast<int>(data.size()), 0,
                       reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    return sent == static_cast<int>(data.size());
}

bool UdpSocket::RecvFrom(ByteBuffer& outData, UdpEndpoint& fromWho, uint32_t timeoutMs) {
    outData.clear();
    if (m_socket == InvalidSocketValue()) {
        return false;
    }

    SOCKET s = static_cast<SOCKET>(m_socket);

    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(s, &readSet);
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;

    int selectResult = select(0, &readSet, nullptr, nullptr, &tv);
    if (selectResult == SOCKET_ERROR) {
        m_lastError = L"select() failed";
        return false;
    }
    if (selectResult == 0) {
        return true; // timeout, no data
    }

    Byte buffer[2048];
    sockaddr_in fromAddr{};
    int fromLen = sizeof(fromAddr);
    int received = recvfrom(s, reinterpret_cast<char*>(buffer), sizeof(buffer), 0,
                             reinterpret_cast<sockaddr*>(&fromAddr), &fromLen);
    if (received == SOCKET_ERROR) {
        m_lastError = L"recvfrom() failed";
        return false;
    }

    outData.assign(buffer, buffer + received);

    wchar_t hostBuf[64]{};
    InetNtopW(AF_INET, &fromAddr.sin_addr, hostBuf, _countof(hostBuf));
    fromWho.host = hostBuf;
    fromWho.port = ntohs(fromAddr.sin_port);
    return true;
}

} // namespace Bridge
