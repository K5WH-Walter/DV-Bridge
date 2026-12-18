#define NOMINMAX
#include "DmrClient.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>

#include "../Common/Logger.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")

namespace Bridge {
namespace Dmr {

using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;

namespace {

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

bool Sha256(const uint8_t* in, size_t len, uint8_t out[32]) {
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            DWORD outLen = 32;
            ok = CryptHashData(hash, in, static_cast<DWORD>(len), 0) &&
                 CryptGetHashParam(hash, HP_HASHVAL, out, &outLen, 0) && outLen == 32;
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    return ok;
}

// "K5WH-7", "k5wh/p", "K5WH B" -> "K5WH": the plain callsign.
std::string BaseCallsign(const std::string& s) {
    std::string out;
    for (char ch : s) {
        if ((ch >= 'a' && ch <= 'z')) ch = static_cast<char>(ch - 'a' + 'A');
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
        } else if (!out.empty()) {
            break;
        }
    }
    return out;
}

uint32_t RandomStreamId() {
    static std::mt19937 rng{std::random_device{}()};
    std::uniform_int_distribution<uint32_t> dist(1u, 0xFFFFFFFEu);
    return dist(rng);
}

void Put32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

void Put24(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 16);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v);
}

constexpr size_t kDmrdLength = 55;
constexpr size_t kMaxQueuedFrames = 3000;
constexpr size_t kPrimeFrames = 6; // frames (20 ms each) queued before the burst clock starts

} // namespace

DmrClient::DmrClient(const Settings& settings) : m_settings(settings) {

    if (!settings.defaultTalkgroup.empty()) SetTarget(settings.defaultTalkgroup);
}

DmrClient::~DmrClient() { Disconnect(); }

void DmrClient::SetTarget(const std::string& talkgroup) {
    unsigned long long v = 0;
    int digits = 0;
    for (char ch : talkgroup) {
        if (ch < '0' || ch > '9') { digits = 0; break; }
        v = v * 10 + static_cast<unsigned>(ch - '0');
        if (++digits > 8) { digits = 0; break; }
    }
    if (digits > 0 && v > 0 && v <= 16777215ull) m_talkgroup = static_cast<uint32_t>(v);
}

void DmrClient::SetStatus(const std::wstring& text) {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    m_status = text;
}

std::wstring DmrClient::StatusText() const {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    return m_status;
}

bool DmrClient::Connect() {
    if (m_settings.master.empty() || m_settings.repeaterId == 0 || m_settings.password.empty()) {
        Logger::Instance().Error(L"DMR: enter the master, your DMR ID and the password in DMR Settings first");
        SetStatus(L"not set up - open Settings");
        return false;
    }
    if (m_talkgroup == 0) {
        Logger::Instance().Error(L"DMR: enter the talkgroup number to link to");
        SetStatus(L"no talkgroup");
        return false;
    }
    if (!m_socket.IsOpen() && !m_socket.Open(m_settings.localPort)) {
        Logger::Instance().Error(L"DMR: cannot open a UDP socket");
        return false;
    }
    m_wanted = true;
    StartLogin();
    return true;
}

void DmrClient::Disconnect() {
    if (m_state == State::Running) {
        uint8_t bye[9] = {'R', 'P', 'T', 'C', 'L'};
        Put32(bye + 5, m_settings.repeaterId);
        SendRaw(bye, sizeof(bye));
    }
    if (m_rxActive) EndRxStream();
    m_wanted = false;
    m_state = State::Idle;
    m_tx.active = false;
    m_tx.frames.clear();
    m_socket.Close();
    SetStatus(L"");
}

void DmrClient::StartLogin() {
    // Find the master's address once; packets then go to the numeric address.
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(m_settings.master.c_str(), nullptr, &hints, &result) != 0 || !result) {
        Fail(L"cannot find " + Wide(m_settings.master), seconds(30));
        return;
    }
    char ip[64] = {};
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(result->ai_addr)->sin_addr, ip, sizeof(ip));
    freeaddrinfo(result);
    m_masterIp = ip;
    m_masterEndpoint.host = Wide(m_masterIp);
    m_masterEndpoint.port = m_settings.port;

    const auto now = steady_clock::now();
    m_state = State::Login;
    m_loginStarted = now;
    m_lastFromMaster = now;
    SendLogin();
    SetStatus(L"logging in to " + Wide(m_settings.master) + L" ...");
    Logger::Instance().Info(L"DMR: logging in to " + Wide(m_settings.master) + L" (" + Wide(m_masterIp) + L":" +
                            std::to_wstring(m_settings.port) + L") as ID " + std::to_wstring(m_settings.repeaterId));
}

void DmrClient::Fail(const std::wstring& why, std::chrono::seconds retryIn) {
    Logger::Instance().Warning(L"DMR: " + why + L" - will retry");
    SetStatus(L"offline: " + why);
    if (m_rxActive) EndRxStream();
    m_tx.active = false;
    m_tx.frames.clear();
    m_state = State::Waiting;
    m_nextAttempt = steady_clock::now() + retryIn;
}

void DmrClient::SendRaw(const uint8_t* data, size_t len) {
    if (!m_socket.IsOpen() || m_masterEndpoint.port == 0) return;
    m_socket.SendTo(m_masterEndpoint, ByteBuffer(data, data + len));
}

void DmrClient::SendLogin() {
    uint8_t p[8] = {'R', 'P', 'T', 'L'};
    Put32(p + 4, m_settings.repeaterId);
    SendRaw(p, sizeof(p));
    m_stepSent = steady_clock::now();
}

void DmrClient::SendAuth() {
    uint8_t in[4 + 256];
    const size_t pw = std::min<size_t>(m_settings.password.size(), 256);
    std::memcpy(in, m_salt, 4);
    std::memcpy(in + 4, m_settings.password.data(), pw);
    uint8_t out[40] = {'R', 'P', 'T', 'K'};
    Put32(out + 4, m_settings.repeaterId);
    if (!Sha256(in, 4 + pw, out + 8)) {
        Fail(L"cannot compute the login hash", seconds(60));
        return;
    }
    SendRaw(out, sizeof(out));
    m_stepSent = steady_clock::now();
}

void DmrClient::SendConfig() {
    // DV-Bridge has no radio, so it reports no frequency rather than pretending to be a hotspot.
    const unsigned freq = 0u;
    char buffer[400] = {};
    std::memcpy(buffer, "RPTC", 4);
    Put32(reinterpret_cast<uint8_t*>(buffer) + 4, m_settings.repeaterId);
    const char slots = m_settings.slot == 1 ? '1' : '4'; // 4 = simplex hotspot (time slot 2), as MMDVMHost sends
    const int n = std::snprintf(buffer + 8, sizeof(buffer) - 8,
                                "%-8.8s%09u%09u%02u%02u%8.8s%9.9s%03d%-20.20s%-19.19s%c%-124.124s%-40.40s%-40.40s",
                                m_settings.callsign.c_str(), freq, freq, 1u, static_cast<unsigned>(m_settings.colorCode),
                                "0.000000", "00.000000", 0, "DV-Bridge", "Multi-mode bridge", slots,
                                "https://github.com/K5WH-Walter/DV-Bridge", "DV-Bridge", "DV-Bridge");
    if (n > 0) SendRaw(reinterpret_cast<uint8_t*>(buffer), 8 + static_cast<size_t>(n));
    m_stepSent = steady_clock::now();
}

void DmrClient::SendOptions() {
    uint8_t buffer[320] = {'R', 'P', 'T', 'O'};
    Put32(buffer + 4, m_settings.repeaterId);
    const size_t n = std::min<size_t>(m_settings.options.size(), 300);
    std::memcpy(buffer + 8, m_settings.options.data(), n);
    SendRaw(buffer, 8 + n);
    m_stepSent = steady_clock::now();
}

void DmrClient::SendPing() {
    uint8_t p[11] = {'R', 'P', 'T', 'P', 'I', 'N', 'G'};
    Put32(p + 7, m_settings.repeaterId);
    SendRaw(p, sizeof(p));
    m_lastPing = steady_clock::now();
}

void DmrClient::SendBurst(uint8_t flags, const Payload& payload) {
    uint8_t p[kDmrdLength] = {'D', 'M', 'R', 'D'};
    p[4] = m_tx.seq++;
    Put24(p + 5, m_tx.src);
    Put24(p + 8, m_talkgroup);
    Put32(p + 11, m_settings.repeaterId);
    p[15] = static_cast<uint8_t>(flags | (m_settings.slot == 2 ? 0x80 : 0x00)); // group call: bit 6 clear
    Put32(p + 16, m_tx.stream);
    std::memcpy(p + 20, payload.data(), kPayloadBytes);
    SendRaw(p, sizeof(p));
}

// ---------------------------------------------------------------------------
// receive
// ---------------------------------------------------------------------------

void DmrClient::HandlePacket(const uint8_t* d, size_t len) {
    auto is = [&](const char* tag) { const size_t n = std::strlen(tag); return len >= n && std::memcmp(d, tag, n) == 0; };

    if (is("DMRD")) {
        if (m_state == State::Running) HandleVoicePacket(d, len);
        return;
    }
    if (is("RPTACK")) {
        switch (m_state) {
            case State::Login:
                if (len >= 10) {
                    std::memcpy(m_salt, d + 6, 4);
                    m_state = State::Auth;
                    SendAuth();
                }
                break;
            case State::Auth:
                m_state = State::Config;
                SendConfig();
                break;
            case State::Config:
                if (!m_settings.options.empty()) {
                    m_state = State::Options;
                    SendOptions();
                    break;
                }
                // fall through
            case State::Options: {
                m_state = State::Running;
                m_configTry = 0;
                const auto now = steady_clock::now();
                m_lastPing = now;
                m_lastFromMaster = now;
                SetStatus(L"linked to " + Wide(m_settings.master) + L", talkgroup " + std::to_wstring(m_talkgroup) +
                          L", slot " + std::to_wstring(m_settings.slot));
                Logger::Instance().Info(L"DMR: logged in to " + Wide(m_settings.master) + L"; talkgroup " +
                                        std::to_wstring(m_talkgroup) + L" on slot " + std::to_wstring(m_settings.slot));
                break;
            }
            default:
                break;
        }
        return;
    }
    if (is("MSTNAK")) {
        switch (m_state) {
            case State::Login: Fail(L"the master does not accept this ID", seconds(60)); break;
            case State::Auth: Fail(L"wrong password for this ID", seconds(60)); break;
            case State::Config:
                // Some networks (BrandMeister) only accept this protocol from stations with an RF module.
                Fail(L"the master refused this station (some networks only accept hotspots with a radio)", seconds(120));
                break;
            case State::Options: Fail(L"the master refused the connection options", seconds(60)); break;
            case State::Running: Fail(L"the master dropped the login", seconds(10)); break;
            default: break;
        }
        return;
    }
    if (is("MSTCL")) {
        Fail(L"the master closed the connection", seconds(10));
        return;
    }
    // MSTPONG and anything else: the arrival itself (m_lastFromMaster) is what matters.
}

void DmrClient::HandleVoicePacket(const uint8_t* d, size_t len) {
    if (len != kDmrdLength && len != kDmrdLength - 2) return;
    const uint8_t flags = d[15];
    const int slot = (flags & 0x80) ? 2 : 1;
    if (slot != m_settings.slot) return;
    if (flags & 0x40) return; // a private call: not what this link carries
    const uint32_t src = (static_cast<uint32_t>(d[5]) << 16) | (d[6] << 8) | d[7];
    const uint32_t dst = (static_cast<uint32_t>(d[8]) << 16) | (d[9] << 8) | d[10];
    if (dst != m_talkgroup) return;
    const uint32_t stream = (static_cast<uint32_t>(d[16]) << 24) | (d[17] << 16) | (d[18] << 8) | d[19];
    const auto now = steady_clock::now();

    auto begin = [&] {
        if (m_rxActive) EndRxStream();
        m_rxActive = true;
        m_rxStream = stream;
        m_rxCaller = std::to_string(src);
    };

    if (flags & 0x20) { // data sync: voice header (1) or terminator (2); other data is not carried
        const uint8_t dataType = flags & 0x0F;
        if (dataType == 1) {
            if (!(m_rxActive && stream == m_rxStream)) begin();
            m_rxLast = now;
        } else if (dataType == 2) {
            if (m_rxActive && stream == m_rxStream) EndRxStream();
        }
        return;
    }

    // voice sync (burst A) or voice (B..F)
    if (!m_rxActive || stream != m_rxStream) begin(); // late entry: no header was heard
    m_rxLast = now;
    Payload burst;
    std::memcpy(burst.data(), d + 20, kPayloadBytes);
    AmbeFrame frames[3];
    ExtractAmbe(burst, frames);
    if (!m_callback) return;
    for (const AmbeFrame& f : frames) m_callback(m_rxCaller, f.data(), false);
}

void DmrClient::EndRxStream() {
    if (!m_rxActive) return;
    m_rxActive = false;
    if (m_callback) {
        const AmbeFrame silence = SilenceAmbe();
        m_callback(m_rxCaller, silence.data(), true);
    }
}

// ---------------------------------------------------------------------------
// transmit
// ---------------------------------------------------------------------------

void DmrClient::BeginTransmit(const std::string& caller) {
    if (m_state != State::Running) return;
    if (m_tx.idPending) { // a lookup from a previous call is still running: let it finish
        m_tx.idFuture.wait();
        m_tx.idPending = false;
    }
    m_tx.active = true;
    m_tx.ending = false;
    m_tx.headerSent = false;
    m_tx.stream = RandomStreamId();
    m_tx.seq = 0;
    m_tx.burstN = 0;
    m_tx.primed = false;
    m_tx.bursts = 0;
    m_tx.underruns = 0;
    m_tx.worstLateMs = 0;
    m_tx.frames.clear();
    m_tx.caller = caller;
    m_tx.next = steady_clock::now();
    m_tx.lastFrame = m_tx.next;
    m_tx.src = 0;

    // Who to say is talking: their own DMR ID if we can find it, else the operator's.
    bool allDigits = !caller.empty();
    for (char ch : caller) allDigits = allDigits && ch >= '0' && ch <= '9';
    if (allDigits && caller.size() >= 4 && caller.size() <= 9) {
        m_tx.src = static_cast<uint32_t>(std::strtoul(caller.c_str(), nullptr, 10));
    } else {
        const std::string call = BaseCallsign(caller);
        uint32_t id = 0;
        if (call.empty()) {
            m_tx.src = m_settings.ownerId;
        } else if (m_ids.TryGetCachedId(call, id)) {
            m_tx.src = id ? id : m_settings.ownerId;
        } else {
            m_tx.idPending = true;
            m_tx.idFuture = std::async(std::launch::async, [this, call] { return m_ids.FetchId(call); });
        }
    }
    if (!m_tx.idPending && m_tx.src == 0) m_tx.src = m_settings.ownerId;
}

void DmrClient::SendFrame(const uint8_t* ambe9) {
    if (!m_tx.active || m_tx.ending) return;
    if (m_tx.frames.size() >= kMaxQueuedFrames) return;
    AmbeFrame f;
    std::memcpy(f.data(), ambe9, f.size());
    m_tx.frames.push_back(f);
    m_tx.lastFrame = steady_clock::now();
}

void DmrClient::EndTransmit() {
    if (m_tx.active) m_tx.ending = true;
}

void DmrClient::TickTransmit(steady_clock::time_point now) {
    if (!m_tx.active) return;
    if (m_state != State::Running) {
        m_tx.active = false;
        m_tx.frames.clear();
        return;
    }
    if (m_tx.idPending) {
        if (m_tx.idFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const uint32_t id = m_tx.idFuture.get();
        m_tx.idPending = false;
        m_tx.src = id ? id : m_settings.ownerId;
        m_tx.next = now;
    }
    if (!m_tx.ending && now - m_tx.lastFrame > seconds(3)) m_tx.ending = true; // the feed dried up

    if (!m_tx.headerSent) {
        if (m_tx.ending && m_tx.frames.empty()) { // nothing was ever sent: no call to open or close
            m_tx.active = false;
            return;
        }
        const CallBuilder builder(m_tx.src, m_talkgroup, m_settings.colorCode);
        for (int i = 0; i < 3; ++i) SendBurst(0x20 | 1, builder.VoiceHeader());
        m_tx.headerSent = true;
        m_tx.next = now;
        Logger::Instance().Info(L"DMR TX: " + Wide(m_tx.caller) + L" (ID " + std::to_wstring(m_tx.src) + L") to talkgroup " +
                                std::to_wstring(m_talkgroup));
    }

    const CallBuilder builder(m_tx.src, m_talkgroup, m_settings.colorCode);
    // Start the burst clock only once a small cushion (two bursts = 120 ms) of audio has built up, so a little
    // jitter in the arriving frames doesn't leave gaps in the stream the far end has to play out.
    if (!m_tx.primed) {
        if (m_tx.frames.size() < kPrimeFrames && !(m_tx.ending && !m_tx.frames.empty())) {
            if (m_tx.ending && m_tx.frames.empty()) {
                // fall through: nothing left, send the terminator
            } else {
                m_tx.next = now;
                return;
            }
        }
        m_tx.primed = true;
        m_tx.next = now;
    }

    for (int guard = 0; guard < 4 && now >= m_tx.next; ++guard) {
        if (m_tx.frames.size() >= 3 || (m_tx.ending && !m_tx.frames.empty())) {
            const long long lateMs = std::chrono::duration_cast<milliseconds>(now - m_tx.next).count();
            if (lateMs > m_tx.worstLateMs) m_tx.worstLateMs = lateMs;
            ++m_tx.bursts;
            AmbeFrame frames[3];
            for (int i = 0; i < 3; ++i) {
                if (!m_tx.frames.empty()) {
                    frames[i] = m_tx.frames.front();
                    m_tx.frames.pop_front();
                } else {
                    frames[i] = SilenceAmbe();
                }
            }
            const uint8_t type = m_tx.burstN == 0 ? 0x10 : static_cast<uint8_t>(m_tx.burstN);
            SendBurst(type, builder.VoiceBurst(m_tx.burstN, frames));
            m_tx.burstN = (m_tx.burstN + 1) % 6;
            m_tx.next = (now - m_tx.next > milliseconds(200)) ? now + milliseconds(60) : m_tx.next + milliseconds(60);
        } else if (m_tx.ending) {
            SendBurst(0x20 | 2, builder.Terminator());
            m_tx.active = false;
            Logger::Instance().Info(L"DMR TX end: " + std::to_wstring(m_tx.bursts) + L" bursts, " +
                                    std::to_wstring(m_tx.underruns) + L" underruns, worst lateness " +
                                    std::to_wstring(m_tx.worstLateMs) + L" ms");
            return;
        } else {
            ++m_tx.underruns; // the next burst is due but the audio hasn't arrived yet
            m_tx.primed = false; // build the cushion up again before carrying on
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// tick
// ---------------------------------------------------------------------------

void DmrClient::Tick() {
    if (!m_wanted) return;
    const auto now = steady_clock::now();

    if (m_state == State::Waiting) {
        if (now >= m_nextAttempt) StartLogin();
        return;
    }
    if (m_state == State::Idle) return;

    ByteBuffer buf;
    UdpEndpoint from;
    for (int i = 0; i < 64; ++i) {
        buf.clear();
        if (!m_socket.RecvFrom(buf, from, 0) || buf.empty()) break;
        if (from.host != m_masterEndpoint.host) continue; // not from the master
        m_lastFromMaster = now;
        HandlePacket(buf.data(), buf.size());
        if (m_state == State::Waiting) return;
    }

    switch (m_state) {
        case State::Login:
        case State::Auth:
        case State::Config:
        case State::Options:
            if (now - m_loginStarted > seconds(20)) {
                Fail(L"no answer from the master", seconds(30));
            } else if (now - m_stepSent > seconds(3)) { // the step's packet may have been lost: repeat it
                if (m_state == State::Login) SendLogin();
                else if (m_state == State::Auth) SendAuth();
                else if (m_state == State::Config) SendConfig();
                else SendOptions();
            }
            break;
        case State::Running:
            if (now - m_lastPing >= seconds(5)) SendPing();
            if (now - m_lastFromMaster > seconds(30)) Fail(L"the master stopped answering", seconds(10));
            break;
        default:
            break;
    }

    if (m_rxActive && now - m_rxLast > milliseconds(1500)) EndRxStream(); // the stream was cut off
    TickTransmit(now);
}

} // namespace Dmr
} // namespace Bridge
