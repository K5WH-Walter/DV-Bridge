#pragma once

#include "YsfFrame.h"

namespace Bridge {
namespace Ysf {

// VD Mode 1's 90-byte payload area (frame offset 30-119, after sync+FICH)
// alternates 9-byte chunks: [data][voice][data][voice]...[data][voice], 5
// pairs. Confirmed by cross-referencing g4klx/YSFClients YSFPayload.cpp's
// readVDMode1Data(), which extracts the 5 *data*-channel chunks (byte
// offsets 0,18,36,54,72 within the payload) via memcpy(dst,src,9) with a
// stride of 18 - the alternating structure this implies means the voice
// chunks sit at the other 5 offsets: 9,27,45,63,81.
//
// This bridge only carries voice, not the GPS/text data channel, so
// ReadVoiceSegments ignores the data chunks entirely and
// WriteVoiceSegments fills them with zero bytes rather than implementing
// the data channel's own whitening/Golay/interleave layer.
namespace VdMode1Payload {

void ReadVoiceSegments(const Byte* frame, std::array<VoiceSegment, kVoiceSegmentsPerFrame>& outVoice);
void WriteVoiceSegments(const std::array<VoiceSegment, kVoiceSegmentsPerFrame>& voice, Byte* frame);

} // namespace VdMode1Payload

} // namespace Ysf
} // namespace Bridge
