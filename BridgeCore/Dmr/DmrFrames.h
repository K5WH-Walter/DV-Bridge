#pragma once

#include <array>
#include <cstdint>

namespace Bridge {
namespace Dmr {

constexpr int kPayloadBytes = 33; // one DMR burst: 264 bits
using Payload = std::array<uint8_t, kPayloadBytes>;
using AmbeFrame = std::array<uint8_t, 9>; // 72 bits, in on-air order (what the vocoder chip's 3600x2450 profile uses)

// The three AMBE+2 voice frames of a voice burst are carried at bit 0, bits 72..107 + 156..191
// (split around the 48 sync/embedded bits in the middle) and bit 192 of the 264-bit payload.
void ExtractAmbe(const Payload& burst, AmbeFrame out[3]);
void InsertAmbe(Payload& burst, const AmbeFrame in[3]);

// The standard "no speech" AMBE frame in the same on-air order.
AmbeFrame SilenceAmbe();

// Builds the bursts of one outgoing group call.
class CallBuilder {
public:
    CallBuilder(uint32_t srcId, uint32_t dstId, int colorCode);

    Payload VoiceHeader() const;
    Payload Terminator() const;
    // n = 0 .. 5: the burst's place in the six-burst voice superframe (0 carries the voice
    // sync pattern, 1..4 the embedded link control, 5 a null embedded field).
    Payload VoiceBurst(int n, const AmbeFrame ambe[3]) const;

private:
    uint32_t m_src;
    uint32_t m_dst;
    int m_colorCode;
};

} // namespace Dmr
} // namespace Bridge
