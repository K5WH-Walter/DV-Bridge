#pragma once

#include <cstdint>

namespace Bridge {
namespace Ysf {

// Shared MSB-first bit addressing convention (bit 0 = MSB of byte 0) used
// consistently across the FICH interleave, convolutional coding, and
// payload interleave - all of which index bits by a flat 0-based number
// into a byte buffer.
inline bool ReadBit(const uint8_t* p, unsigned int i) {
    static constexpr uint8_t kMask[8] = {0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01};
    return (p[i >> 3] & kMask[i & 7]) != 0;
}

inline void WriteBit(uint8_t* p, unsigned int i, bool b) {
    static constexpr uint8_t kMask[8] = {0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01};
    if (b) {
        p[i >> 3] |= kMask[i & 7];
    } else {
        p[i >> 3] &= static_cast<uint8_t>(~kMask[i & 7]);
    }
}

} // namespace Ysf
} // namespace Bridge
