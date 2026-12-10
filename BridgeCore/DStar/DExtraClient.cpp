#include "DExtraClient.h"

#include <algorithm>
#include <random>

#include "../Common/Logger.h"

namespace Bridge {
namespace DStar {

namespace {
constexpr uint16_t kDExtraPort = 30001;
constexpr int kPollIntervalSeconds = 10;
constexpr int kInactivityTimeoutSeconds = 60;
constexpr int kConnectRetrySeconds = 5;
} // namespace

using namespace std::chrono;

DExtraClient::DExtraClient() {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<uint16_t> dist(1, 0xFFFE);
    m_sessionId = dist(gen);
}

bool DExtraClient::Connect(const std::wstring& host, const std::string& ourCallsign, char module) {
    m_ourCallsign = ourCallsign;
    m_module = module;
    m_reflector = UdpEndpoint{host, kDExtraPort};
    m_linked = false;

    if (!m_socket.Open(0)) {
        Logger::Instance().Error(L"DExtraClient: failed to open UDP socket: " + m_socket.LastError());
        return false;
    }

    ByteBuffer connectPacket = BuildConnectPacket(ConnectType::Link);
    if (!m_socket.SendTo(m_reflector, connectPacket)) {
        Logger::Instance().Error(L"DExtraClient: failed to send connect packet: " + m_socket.LastError());
        return false;
    }

    auto now = steady_clock::now();
    m_connectRequestedAt = now;
    m_lastPollSent = now;
    m_lastRecvTime = now;

    Logger::Instance().Info(L"DExtraClient: connect request sent to " + host + L", module " +
                             std::wstring(1, module));
    return true;
}

void DExtraClient::Disconnect() {
    if (m_socket.IsOpen()) {
        ByteBuffer unlinkPacket = BuildConnectPacket(ConnectType::Unlink);
        m_socket.SendTo(m_reflector, unlinkPacket);
        m_socket.Close();
    }
    m_linked = false;
}

void DExtraClient::Tick() {
    if (!m_socket.IsOpen()) {
        return;
    }

    for (int i = 0; i < 32; ++i) {
        ByteBuffer data;
        UdpEndpoint from;
        if (!m_socket.RecvFrom(data, from, 0)) {
            Logger::Instance().Error(L"DExtraClient: socket error on recv: " + m_socket.LastError());
            break;
        }
        if (data.empty()) {
            break; // nothing more pending
        }
        HandleIncomingPacket(data);
    }

    auto now = steady_clock::now();

    if (!m_linked) {
        if (duration_cast<seconds>(now - m_connectRequestedAt).count() >= kConnectRetrySeconds) {
            Logger::Instance().Info(L"DExtraClient: no ACK yet, resending connect request");
            ByteBuffer connectPacket = BuildConnectPacket(ConnectType::Link);
            m_socket.SendTo(m_reflector, connectPacket);
            m_connectRequestedAt = now;
        }
        return;
    }

    if (duration_cast<seconds>(now - m_lastPollSent).count() >= kPollIntervalSeconds) {
        ByteBuffer pollPacket = BuildPollPacket();
        m_socket.SendTo(m_reflector, pollPacket);
        m_lastPollSent = now;
    }

    if (duration_cast<seconds>(now - m_lastRecvTime).count() >= kInactivityTimeoutSeconds) {
        Logger::Instance().Warning(L"DExtraClient: inactivity timeout, link considered dead");
        m_linked = false;
    }
}

// --- Connect/Unlink packet: 11 bytes.
// bytes[0-6]  = our callsign, first 7 chars (space padded)
// byte[7]     = space (unused; artifact of the reference implementation only
//               filling 7 of the 8 callsign-field bytes here)
// byte[8]     = our own module char, if our callsign string carries one as
//               its 8th character; space otherwise
// byte[9]     = target reflector module letter (Link) or space (Unlink)
// byte[10]    = 0x00
ByteBuffer DExtraClient::BuildConnectPacket(ConnectType type) const {
    ByteBuffer packet(kLongCallsignLength + 3, ' ');

    for (size_t i = 0; i < 7 && i < m_ourCallsign.size(); ++i) {
        packet[i] = static_cast<Byte>(m_ourCallsign[i]);
    }
    packet[kLongCallsignLength] = (m_ourCallsign.size() >= 8)
                                       ? static_cast<Byte>(m_ourCallsign[7])
                                       : static_cast<Byte>(' ');

    if (type == ConnectType::Link) {
        packet[kLongCallsignLength + 1] = static_cast<Byte>(m_module);
    } else {
        packet[kLongCallsignLength + 1] = static_cast<Byte>(' ');
    }
    packet[kLongCallsignLength + 2] = 0x00;

    return packet; // 11 bytes
}

// --- Poll packet: 9 bytes. bytes[0-7] = our callsign (all 8 chars, space
// padded), byte[8] = 0x00.
ByteBuffer DExtraClient::BuildPollPacket() const {
    ByteBuffer packet(kLongCallsignLength + 1, ' ');
    for (size_t i = 0; i < kLongCallsignLength && i < m_ourCallsign.size(); ++i) {
        packet[i] = static_cast<Byte>(m_ourCallsign[i]);
    }
    packet[kLongCallsignLength] = 0x00;
    return packet; // 9 bytes
}

// --- DSVT header packet: 56 bytes.
ByteBuffer DExtraClient::BuildHeaderPacket(const Header& header) const {
    ByteBuffer data(56, 0x00);
    data[0] = 'D';
    data[1] = 'S';
    data[2] = 'V';
    data[3] = 'T';
    data[4] = 0x10; // header marker
    data[5] = 0x00;
    data[6] = 0x00;
    data[7] = 0x00;
    data[8] = 0x20;
    data[9] = m_band1;
    data[10] = m_band2;
    data[11] = m_band3;
    data[12] = static_cast<Byte>(m_sessionId % 256);
    data[13] = static_cast<Byte>(m_sessionId / 256);
    data[14] = 0x80; // fixed marker for header packets
    data[15] = header.flag1;
    data[16] = header.flag2;
    data[17] = header.flag3;
    std::copy(header.rpt2.begin(), header.rpt2.end(), data.begin() + 18);
    std::copy(header.rpt1.begin(), header.rpt1.end(), data.begin() + 26);
    std::copy(header.urCall.begin(), header.urCall.end(), data.begin() + 34);
    std::copy(header.myCall1.begin(), header.myCall1.end(), data.begin() + 42);
    std::copy(header.myCall2.begin(), header.myCall2.end(), data.begin() + 50);
    // Real header CRC (low byte first). The reflector forwards a header with a
    // bad/placeholder CRC and even shows the call on its dashboard, but the
    // gateway/hotspot on the receiving end verifies it and discards the
    // header - and with it the whole stream - so nothing reaches the radio.
    uint16_t crc = ComputeHeaderCrc(header);
    data[54] = static_cast<Byte>(crc & 0xFF);
    data[55] = static_cast<Byte>((crc >> 8) & 0xFF);
    return data;
}

// --- DSVT voice packet: 15 + 12 = 27 bytes.
ByteBuffer DExtraClient::BuildVoicePacket(const VoiceFrame& frame) const {
    ByteBuffer data(27, 0x00);
    data[0] = 'D';
    data[1] = 'S';
    data[2] = 'V';
    data[3] = 'T';
    data[4] = 0x20; // voice marker
    data[5] = 0x00;
    data[6] = 0x00;
    data[7] = 0x00;
    data[8] = 0x20;
    data[9] = m_band1;
    data[10] = m_band2;
    data[11] = m_band3;
    data[12] = static_cast<Byte>(m_sessionId % 256);
    data[13] = static_cast<Byte>(m_sessionId / 256);

    Byte seqByte = static_cast<Byte>(frame.sequence & 0x1F);
    if (frame.endOfTransmission) {
        seqByte |= 0x40;
    }
    data[14] = seqByte;

    std::copy(frame.ambe.begin(), frame.ambe.end(), data.begin() + 15);
    std::copy(frame.slowData.begin(), frame.slowData.end(), data.begin() + 15 + kVoiceFrameLengthBytes);
    return data;
}

void DExtraClient::HandleIncomingPacket(const ByteBuffer& data) {
    m_lastRecvTime = steady_clock::now();

    if (data.size() >= 4 && data[0] == 'D' && data[1] == 'S' && data[2] == 'V' && data[3] == 'T') {
        HandleDsvtPacket(data);
        return;
    }

    if (data.size() == 11 || data.size() == 14) {
        HandleConnectReply(data);
        return;
    }

    // 9-byte poll echoes from the reflector are just liveness confirmations;
    // nothing else to do with them.
}

void DExtraClient::HandleDsvtPacket(const ByteBuffer& data) {
    if (data.size() < 15) {
        return;
    }

    if (data[4] == 0x10 && data.size() >= 56) {
        Header header;
        header.flag1 = data[15];
        header.flag2 = data[16];
        header.flag3 = data[17];
        std::copy(data.begin() + 18, data.begin() + 26, header.rpt2.begin());
        std::copy(data.begin() + 26, data.begin() + 34, header.rpt1.begin());
        std::copy(data.begin() + 34, data.begin() + 42, header.urCall.begin());
        std::copy(data.begin() + 42, data.begin() + 50, header.myCall1.begin());
        std::copy(data.begin() + 50, data.begin() + 54, header.myCall2.begin());
        header.crc = static_cast<uint16_t>(data[54] | (data[55] << 8));
        if (m_headerCallback) {
            m_headerCallback(header);
        }
    } else if (data.size() >= 15 + kVoiceFrameLengthBytes) {
        VoiceFrame frame;
        Byte seqByte = data[14];
        frame.sequence = seqByte & 0x1F;
        frame.endOfTransmission = (seqByte & 0x40) != 0;
        std::copy(data.begin() + 15, data.begin() + 15 + kVoiceFrameLengthBytes, frame.ambe.begin());
        if (data.size() >= 15 + kDvFrameLengthBytes) {
            std::copy(data.begin() + 15 + kVoiceFrameLengthBytes,
                      data.begin() + 15 + kDvFrameLengthBytes, frame.slowData.begin());
        }
        if (m_voiceCallback) {
            m_voiceCallback(frame);
        }
    }
}

void DExtraClient::HandleConnectReply(const ByteBuffer& data) {
    if (data.size() == 14) {
        bool ack = data[10] == 'A' && data[11] == 'C' && data[12] == 'K';
        bool nak = data[10] == 'N' && data[11] == 'A' && data[12] == 'K';
        if (ack) {
            m_linked = true;
            Logger::Instance().Info(L"DExtraClient: reflector ACKed link request");
        } else if (nak) {
            m_linked = false;
            Logger::Instance().Warning(L"DExtraClient: reflector NAKed link request");
        }
    }
    // 11-byte replies mirror our own connect/unlink packets on some
    // reflectors (loopback/echo) and carry no additional information.
}

void DExtraClient::SendHeader(const Header& header) {
    if (!m_linked || !m_socket.IsOpen()) {
        Logger::Instance().Warning(L"DExtraClient: SendHeader dropped - not linked (linked=" +
                                    std::wstring(m_linked ? L"true" : L"false") + L", socketOpen=" +
                                    std::wstring(m_socket.IsOpen() ? L"true" : L"false") + L")");
        return;
    }
    m_socket.SendTo(m_reflector, BuildHeaderPacket(header));
    m_txSeqCounter = 0;
}

void DExtraClient::SendVoiceFrame(const VoiceFrame& frame) {
    if (!m_linked || !m_socket.IsOpen()) {
        if (frame.sequence == 0 || frame.endOfTransmission) {
            Logger::Instance().Warning(L"DExtraClient: SendVoiceFrame dropped - not linked (linked=" +
                                        std::wstring(m_linked ? L"true" : L"false") + L")");
        }
        return;
    }
    VoiceFrame outgoing = frame;
    outgoing.sequence = m_txSeqCounter % kFramesPerHeaderCycle;
    if (outgoing.sequence == 0) {
        // Frame 0 of each 21-frame cycle carries the slow-data sync pattern
        // rather than filler - it's what a hotspot/radio locks frame timing
        // to. Applied here because this is where the sequence number is
        // actually assigned (callers' own sequence values are overwritten).
        std::copy(std::begin(kSyncSlowData), std::end(kSyncSlowData), outgoing.slowData.begin());
    }
    m_socket.SendTo(m_reflector, BuildVoicePacket(outgoing));
    if (frame.endOfTransmission) {
        m_txSeqCounter = 0;
    } else {
        ++m_txSeqCounter;
    }
}

} // namespace DStar
} // namespace Bridge
