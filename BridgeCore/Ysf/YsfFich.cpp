#include "YsfFich.h"

#include "Golay24128.h"
#include "YsfBits.h"
#include "YsfConvolution.h"
#include "YsfCrc.h"

namespace Bridge {
namespace Ysf {

namespace {

// Source: g4klx/YSFClients YSFGateway/YSFFICH.cpp INTERLEAVE_TABLE (GPLv2).
constexpr unsigned int kInterleaveTable[100] = {
    0,  40,  80, 120, 160,
    2,  42,  82, 122, 162,
    4,  44,  84, 124, 164,
    6,  46,  86, 126, 166,
    8,  48,  88, 128, 168,
    10, 50,  90, 130, 170,
    12, 52,  92, 132, 172,
    14, 54,  94, 134, 174,
    16, 56,  96, 136, 176,
    18, 58,  98, 138, 178,
    20, 60, 100, 140, 180,
    22, 62, 102, 142, 182,
    24, 64, 104, 144, 184,
    26, 66, 106, 146, 186,
    28, 68, 108, 148, 188,
    30, 70, 110, 150, 190,
    32, 72, 112, 152, 192,
    34, 74, 114, 154, 194,
    36, 76, 116, 156, 196,
    38, 78, 118, 158, 198,
};

uint32_t Pack3Bytes(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
}

} // namespace

bool YsfFich::Decode(const uint8_t* frame) {
    const uint8_t* bytes = frame + 5; // skip the 5-byte sync

    YsfConvolution viterbi;
    viterbi.Start();
    for (unsigned int i = 0; i < 100; ++i) {
        unsigned int n = kInterleaveTable[i];
        uint8_t s0 = ReadBit(bytes, n) ? 1 : 0;
        uint8_t s1 = ReadBit(bytes, n + 1) ? 1 : 0;
        viterbi.Decode(s0, s1);
    }

    uint8_t output[13] = {};
    viterbi.Chainback(output, 96);

    bool ok0, ok1, ok2, ok3;
    uint32_t g0 = Golay24128::Decode(Pack3Bytes(output + 0), ok0);
    uint32_t g1 = Golay24128::Decode(Pack3Bytes(output + 3), ok1);
    uint32_t g2 = Golay24128::Decode(Pack3Bytes(output + 6), ok2);
    uint32_t g3 = Golay24128::Decode(Pack3Bytes(output + 9), ok3);
    (void)ok0; (void)ok1; (void)ok2; (void)ok3; // final CRC check is the authoritative gate, matching upstream behavior

    uint32_t b0 = (g0 >> 12) & 0xFFF;
    uint32_t b1 = (g1 >> 12) & 0xFFF;
    uint32_t b2 = (g2 >> 12) & 0xFFF;
    uint32_t b3 = (g3 >> 12) & 0xFFF;

    m_fich[0] = static_cast<uint8_t>((b0 >> 4) & 0xFF);
    m_fich[1] = static_cast<uint8_t>(((b0 << 4) & 0xF0) | ((b1 >> 8) & 0x0F));
    m_fich[2] = static_cast<uint8_t>(b1 & 0xFF);
    m_fich[3] = static_cast<uint8_t>((b2 >> 4) & 0xFF);
    m_fich[4] = static_cast<uint8_t>(((b2 << 4) & 0xF0) | ((b3 >> 8) & 0x0F));
    m_fich[5] = static_cast<uint8_t>(b3 & 0xFF);

    uint16_t expected = static_cast<uint16_t>((m_fich[4] << 8) | m_fich[5]);
    return Ccitt16(m_fich, 4) == expected;
}

void YsfFich::Encode(uint8_t* frame) const {
    uint8_t fich[6];
    fich[0] = m_fich[0];
    fich[1] = m_fich[1];
    fich[2] = m_fich[2];
    fich[3] = m_fich[3];
    uint16_t crc = Ccitt16(fich, 4);
    fich[4] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    fich[5] = static_cast<uint8_t>(crc & 0xFF);

    uint32_t b0 = ((static_cast<uint32_t>(fich[0]) << 4) & 0xFF0) | ((fich[1] >> 4) & 0x00F);
    uint32_t b1 = ((static_cast<uint32_t>(fich[1]) << 8) & 0xF00) | (fich[2] & 0x0FF);
    uint32_t b2 = ((static_cast<uint32_t>(fich[3]) << 4) & 0xFF0) | ((fich[4] >> 4) & 0x00F);
    uint32_t b3 = ((static_cast<uint32_t>(fich[4]) << 8) & 0xF00) | (fich[5] & 0x0FF);

    uint32_t c0 = Golay24128::Encode(b0);
    uint32_t c1 = Golay24128::Encode(b1);
    uint32_t c2 = Golay24128::Encode(b2);
    uint32_t c3 = Golay24128::Encode(b3);

    uint8_t conv[13];
    conv[0] = static_cast<uint8_t>((c0 >> 16) & 0xFF);
    conv[1] = static_cast<uint8_t>((c0 >> 8) & 0xFF);
    conv[2] = static_cast<uint8_t>(c0 & 0xFF);
    conv[3] = static_cast<uint8_t>((c1 >> 16) & 0xFF);
    conv[4] = static_cast<uint8_t>((c1 >> 8) & 0xFF);
    conv[5] = static_cast<uint8_t>(c1 & 0xFF);
    conv[6] = static_cast<uint8_t>((c2 >> 16) & 0xFF);
    conv[7] = static_cast<uint8_t>((c2 >> 8) & 0xFF);
    conv[8] = static_cast<uint8_t>(c2 & 0xFF);
    conv[9] = static_cast<uint8_t>((c3 >> 16) & 0xFF);
    conv[10] = static_cast<uint8_t>((c3 >> 8) & 0xFF);
    conv[11] = static_cast<uint8_t>(c3 & 0xFF);
    conv[12] = 0x00;

    YsfConvolution convolution;
    uint8_t convolved[25] = {};
    convolution.Encode(conv, convolved, 100);

    uint8_t* bytes = frame + 5;
    uint32_t j = 0;
    for (unsigned int i = 0; i < 100; ++i) {
        unsigned int n = kInterleaveTable[i];
        bool s0 = ReadBit(convolved, j);
        ++j;
        bool s1 = ReadBit(convolved, j);
        ++j;
        WriteBit(bytes, n, s0);
        WriteBit(bytes, n + 1, s1);
    }
}

} // namespace Ysf
} // namespace Bridge
