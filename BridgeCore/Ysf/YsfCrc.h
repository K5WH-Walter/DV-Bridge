#pragma once

#include <cstddef>
#include <cstdint>

namespace Bridge {
namespace Ysf {

// Standard CRC-CCITT (polynomial 0x1021, non-reflected, init 0x0000, final
// XOR 0xFFFF), computed bit-by-bit rather than via a lookup table - this
// well-known standard is used by the YSF FICH's 2-byte checksum.
uint16_t Ccitt16(const uint8_t* data, size_t length);

} // namespace Ysf
} // namespace Bridge
