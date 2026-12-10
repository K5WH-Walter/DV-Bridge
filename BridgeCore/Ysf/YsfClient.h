#pragma once

#include <chrono>
#include <functional>
#include <string>

#include "../Common/Sockets.h"
#include "YsfFrame.h"

namespace Bridge {
namespace Ysf {

// YSF reflector client protocol. Port 42000, simple tagged UDP packets
// (YSFP poll, YSFU unlink, YSFD data). Verified against g4klx/YSFClients
// and g4klx/MMDVMHost (GPLv2): YSFDefines.h, YSFNetwork.cpp (MMDVMHost
// variant, which shows the full YSFD envelope construction).
//
// Unlike DExtra, there's no explicit connect ACK/NAK in this protocol -
// liveness is inferred from receiving anything back from the reflector
// (typically an echoed poll) within the inactivity window.
class YsfClient {
public:
    YsfClient();

    bool Connect(const std::wstring& host, const std::string& ourCallsign);
    void Disconnect();
    bool IsLinked() const { return m_linked; }
    void Tick();

    // sourceCallsign is extracted from the YSFD envelope (bytes 14-23), not
    // the FICH - it identifies the actual originating operator/radio.
    using FrameCallback = std::function<void(const Frame&, const std::string& sourceCallsign, bool endOfTransmission)>;
    void SetFrameCallback(FrameCallback callback) { m_frameCallback = std::move(callback); }

    // sourceCallsign identifies the originating operator for this
    // transmission (e.g. relayed from the D-Star side's MY callsign);
    // destCallsign defaults to "ALL" (general call) if left empty.
    void SendFrame(const Frame& frame, const std::string& sourceCallsign,
                   const std::string& destCallsign, bool endOfTransmission);

private:
    ByteBuffer BuildPollOrUnlinkPacket(const char* tag) const;
    ByteBuffer BuildDataPacket(const Frame& frame, const std::string& sourceCallsign,
                               const std::string& destCallsign, bool endOfTransmission);

    void HandleIncomingPacket(const ByteBuffer& data);

    static std::array<char, kCallsignLength> PadCallsign(const std::string& callsign);

    UdpSocket m_socket;
    UdpEndpoint m_reflector;
    std::string m_ourCallsign;
    bool m_linked = false;

    int m_txFrameCounter = 0;

    std::chrono::steady_clock::time_point m_lastPollSent;
    std::chrono::steady_clock::time_point m_lastRecvTime;

    FrameCallback m_frameCallback;
};

} // namespace Ysf
} // namespace Bridge
