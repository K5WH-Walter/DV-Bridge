#include "DmrFrames.h"

#include <cstring>

#include "../ThirdParty/MMDVM/DMRDefines.h"
#include "../ThirdParty/MMDVM/DMREMB.h"
#include "../ThirdParty/MMDVM/DMREmbeddedData.h"
#include "../ThirdParty/MMDVM/DMRFullLC.h"
#include "../ThirdParty/MMDVM/DMRLC.h"
#include "../ThirdParty/MMDVM/DMRSlotType.h"

namespace Bridge {
namespace Dmr {

namespace {

bool GetBit(const uint8_t* p, unsigned bit) { return (p[bit >> 3] & (0x80U >> (bit & 7U))) != 0; }

void SetBit(uint8_t* p, unsigned bit, bool v) {
    const uint8_t mask = static_cast<uint8_t>(0x80U >> (bit & 7U));
    if (v) p[bit >> 3] |= mask; else p[bit >> 3] &= static_cast<uint8_t>(~mask);
}

// Position in the burst of bit `k` (0..71) of voice frame `frame` (0..2).
unsigned BurstBit(int frame, unsigned k) {
    if (frame == 0) return k;
    if (frame == 1) return k < 36 ? 72 + k : 156 + (k - 36);
    return 192 + k;
}

// Puts a 7-byte sync pattern (BS sourced) over the 48-bit centre field of the burst.
void AddSync(uint8_t* data, const unsigned char* pattern) {
    for (unsigned i = 0; i < 7; ++i) data[i + 13] = static_cast<uint8_t>((data[i + 13] & ~SYNC_MASK[i]) | pattern[i]);
}

} // namespace

void ExtractAmbe(const Payload& burst, AmbeFrame out[3]) {
    for (int f = 0; f < 3; ++f) {
        out[f].fill(0);
        for (unsigned k = 0; k < 72; ++k) SetBit(out[f].data(), k, GetBit(burst.data(), BurstBit(f, k)));
    }
}

void InsertAmbe(Payload& burst, const AmbeFrame in[3]) {
    for (int f = 0; f < 3; ++f) {
        for (unsigned k = 0; k < 72; ++k) SetBit(burst.data(), BurstBit(f, k), GetBit(in[f].data(), k));
    }
}

AmbeFrame SilenceAmbe() {
    // a = 0xF00292 (24 bits), b = 0x0E0B20 (23 bits), c = 0 (25 bits): MMDVMHost's "invalid frame" replacement
    // pattern, which decodes as silence. Packed MSB first into 72 bits.
    AmbeFrame f{};
    unsigned pos = 0;
    auto put = [&](uint32_t value, unsigned bits) {
        for (unsigned i = 0; i < bits; ++i, ++pos) SetBit(f.data(), pos, (value >> (bits - 1 - i)) & 1U);
    };
    put(0xF00292U, 24);
    put(0x0E0B20U, 23);
    put(0x000000U, 25);
    return f;
}

CallBuilder::CallBuilder(uint32_t srcId, uint32_t dstId, int colorCode)
    : m_src(srcId), m_dst(dstId), m_colorCode(colorCode & 0x0F) {}

Payload CallBuilder::VoiceHeader() const {
    Payload burst{};
    CDMRLC lc(FLCO::GROUP, m_src, m_dst);
    CDMRFullLC fullLc;
    fullLc.encode(lc, burst.data(), DT_VOICE_LC_HEADER);
    CDMRSlotType slotType;
    slotType.setColorCode(static_cast<unsigned char>(m_colorCode));
    slotType.setDataType(DT_VOICE_LC_HEADER);
    slotType.getData(burst.data());
    AddSync(burst.data(), BS_SOURCED_DATA_SYNC);
    return burst;
}

Payload CallBuilder::Terminator() const {
    Payload burst{};
    CDMRLC lc(FLCO::GROUP, m_src, m_dst);
    CDMRFullLC fullLc;
    fullLc.encode(lc, burst.data(), DT_TERMINATOR_WITH_LC);
    CDMRSlotType slotType;
    slotType.setColorCode(static_cast<unsigned char>(m_colorCode));
    slotType.setDataType(DT_TERMINATOR_WITH_LC);
    slotType.getData(burst.data());
    AddSync(burst.data(), BS_SOURCED_DATA_SYNC);
    return burst;
}

Payload CallBuilder::VoiceBurst(int n, const AmbeFrame ambe[3]) const {
    Payload burst{};
    InsertAmbe(burst, ambe);
    if (n == 0) {
        AddSync(burst.data(), BS_SOURCED_AUDIO_SYNC);
        return burst;
    }
    CDMRLC lc(FLCO::GROUP, m_src, m_dst);
    CDMREmbeddedData embedded;
    embedded.setLC(lc);
    const unsigned char lcss = embedded.getData(burst.data(), static_cast<unsigned char>(n));
    CDMREMB emb;
    emb.setColorCode(static_cast<unsigned char>(m_colorCode));
    emb.setLCSS(lcss);
    emb.getData(burst.data());
    return burst;
}

} // namespace Dmr
} // namespace Bridge
