#pragma once

#include <chrono>

#include "../Common/Sockets.h"
#include "IDStarReflectorClient.h"

namespace Bridge {
namespace DStar {

// DExtra (XRF) reflector client protocol. Port 30001, "DSVT"-magic frames for
// header/voice, plus small fixed-format connect/poll/unlink packets.
//
// Wire format verified against ircDDBGateway (github.com/F4FXL/ircDDBGateway,
// GPLv2): Common/HeaderData.cpp, AMBEData.cpp, ConnectData.cpp, PollData.cpp,
// DStarDefines.h. See comments on each Build*/Parse* method for the specific
// byte layout each implements.
class DExtraClient : public IDStarReflectorClient {
public:
    DExtraClient();

    bool Connect(const std::wstring& host, const std::string& ourCallsign, char module) override;
    void Disconnect() override;
    bool IsLinked() const override { return m_linked; }
    void Tick() override;

    void SetHeaderCallback(HeaderCallback callback) override { m_headerCallback = std::move(callback); }
    void SetVoiceFrameCallback(VoiceFrameCallback callback) override { m_voiceCallback = std::move(callback); }

    void SendHeader(const Header& header) override;
    void SendVoiceFrame(const VoiceFrame& frame) override;

private:
    enum class ConnectType { Link, Unlink };

    ByteBuffer BuildConnectPacket(ConnectType type) const;
    ByteBuffer BuildPollPacket() const;
    ByteBuffer BuildHeaderPacket(const Header& header) const;
    ByteBuffer BuildVoicePacket(const VoiceFrame& frame) const;

    void HandleIncomingPacket(const ByteBuffer& data);
    void HandleDsvtPacket(const ByteBuffer& data);
    void HandleConnectReply(const ByteBuffer& data);

    UdpSocket m_socket;
    UdpEndpoint m_reflector;
    std::string m_ourCallsign;
    char m_module = ' ';
    bool m_linked = false;

    // Randomized per-instance in the constructor - a fixed value risked the
    // reflector conflating distinct connections that share it if it tracks
    // streams by session ID rather than network address (observed as
    // intermittently-missed synthetic test transmissions in live testing).
    uint16_t m_sessionId = 0x0001;
    Byte m_band1 = 0x00, m_band2 = 0x00, m_band3 = 0x00;
    int m_txSeqCounter = 0;

    std::chrono::steady_clock::time_point m_lastPollSent;
    std::chrono::steady_clock::time_point m_lastRecvTime;
    std::chrono::steady_clock::time_point m_connectRequestedAt;

    HeaderCallback m_headerCallback;
    VoiceFrameCallback m_voiceCallback;
};

} // namespace DStar
} // namespace Bridge
