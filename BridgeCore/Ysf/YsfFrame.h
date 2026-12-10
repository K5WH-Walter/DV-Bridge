#pragma once

#include <array>
#include <string>

#include "../Common/Types.h"
#include "YsfFich.h"

namespace Bridge {
namespace Ysf {

constexpr int kFrameLengthBytes = 120;
constexpr int kSyncLengthBytes = 5;
constexpr int kFichLengthBytes = 25;
constexpr int kPayloadLengthBytes = kFrameLengthBytes - kSyncLengthBytes - kFichLengthBytes; // 90
constexpr int kCallsignLength = 10;

constexpr Byte kSyncPattern[kSyncLengthBytes] = {0xD4, 0x71, 0xC9, 0x63, 0x4D};

// One 20ms AMBE+2 voice segment (72 bits, raw/unprotected - no additional
// network-layer FEC beyond what's internal to the vocoder bitstream, same
// as D-Star's voice payload). A VD Mode 1 on-air frame bundles 5 of these
// (100ms of audio) alongside an interleaved data channel this bridge does
// not populate/parse (see YsfPayload.h).
using VoiceSegment = std::array<Byte, 9>;
constexpr int kVoiceSegmentsPerFrame = 5;

// Logical content of one VD Mode 1 on-air frame, independent of its wire
// encoding (sync/FICH FEC/interleave).
struct Frame {
    YsfFich fich;
    std::array<VoiceSegment, kVoiceSegmentsPerFrame> voice{};
    // The complete 120-byte on-air frame exactly as received. Only populated
    // for received frames (diagnostics: lets tools inspect the payload layout
    // of real traffic); frames built for transmission don't use it.
    std::array<Byte, kFrameLengthBytes> raw{};
};

} // namespace Ysf
} // namespace Bridge
