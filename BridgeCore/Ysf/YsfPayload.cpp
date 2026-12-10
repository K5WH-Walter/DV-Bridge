#include "YsfPayload.h"

#include <cstring>

namespace Bridge {
namespace Ysf {
namespace VdMode1Payload {

namespace {
constexpr int kPayloadOffset = kSyncLengthBytes + kFichLengthBytes; // 30
constexpr int kChunkBytes = 9;
constexpr int kChunkStride = 18; // data chunk, voice chunk, repeat
constexpr int kVoiceChunkOffsetWithinPair = 9;
} // namespace

void ReadVoiceSegments(const Byte* frame, std::array<VoiceSegment, kVoiceSegmentsPerFrame>& outVoice) {
    const Byte* payload = frame + kPayloadOffset;
    for (int i = 0; i < kVoiceSegmentsPerFrame; ++i) {
        const Byte* src = payload + i * kChunkStride + kVoiceChunkOffsetWithinPair;
        std::memcpy(outVoice[i].data(), src, kChunkBytes);
    }
}

void WriteVoiceSegments(const std::array<VoiceSegment, kVoiceSegmentsPerFrame>& voice, Byte* frame) {
    Byte* payload = frame + kPayloadOffset;
    for (int i = 0; i < kVoiceSegmentsPerFrame; ++i) {
        Byte* dataChunk = payload + i * kChunkStride;
        std::memset(dataChunk, 0x00, kChunkBytes);
        Byte* voiceChunk = dataChunk + kVoiceChunkOffsetWithinPair;
        std::memcpy(voiceChunk, voice[i].data(), kChunkBytes);
    }
}

} // namespace VdMode1Payload
} // namespace Ysf
} // namespace Bridge
