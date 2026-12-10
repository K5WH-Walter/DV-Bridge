#include "YsfClient.h"

#include <algorithm>
#include <cstring>

#include "../Common/Logger.h"
#include "YsfPayload.h"
#include "YsfVdMode2Payload.h"

namespace Bridge {
namespace Ysf {

namespace {
constexpr uint16_t kYsfPort = 42000;
constexpr int kPollIntervalSeconds = 5;
constexpr int kInactivityTimeoutSeconds = 30; // default; not explicitly confirmed against a spec, revisit if Phase 3 testing shows the reflector expects otherwise
} // namespace

using namespace std::chrono;

YsfClient::YsfClient() = default;

std::array<char, kCallsignLength> YsfClient::PadCallsign(const std::string& callsign) {
    std::array<char, kCallsignLength> result;
    result.fill(' ');
    size_t n = std::min(callsign.size(), result.size());
    std::copy(callsign.begin(), callsign.begin() + n, result.begin());
    return result;
}

bool YsfClient::Connect(const std::wstring& host, const std::string& ourCallsign) {
    m_ourCallsign = ourCallsign;
    m_reflector = UdpEndpoint{host, kYsfPort};
    m_linked = false;

    if (!m_socket.Open(0)) {
        Logger::Instance().Error(L"YsfClient: failed to open UDP socket: " + m_socket.LastError());
        return false;
    }

    ByteBuffer poll = BuildPollOrUnlinkPacket("YSFP");
    if (!m_socket.SendTo(m_reflector, poll)) {
        Logger::Instance().Error(L"YsfClient: failed to send initial poll: " + m_socket.LastError());
        return false;
    }

    auto now = steady_clock::now();
    m_lastPollSent = now;
    m_lastRecvTime = now;

    Logger::Instance().Info(L"YsfClient: poll sent to " + host);
    return true;
}

void YsfClient::Disconnect() {
    if (m_socket.IsOpen()) {
        m_socket.SendTo(m_reflector, BuildPollOrUnlinkPacket("YSFU"));
        m_socket.Close();
    }
    m_linked = false;
}

void YsfClient::Tick() {
    if (!m_socket.IsOpen()) {
        return;
    }

    for (int i = 0; i < 32; ++i) {
        ByteBuffer data;
        UdpEndpoint from;
        if (!m_socket.RecvFrom(data, from, 0)) {
            Logger::Instance().Error(L"YsfClient: socket error on recv: " + m_socket.LastError());
            break;
        }
        if (data.empty()) {
            break;
        }
        HandleIncomingPacket(data);
    }

    auto now = steady_clock::now();

    if (duration_cast<seconds>(now - m_lastPollSent).count() >= kPollIntervalSeconds) {
        m_socket.SendTo(m_reflector, BuildPollOrUnlinkPacket("YSFP"));
        m_lastPollSent = now;
    }

    if (m_linked && duration_cast<seconds>(now - m_lastRecvTime).count() >= kInactivityTimeoutSeconds) {
        Logger::Instance().Warning(L"YsfClient: inactivity timeout, link considered dead");
        m_linked = false;
    }
}

ByteBuffer YsfClient::BuildPollOrUnlinkPacket(const char* tag) const {
    ByteBuffer packet(4 + kCallsignLength, ' ');
    std::memcpy(packet.data(), tag, 4);
    auto cs = PadCallsign(m_ourCallsign);
    std::memcpy(packet.data() + 4, cs.data(), kCallsignLength);
    return packet; // 14 bytes
}

ByteBuffer YsfClient::BuildDataPacket(const Frame& frame, const std::string& sourceCallsign,
                                      const std::string& destCallsign, bool endOfTransmission) {
    ByteBuffer packet(4 + kCallsignLength * 3 + 1 + kFrameLengthBytes, 0x00);
    std::memcpy(packet.data(), "YSFD", 4);

    auto gw = PadCallsign(m_ourCallsign);
    std::memcpy(packet.data() + 4, gw.data(), kCallsignLength);

    auto src = PadCallsign(sourceCallsign.empty() ? m_ourCallsign : sourceCallsign);
    std::memcpy(packet.data() + 14, src.data(), kCallsignLength);

    auto dst = PadCallsign(destCallsign.empty() ? "ALL" : destCallsign);
    std::memcpy(packet.data() + 24, dst.data(), kCallsignLength);

    Byte control = endOfTransmission ? 0x01 : 0x00;
    control = static_cast<Byte>(control | ((m_txFrameCounter & 0x7F) << 1));
    packet[34] = control;

    Byte onAirFrame[kFrameLengthBytes] = {};
    std::memcpy(onAirFrame, kSyncPattern, kSyncLengthBytes);
    frame.fich.Encode(onAirFrame);
    if (frame.fich.GetDT() == DataType::VdMode2) {
        VdMode2Payload::WriteVoiceSegments(frame.voice, onAirFrame);
    } else {
        VdMode1Payload::WriteVoiceSegments(frame.voice, onAirFrame);
    }

    std::memcpy(packet.data() + 35, onAirFrame, kFrameLengthBytes);
    return packet; // 155 bytes
}

void YsfClient::SendFrame(const Frame& frame, const std::string& sourceCallsign,
                          const std::string& destCallsign, bool endOfTransmission) {
    if (!m_socket.IsOpen()) {
        return;
    }
    ByteBuffer packet = BuildDataPacket(frame, sourceCallsign, destCallsign, endOfTransmission);
    m_socket.SendTo(m_reflector, packet);
    if (endOfTransmission) {
        m_txFrameCounter = 0;
    } else {
        ++m_txFrameCounter;
    }
}

void YsfClient::HandleIncomingPacket(const ByteBuffer& data) {
    m_linked = true;
    m_lastRecvTime = steady_clock::now();

    if (data.size() == 4 + kCallsignLength) {
        // YSFP/YSFU echo - liveness confirmation only.
        return;
    }

    if (data.size() < 35 + kFrameLengthBytes || std::memcmp(data.data(), "YSFD", 4) != 0) {
        Logger::Instance().Info(L"YsfClient: recv " + std::to_wstring(data.size()) +
                                 L"-byte non-YSFD packet (poll/unlink echo or unexpected size)");
        return;
    }

    Byte control = data[34];
    bool endOfTransmission = (control & 0x01) != 0;

    const Byte* onAirFrame = data.data() + 35;

    Frame frame;
    if (!frame.fich.Decode(onAirFrame)) {
        Logger::Instance().Warning(L"YsfClient: FICH decode/CRC failed on received frame");
        return;
    }

    std::memcpy(frame.raw.data(), onAirFrame, kFrameLengthBytes);

    Logger::Instance().Info(L"YsfClient: recv YSFD frame DT=" + std::to_wstring(frame.fich.GetDT()) + L" FI=" +
                             std::to_wstring(frame.fich.GetFI()));

    if (frame.fich.GetDT() != DataType::VdMode1 && frame.fich.GetDT() != DataType::VdMode2) {
        return; // data-only frames etc. - nothing to relay
    }

    std::string sourceCallsign(reinterpret_cast<const char*>(data.data() + 14), kCallsignLength);
    // Some clients (e.g. QSOone) pad the 10-byte name with NUL bytes instead of
    // spaces: cut at the first NUL, then trim trailing spaces, so the rest of
    // the bridge sees a clean callsign (and logs aren't truncated mid-line).
    size_t nul = sourceCallsign.find('\0');
    if (nul != std::string::npos) sourceCallsign.resize(nul);
    while (!sourceCallsign.empty() && sourceCallsign.back() == ' ') sourceCallsign.pop_back();

    if (frame.fich.GetDT() == DataType::VdMode2) {
        VdMode2Payload::ReadVoiceSegments(onAirFrame, frame.voice);
    } else {
        VdMode1Payload::ReadVoiceSegments(onAirFrame, frame.voice);
    }

    if (m_frameCallback) {
        m_frameCallback(frame, sourceCallsign, endOfTransmission);
    }
}

} // namespace Ysf
} // namespace Bridge
