#pragma once

#include <functional>
#include <string>

#include "DStarFrame.h"

namespace Bridge {
namespace DStar {

// Common interface implemented by each D-Star reflector protocol variant
// (DExtra/XRF, DCS, REF/DPlus, XLX). BridgeEngine talks to whichever one the
// user configured through this interface only.
class IDStarReflectorClient {
public:
    virtual ~IDStarReflectorClient() = default;

    // ourCallsign is this bridge's own station callsign (used in login/poll
    // packets); module is the single reflector module letter (A-Z) to link to.
    virtual bool Connect(const std::wstring& host, const std::string& ourCallsign, char module) = 0;
    virtual void Disconnect() = 0;
    virtual bool IsLinked() const = 0;

    // Drives keepalive/poll timers and drains pending received packets.
    // Call frequently (e.g. every 20-50ms) from the client's worker thread.
    virtual void Tick() = 0;

    using HeaderCallback = std::function<void(const Header&)>;
    using VoiceFrameCallback = std::function<void(const VoiceFrame&)>;

    virtual void SetHeaderCallback(HeaderCallback callback) = 0;
    virtual void SetVoiceFrameCallback(VoiceFrameCallback callback) = 0;

    // For relaying traffic that arrived from the other side of the bridge.
    virtual void SendHeader(const Header& header) = 0;
    virtual void SendVoiceFrame(const VoiceFrame& frame) = 0;
};

} // namespace DStar
} // namespace Bridge
