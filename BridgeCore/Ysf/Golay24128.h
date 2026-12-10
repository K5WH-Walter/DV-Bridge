#pragma once

#include <cstdint>

namespace Bridge {
namespace Ysf {

// Extended binary Golay (24,12,8) encoder/decoder used to protect the YSF
// FICH's 4 sub-blocks. Implemented algorithmically (systematic generator/
// parity-check matrix + syndrome decoding) rather than via a giant lookup
// table, following the classic Wicker/Morelos-Zaragoza formulation - the
// same academic source G4KLX's own Golay24128.cpp (used across the YSF/
// D-Star/DMR/NXDN GPL tooling ecosystem) credits as its basis. This
// produces the same (24,12,8) code; encode()/decode() are exercised by
// GolayRoundTripTest at startup in YSFClientTestTool to self-check before
// trusting it against live traffic.
class Golay24128 {
public:
    // data: 12-bit message. Returns a 24-bit codeword: bits[23:12] = data
    // unchanged (systematic), bits[11:0] = parity.
    static uint32_t Encode(uint32_t data);

    // code: 24-bit received word (possibly with up to 3 bit errors).
    // Returns the corrected 24-bit codeword, or code unchanged with
    // ok=false if the error pattern is uncorrectable (>3 bit errors).
    static uint32_t Decode(uint32_t code, bool& ok);

private:
    static int Weight12(uint32_t v);
};

} // namespace Ysf
} // namespace Bridge
