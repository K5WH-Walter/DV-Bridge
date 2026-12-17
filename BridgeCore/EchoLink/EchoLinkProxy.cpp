#define NOMINMAX
#include "EchoLinkProxy.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>

#include <algorithm>
#include <chrono>
#include <cstring>

#include "../Common/Logger.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")

namespace Bridge::EchoLink {

namespace {

constexpr size_t kHeaderBytes = 9;
constexpr size_t kNonceBytes = 8;
constexpr size_t kMaxQueue = 600;

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

bool Md5(const std::vector<uint8_t>& in, uint8_t out[16]) {
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_MD5, 0, 0, &hash)) {
            DWORD len = 16;
            ok = CryptHashData(hash, in.data(), static_cast<DWORD>(in.size()), 0) &&
                 CryptGetHashParam(hash, HP_HASHVAL, out, &len, 0) && len == 16;
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    return ok;
}

bool ParseIpv4(const std::string& ip, uint8_t out[4]) {
    in_addr addr{};
    if (InetPtonA(AF_INET, ip.c_str(), &addr) != 1) return false;
    std::memcpy(out, &addr, 4); // network order = dotted octet order
    return true;
}

std::string FormatIpv4(const uint8_t b[4]) {
    return std::to_string(b[0]) + "." + std::to_string(b[1]) + "." + std::to_string(b[2]) + "." + std::to_string(b[3]);
}

// First IPv4 address of a host name.
bool Resolve(const std::string& host, std::string& ipOut) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &list) != 0 || !list) return false;
    char buffer[64] = {};
    InetNtopA(AF_INET, &reinterpret_cast<sockaddr_in*>(list->ai_addr)->sin_addr, buffer, sizeof(buffer));
    freeaddrinfo(list);
    ipOut = buffer;
    return true;
}

} // namespace

std::vector<uint8_t> ProxyConnection::BuildBlock(uint8_t type, const std::string& ip, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> out(kHeaderBytes + data.size());
    out[0] = type;
    uint8_t octets[4] = {0, 0, 0, 0};
    if (!ip.empty()) ParseIpv4(ip, octets);
    std::memcpy(&out[1], octets, 4);
    const uint32_t n = static_cast<uint32_t>(data.size());
    out[5] = static_cast<uint8_t>(n);
    out[6] = static_cast<uint8_t>(n >> 8);
    out[7] = static_cast<uint8_t>(n >> 16);
    out[8] = static_cast<uint8_t>(n >> 24);
    if (!data.empty()) std::memcpy(&out[kHeaderBytes], data.data(), data.size());
    return out;
}

std::vector<uint8_t> ProxyConnection::BuildAuth(const std::string& callsign, const std::string& password,
                                                const uint8_t nonce[8]) {
    std::string pw = password.empty() ? "PUBLIC" : password;
    if (!password.empty()) {
        for (char& c : pw) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    }
    std::vector<uint8_t> digestInput(pw.begin(), pw.end());
    digestInput.insert(digestInput.end(), nonce, nonce + kNonceBytes);
    uint8_t digest[16] = {};
    Md5(digestInput, digest);

    std::vector<uint8_t> out(callsign.begin(), callsign.end());
    out.push_back('\n');
    out.insert(out.end(), digest, digest + 16);
    return out;
}

void ProxyConnection::Start(const std::string& host, uint16_t port, const std::string& callsign,
                            const std::string& password) {
    Stop();
    m_host = host;
    m_port = port ? port : 8100;
    m_callsign = callsign;
    m_password = password;
    m_stop = false;
    m_ready = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_audioIn.clear();
        m_ctrlIn.clear();
        m_status = L"connecting to the proxy";
    }
    m_thread = std::thread([this] { Loop(); });
}

void ProxyConnection::Stop() {
    m_stop = true;
    m_cv.notify_all();
    CloseSocket();
    if (m_thread.joinable()) m_thread.join();
    m_ready = false;
}

std::wstring ProxyConnection::Status() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

void ProxyConnection::SetStatus(const std::wstring& text) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_status = text;
}

void ProxyConnection::CloseSocket() {
    uintptr_t s = m_socket.exchange(~static_cast<uintptr_t>(0));
    if (s != ~static_cast<uintptr_t>(0)) {
        shutdown(static_cast<SOCKET>(s), SD_BOTH);
        closesocket(static_cast<SOCKET>(s));
    }
}

bool ProxyConnection::Pop(std::deque<UdpPacket>& queue, UdpPacket& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (queue.empty()) return false;
    out = std::move(queue.front());
    queue.pop_front();
    return true;
}

bool ProxyConnection::SendRaw(const void* data, size_t len) {
    std::lock_guard<std::mutex> lock(m_sendMutex);
    uintptr_t s = m_socket.load();
    if (s == ~static_cast<uintptr_t>(0)) return false;
    const char* p = static_cast<const char*>(data);
    while (len > 0) {
        int n = send(static_cast<SOCKET>(s), p, static_cast<int>(len), 0);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool ProxyConnection::SendBlock(uint8_t type, const std::string& ip, const std::vector<uint8_t>& data) {
    if (!m_ready) return false;
    return SendRaw(BuildBlock(type, ip, data).data(), kHeaderBytes + data.size());
}

void ProxyConnection::Loop() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    while (!m_stop) {
        if (ConnectAndLogin()) {
            m_ready = true;
            SetStatus(L"connected to the proxy");
            Logger::Instance().Info(L"EchoLink: connected to the proxy " + Wide(m_host) + L":" + std::to_wstring(m_port));
            ReadLoop();
            m_ready = false;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_tcpClosed = true;
            }
            m_cv.notify_all();
            if (!m_stop) {
                SetStatus(L"proxy connection lost");
                Logger::Instance().Warning(L"EchoLink: lost the connection to the proxy - reconnecting");
            }
        }
        CloseSocket();
        for (int i = 0; i < 100 && !m_stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100)); // 10 s
    }
    WSACleanup();
}

bool ProxyConnection::ConnectAndLogin() {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(m_host.c_str(), std::to_string(m_port).c_str(), &hints, &list) != 0 || !list) {
        SetStatus(L"cannot resolve the proxy name " + Wide(m_host));
        return false;
    }
    SOCKET sock = INVALID_SOCKET;
    for (addrinfo* ai = list; ai && sock == INVALID_SOCKET; ai = ai->ai_next) {
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        fd_set w, e;
        FD_ZERO(&w);
        FD_ZERO(&e);
        FD_SET(s, &w);
        FD_SET(s, &e);
        timeval tv{8, 0};
        if (select(0, nullptr, &w, &e, &tv) > 0 && FD_ISSET(s, &w)) {
            sock = s;
        } else {
            closesocket(s);
        }
    }
    freeaddrinfo(list);
    if (sock == INVALID_SOCKET) {
        SetStatus(L"cannot reach the proxy " + Wide(m_host) + L":" + std::to_wstring(m_port));
        return false;
    }
    u_long nb = 0;
    ioctlsocket(sock, FIONBIO, &nb);
    BOOL noDelay = TRUE;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

    // The server opens with an 8 byte nonce.
    uint8_t nonce[kNonceBytes];
    size_t got = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (got < kNonceBytes && std::chrono::steady_clock::now() < deadline && !m_stop) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(sock, &r);
        timeval tv{0, 300000};
        if (select(0, &r, nullptr, nullptr, &tv) > 0) {
            int n = recv(sock, reinterpret_cast<char*>(nonce) + got, static_cast<int>(kNonceBytes - got), 0);
            if (n <= 0) break;
            got += static_cast<size_t>(n);
        }
    }
    if (got < kNonceBytes) {
        closesocket(sock);
        SetStatus(L"the proxy did not answer");
        return false;
    }
    std::vector<uint8_t> auth = BuildAuth(m_callsign, m_password, nonce);
    if (send(sock, reinterpret_cast<const char*>(auth.data()), static_cast<int>(auth.size()), 0) <= 0) {
        closesocket(sock);
        SetStatus(L"the proxy login could not be sent");
        return false;
    }
    m_socket = static_cast<uintptr_t>(sock);
    return true;
}

void ProxyConnection::ReadLoop() {
    std::vector<uint8_t> buffer;
    while (!m_stop) {
        uintptr_t s = m_socket.load();
        if (s == ~static_cast<uintptr_t>(0)) return;
        fd_set r;
        FD_ZERO(&r);
        FD_SET(static_cast<SOCKET>(s), &r);
        timeval tv{0, 200000};
        int ready = select(0, &r, nullptr, nullptr, &tv);
        if (ready < 0) return;
        if (ready == 0) continue;
        uint8_t chunk[8192];
        int n = recv(static_cast<SOCKET>(s), reinterpret_cast<char*>(chunk), sizeof(chunk), 0);
        if (n <= 0) return;
        buffer.insert(buffer.end(), chunk, chunk + n);

        size_t pos = 0;
        while (buffer.size() - pos >= kHeaderBytes) {
            const uint8_t* h = &buffer[pos];
            uint32_t len = h[5] | (h[6] << 8) | (h[7] << 16) | (static_cast<uint32_t>(h[8]) << 24);
            if (len > 1u << 20) return; // garbage: drop the connection and start over
            if (buffer.size() - pos < kHeaderBytes + len) break;
            HandleBlock(h[0], FormatIpv4(h + 1), h + kHeaderBytes, len);
            pos += kHeaderBytes + len;
        }
        buffer.erase(buffer.begin(), buffer.begin() + pos);
    }
}

void ProxyConnection::HandleBlock(uint8_t type, const std::string& ip, const uint8_t* data, size_t len) {
    switch (type) {
        case kUdpData:
        case kUdpControl: {
            if (len == 0) return;
            std::lock_guard<std::mutex> lock(m_mutex);
            auto& queue = type == kUdpData ? m_audioIn : m_ctrlIn;
            if (queue.size() >= kMaxQueue) queue.pop_front();
            queue.push_back(UdpPacket{ip, std::vector<uint8_t>(data, data + len)});
            return;
        }
        case kTcpStatus: {
            uint32_t status = len >= 4 ? (data[0] | (data[1] << 8) | (data[2] << 16) | (static_cast<uint32_t>(data[3]) << 24)) : 1;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_tcpStatus = static_cast<int>(status);
            }
            m_cv.notify_all();
            return;
        }
        case kTcpData: {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_tcpData.append(reinterpret_cast<const char*>(data), len);
            }
            m_cv.notify_all();
            return;
        }
        case kTcpClose: {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_tcpClosed = true;
            }
            m_cv.notify_all();
            return;
        }
        case kSystem: {
            if (len >= 1 && data[0] == 1) {
                SetStatus(L"the proxy rejected the password");
                Logger::Instance().Error(L"EchoLink proxy: wrong proxy password");
            } else if (len >= 1 && data[0] == 2) {
                SetStatus(L"the proxy denied access to this callsign");
                Logger::Instance().Error(L"EchoLink proxy: access denied for this callsign");
            }
            return;
        }
        default:
            return;
    }
}

TcpExchangeFn ProxyConnection::Exchange() {
    return [this](const std::string& host, uint16_t /*port: the proxy always opens the directory port*/,
                  const std::string& request, const std::function<bool(const std::string&)>& complete, int timeoutMs,
                  std::string& reply, std::string& error) -> bool {
        std::lock_guard<std::mutex> one(m_exchangeMutex);
        reply.clear();
        if (!m_ready) {
            error = "the proxy is not connected";
            return false;
        }
        std::string ip;
        if (!Resolve(host, ip)) {
            error = "cannot resolve " + host;
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_tcpStatus = -1;
            m_tcpData.clear();
            m_tcpClosed = false;
        }
        if (!SendBlock(kTcpOpen, ip, {})) {
            error = "could not send to the proxy";
            return false;
        }

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_cv.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() + std::chrono::seconds(10)),
                             [this] { return m_tcpStatus >= 0 || !m_ready; }) ||
            m_tcpStatus != 0) {
            error = "the proxy could not open the directory connection";
            lock.unlock();
            SendBlock(kTcpClose, "", {});
            return false;
        }
        lock.unlock();

        std::vector<uint8_t> payload(request.begin(), request.end());
        if (!SendBlock(kTcpData, "", payload)) {
            error = "could not send to the proxy";
            return false;
        }

        bool ok = false;
        lock.lock();
        for (;;) {
            if (complete && complete(m_tcpData)) { ok = true; break; }
            if (m_tcpClosed) { ok = !m_tcpData.empty(); break; }
            if (!m_ready) break;
            if (m_cv.wait_until(lock, deadline) == std::cv_status::timeout) break;
        }
        reply = m_tcpData;
        lock.unlock();
        SendBlock(kTcpClose, "", {});
        if (!ok && error.empty()) error = reply.empty() ? "the directory did not answer (via the proxy)" : "incomplete reply (via the proxy)";
        return ok;
    };
}

} // namespace Bridge::EchoLink
