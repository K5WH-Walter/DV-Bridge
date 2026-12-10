#pragma once

#include <string>

#include "../Common/Types.h"
#include "DongleDevice.h"

namespace Bridge {

// The vocoder(s) the bridge transcodes through, organised so each rate profile
// has its own chip whenever the hardware allows it.
//
// Why it matters: an AMBE codec carries memory from one 20 ms frame to the
// next, and re-sending the rate profile (needed whenever ONE chip alternates
// between decoding D-Star and encoding YSF, every batch) resets that state.
// Over a slow serial link batches were ~25 frames so the reset only showed as
// a periodic click; over a fast network server batches shrink to a frame or
// two and nearly every frame was decoded "cold" - garbled audio. With a chip
// pinned to each profile, no profile is ever re-sent and the codec state runs
// continuously.
//
// Targets:
//   "host:port"  A network AMBE server exposing several independent virtual
//                chips on consecutive UDP ports (e.g. the PA7LIM BlueDV
//                AMBEServer 3003 on a DVstick-33: 2460/2461/2462). Three chips
//                are opened - port+0 = D-Star, port+1 = YSF V/D Mode 2,
//                port+2 = YSF V/D Mode 1 - and each is pinned to its profile.
//   "COMn"       A single serial dongle: one chip serves every profile and the
//                profile is switched as needed (the old behaviour).
class DongleSet {
public:
    // Whether to open the third virtual chip (YSF V/D Mode 1, the older "DN"
    // voice mode). Off by default: normal traffic is Mode 2, and leaving it off
    // frees that AMBE-server port for other uses. Only affects network targets;
    // call before Open().
    void SetMode1Enabled(bool enabled) { m_mode1Enabled = enabled; }

    // False when `profile` has no chip in this set (Mode 1 while disabled).
    bool SupportsProfile(VocoderProfile profile) const;

    bool Open(const std::wstring& target, uint32_t baudRate = 460800);
    void Close();
    bool IsOpen() const;

    // Product id of the first chip (all chips of a set should match).
    std::wstring QueryProductId();

    // The chip that serves `profile`.
    DongleDevice& For(VocoderProfile profile);

    // True when each profile has its own chip (never needs switching).
    bool IsPinned() const { return m_pinned; }

    std::wstring LastError() const { return m_lastError; }

private:
    static constexpr int kProfileCount = 3;
    static int IndexFor(VocoderProfile profile);
    // Offset from the base UDP port at which each profile's chip lives.
    static int PortOffsetFor(VocoderProfile profile);

    DongleDevice m_devices[kProfileCount];
    bool m_pinned = false;
    bool m_mode1Enabled = false;
    std::wstring m_lastError;
};

} // namespace Bridge
