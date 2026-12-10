#pragma once

#include <array>
#include <string>

#include "../Common/Types.h"

namespace Bridge {
namespace DStar {

constexpr int kLongCallsignLength = 8;
constexpr int kShortCallsignLength = 4;
constexpr int kVoiceFrameLengthBytes = 9; // 72-bit AMBE+2 channel data
constexpr int kSlowDataLengthBytes = 3;
constexpr int kDvFrameLengthBytes = kVoiceFrameLengthBytes + kSlowDataLengthBytes; // 12
constexpr int kRadioHeaderLengthBytes = 41;
constexpr int kFramesPerHeaderCycle = 21; // header retransmitted / sequence wraps every 21 frames

// Filler slow-data pattern used when this app isn't carrying any real
// text/GPS slow data (source: ircDDBGateway DStarDefines.h NULL_SLOW_DATA_BYTES).
constexpr Byte kNullSlowData[kSlowDataLengthBytes] = {0x16, 0x29, 0xF5};

// Slow-data bytes carried by frame 0 of every 21-frame cycle instead of the
// null filler: the receiver (a hotspot's RF modem, ultimately a radio) uses
// this pattern to find its frame-sync position within the cycle. Frames from
// real radios/gateways always have it at sequence 0 (ircDDBGateway
// DStarDefines.h DATA_SYNC_BYTES); a stream that lacks it can't be locked
// onto for RF transmission even though the header and AMBE bits are fine.
constexpr Byte kSyncSlowData[kSlowDataLengthBytes] = {0x55, 0x2D, 0x16};

using Callsign8 = std::array<char, kLongCallsignLength>;  // space-padded, not NUL-terminated
using Callsign4 = std::array<char, kShortCallsignLength>; // space-padded, not NUL-terminated

Callsign8 PadCallsign8(const std::string& callsign);
Callsign4 PadCallsign4(const std::string& callsign);
std::string TrimCallsign(const char* field, size_t length);

struct Header {
    Byte flag1 = 0x00;
    Byte flag2 = 0x00;
    Byte flag3 = 0x00;
    Callsign8 rpt2{};   // repeater 2 (the reflector's own repeater callsign + module)
    Callsign8 rpt1{};   // repeater 1 (the originating repeater callsign + module)
    Callsign8 urCall{}; // target, usually "CQCQCQ  "
    Callsign8 myCall1{};
    Callsign4 myCall2{};
    uint16_t crc = 0xFFFF;
};

// D-Star radio-header checksum: CRC-CCITT (X.25 variant: reflected poly 0x8408,
// init 0xFFFF, final complement) over the 39 header bytes preceding the CRC
// (flag1-3, rpt2, rpt1, ur, my1, my2), transmitted low byte first. Gateways and
// hotspots verify it; a header with a bad/placeholder CRC is dropped even
// though reflectors forward and display it.
uint16_t ComputeHeaderCrc(const Header& header);

struct VoiceFrame {
    std::array<Byte, kVoiceFrameLengthBytes> ambe{};
    std::array<Byte, kSlowDataLengthBytes> slowData{};
    int sequence = 0; // 0-20, wraps every kFramesPerHeaderCycle frames
    bool endOfTransmission = false;
};

} // namespace DStar
} // namespace Bridge
