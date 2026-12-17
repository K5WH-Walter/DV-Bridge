#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "EchoLinkDirectory.h"

namespace Bridge::EchoLink {

// A connection to an EchoLink proxy server. The proxy sits on the open internet
// and relays everything EchoLink needs - the directory TCP session and the UDP
// audio and control packets - over one outgoing TCP connection, so this PC
// needs no open ports.
//
// Wire format (after a login handshake: the server sends an 8 byte nonce, we
// answer "<callsign>\n" + MD5(PASSWORD + nonce)): a stream of blocks of
//   type (1) | remote IPv4 (4, as dotted octets) | data length (4, little endian) | data
// with types 1 TCP_OPEN, 2 TCP_DATA, 3 TCP_CLOSE, 4 TCP_STATUS, 5 UDP_DATA,
// 6 UDP_CONTROL, 7 SYSTEM.
class ProxyConnection {
public:
    struct UdpPacket {
        std::string ip;
        std::vector<uint8_t> data;
    };

    ProxyConnection() = default;
    ~ProxyConnection() { Stop(); }
    ProxyConnection(const ProxyConnection&) = delete;
    ProxyConnection& operator=(const ProxyConnection&) = delete;

    void Start(const std::string& host, uint16_t port, const std::string& callsign, const std::string& password);
    void Stop();

    bool Ready() const { return m_ready; }
    std::wstring Status() const;

    // UDP through the proxy.
    void SendAudio(const std::string& ip, const std::vector<uint8_t>& data) { SendBlock(kUdpData, ip, data); }
    void SendControl(const std::string& ip, const std::vector<uint8_t>& data) { SendBlock(kUdpControl, ip, data); }
    bool PopAudio(UdpPacket& out) { return Pop(m_audioIn, out); }
    bool PopControl(UdpPacket& out) { return Pop(m_ctrlIn, out); }

    // One directory TCP exchange through the proxy (the same shape as the direct one).
    TcpExchangeFn Exchange();

    // Pure helpers, split out for testing.
    static std::vector<uint8_t> BuildBlock(uint8_t type, const std::string& ip, const std::vector<uint8_t>& data);
    static std::vector<uint8_t> BuildAuth(const std::string& callsign, const std::string& password,
                                          const uint8_t nonce[8]);

private:
    enum : uint8_t { kTcpOpen = 1, kTcpData = 2, kTcpClose = 3, kTcpStatus = 4, kUdpData = 5, kUdpControl = 6, kSystem = 7 };

    void Loop();
    bool ConnectAndLogin();
    void ReadLoop();
    void HandleBlock(uint8_t type, const std::string& ip, const uint8_t* data, size_t len);
    bool SendBlock(uint8_t type, const std::string& ip, const std::vector<uint8_t>& data);
    bool SendRaw(const void* data, size_t len);
    void CloseSocket();
    bool Pop(std::deque<UdpPacket>& queue, UdpPacket& out);
    void SetStatus(const std::wstring& text);

    std::string m_host, m_callsign, m_password;
    uint16_t m_port = 8100;

    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_ready{false};
    std::atomic<uintptr_t> m_socket{~static_cast<uintptr_t>(0)};
    std::mutex m_sendMutex;

    mutable std::mutex m_mutex; // guards everything below
    std::condition_variable m_cv;
    std::deque<UdpPacket> m_audioIn, m_ctrlIn;
    std::wstring m_status = L"not started";
    // the one TCP stream (the directory session)
    int m_tcpStatus = -1; // -1 = no answer yet, 0 = open, other = refused
    std::string m_tcpData;
    bool m_tcpClosed = false;
    std::mutex m_exchangeMutex; // one directory session at a time
};

} // namespace Bridge::EchoLink
