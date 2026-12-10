#pragma once

#include "YsfFrame.h"

namespace Bridge {
namespace Ysf {

// VD Mode 2's voice content is NOT raw AMBE+2 channel bits like Mode 1 -
// each 13-byte (104-bit) VCH slot (same [5-byte DCH][13-byte VCH] x5
// structure as Mode 1, confirmed identical stride/offset) holds a bit-
// interleaved, whitened, and *externally* repetition-FEC-protected 49-bit
// payload: 27 bits each repeated 3x (bits 0-80) + 22 unprotected bits
// (81-102) + 1 padding bit (103). Decoded, this 49-bit payload is exactly
// DVSI's "2450 bps, no vocoder-internal FEC" rate profile (confirmed via
// serialDV's getNbMbeBits(DVRate2450)==49 / getNbMbeBytes==7) - i.e. YSF's
// network layer adds this repetition coding on top of a vocoder profile
// that has none of its own, unlike D-Star/Mode 1's AMBE+2 profiles which
// bundle their FEC into the vocoder bitstream itself.
//
// Verified against current g4klx/MMDVMHost YSFPayload.cpp
// (processVDMode2Audio) and AMBEFEC.cpp, GPLv2 - fetched as complete
// verbatim source, not summarized.
namespace VdMode2Payload {

// The 49 voice bits go over the air in natural AMBE+2 order (12+12+11+14), but
// the DVSI 2450 profile packs/expects them as a 3-way round-robin interleave of
// that order. These convert one 7-byte (49-bit, MSB-first) value to the other.
void NaturalToChipOrder(const Byte* natural, Byte* chip);
void ChipToNaturalOrder(const Byte* chip, Byte* natural);

// outVoice[i]'s first 7 bytes (49 bits, MSB-first) hold the decoded payload in
// CHIP order, ready for DVSI's YsfVdMode2 rate profile; the rest of each 9-byte
// slot is unused.
void ReadVoiceSegments(const Byte* frame, std::array<VoiceSegment, kVoiceSegmentsPerFrame>& outVoice);
void WriteVoiceSegments(const std::array<VoiceSegment, kVoiceSegmentsPerFrame>& voice, Byte* frame);

// Diagnostic: how well real traffic matches our deinterleave (+ optionally
// de-whitening). In a clean VD Mode 2 block the first 81 bits are 27 groups of
// the same bit repeated 3 times, so after a CORRECT deinterleave/de-whiten
// almost every group is unanimous (000 or 111); with a wrong table or whitening
// only ~25% of groups would be. Adds to `agreeing`/`total` over the frame's 5
// sections x 27 groups.
void MeasureRepetitionAgreement(const Byte* frame, bool useWhitening, int& agreeing, int& total);

} // namespace VdMode2Payload

} // namespace Ysf
} // namespace Bridge
