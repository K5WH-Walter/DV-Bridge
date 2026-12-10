#include "YsfVdMode2Payload.h"

#include <cstring>

#include "YsfBits.h"

namespace Bridge {
namespace Ysf {
namespace VdMode2Payload {

namespace {
constexpr int kPayloadOffset = kSyncLengthBytes + kFichLengthBytes; // 30
constexpr int kChunkStride = 18;         // same [DCH][VCH] x5 stride as VD Mode 1
constexpr int kDchBytes = 5;             // data-channel chunk this bridge doesn't populate
constexpr int kVchOffsetWithinPair = kDchBytes;
constexpr int kVchBytes = 13;            // 104 bits
constexpr unsigned int kVchBits = 104;
constexpr unsigned int kProtectedBits = 81;       // bits 0-80: repetition-FEC, 27 groups of 3
constexpr unsigned int kProtectedBitGroups = 27;
constexpr unsigned int kUnprotectedBits = 22;     // bits 81-102, passed through as-is
// bit 103 is a fixed padding bit, carries no payload.
constexpr int kCompactBytes = 7; // 49 meaningful bits (DVSI "2450bps"/DVRate2450), MSB-first

// Bit-level interleave applied to each 104-bit VCH block. Verified verbatim
// against g4klx/MMDVMHost YSFPayload.cpp's INTERLEAVE_TABLE_26_4.
constexpr unsigned int kInterleaveTable[kVchBits] = {
    0U,  4U,  8U,  12U, 16U, 20U, 24U, 28U, 32U, 36U, 40U, 44U, 48U, 52U, 56U, 60U, 64U, 68U, 72U, 76U, 80U, 84U, 88U, 92U, 96U, 100U,
    1U,  5U,  9U,  13U, 17U, 21U, 25U, 29U, 33U, 37U, 41U, 45U, 49U, 53U, 57U, 61U, 65U, 69U, 73U, 77U, 81U, 85U, 89U, 93U, 97U, 101U,
    2U,  6U,  10U, 14U, 18U, 22U, 26U, 30U, 34U, 38U, 42U, 46U, 50U, 54U, 58U, 62U, 66U, 70U, 74U, 78U, 82U, 86U, 90U, 94U, 98U, 102U,
    3U,  7U,  11U, 15U, 19U, 23U, 27U, 31U, 35U, 39U, 43U, 47U, 51U, 55U, 59U, 63U, 67U, 71U, 75U, 79U, 83U, 87U, 91U, 95U, 99U, 103U};

// First 13 bytes of MMDVMHost's WHITENING_DATA table - the only bytes a
// single 104-bit VCH block ever needs.
constexpr Byte kWhitening[kVchBytes] = {
    0x93, 0xD7, 0x51, 0x21, 0x9C, 0x2F, 0x6C, 0xD0, 0xEF, 0x0F, 0xF8, 0x3D, 0xF1,
};

// chip bit p (as the DVSI 2450 profile packs/expects it) = natural bit kChipToNatural[p].
// Derived empirically, not from documentation: the SAME audio was encoded on two
// chips - one in the 72-bit 3600x2450 profile (whose on-air layout is known) and
// one in the 49-bit 2450 profile - and each of the chip's 49 bits was matched to
// the data bit of the 72-bit frame it equals across ~390 frames (80-100% per bit,
// runner-up ~60%). The result is a 3-way round-robin interleave of the natural
// order's three segments [0..17], [18..35], [36..48]: 0,18,36,1,19,37,... until
// the third segment runs out (after 38), then alternating the first two.
constexpr uint8_t kChipToNatural[49] = {
    0, 18, 36, 1, 19, 37, 2, 20, 38, 3, 21, 39, 4, 22, 40, 5, 23, 41, 6, 24, 42, 7, 25, 43, 8,
    26, 44, 9, 27, 45, 10, 28, 46, 11, 29, 47, 12, 30, 48, 13, 31, 14, 32, 15, 33, 16, 34, 17, 35,
};
} // namespace

void NaturalToChipOrder(const Byte* natural, Byte* chip) {
    std::memset(chip, 0, kCompactBytes);
    for (unsigned int p = 0; p < 49; ++p) {
        WriteBit(chip, p, ReadBit(natural, kChipToNatural[p]));
    }
}

void ChipToNaturalOrder(const Byte* chip, Byte* natural) {
    std::memset(natural, 0, kCompactBytes);
    for (unsigned int p = 0; p < 49; ++p) {
        WriteBit(natural, kChipToNatural[p], ReadBit(chip, p));
    }
}

void ReadVoiceSegments(const Byte* frame, std::array<VoiceSegment, kVoiceSegmentsPerFrame>& outVoice) {
    const Byte* payload = frame + kPayloadOffset;
    for (int i = 0; i < kVoiceSegmentsPerFrame; ++i) {
        const Byte* vchRaw = payload + i * kChunkStride + kVchOffsetWithinPair;

        Byte deinterleaved[kVchBytes] = {};
        for (unsigned int bit = 0; bit < kVchBits; ++bit) {
            WriteBit(deinterleaved, bit, ReadBit(vchRaw, kInterleaveTable[bit]));
        }

        Byte clean[kVchBytes];
        for (int b = 0; b < kVchBytes; ++b) {
            clean[b] = static_cast<Byte>(deinterleaved[b] ^ kWhitening[b]);
        }

        Byte compact[kCompactBytes] = {};
        for (unsigned int k = 0; k < kProtectedBitGroups; ++k) {
            unsigned int base = k * 3;
            int votes = (ReadBit(clean, base) ? 1 : 0) + (ReadBit(clean, base + 1) ? 1 : 0) +
                        (ReadBit(clean, base + 2) ? 1 : 0);
            WriteBit(compact, k, votes >= 2);
        }
        for (unsigned int k = 0; k < kUnprotectedBits; ++k) {
            WriteBit(compact, kProtectedBitGroups + k, ReadBit(clean, kProtectedBits + k));
        }
        // bit 103 (padding) carries no payload - not copied into compact.

        // On air the 49 bits are in natural AMBE+2 order; the chip's 2450 profile
        // wants them interleaved (see kChipToNatural), so hand over chip order.
        NaturalToChipOrder(compact, outVoice[i].data());
        std::memset(outVoice[i].data() + kCompactBytes, 0x00, outVoice[i].size() - kCompactBytes);
    }
}

void MeasureRepetitionAgreement(const Byte* frame, bool useWhitening, int& agreeing, int& total) {
    const Byte* payload = frame + kPayloadOffset;
    for (int i = 0; i < kVoiceSegmentsPerFrame; ++i) {
        const Byte* vchRaw = payload + i * kChunkStride + kVchOffsetWithinPair;

        Byte deinterleaved[kVchBytes] = {};
        for (unsigned int bit = 0; bit < kVchBits; ++bit) {
            WriteBit(deinterleaved, bit, ReadBit(vchRaw, kInterleaveTable[bit]));
        }
        Byte clean[kVchBytes];
        for (int b = 0; b < kVchBytes; ++b) {
            clean[b] = static_cast<Byte>(deinterleaved[b] ^ (useWhitening ? kWhitening[b] : 0));
        }
        for (unsigned int k = 0; k < kProtectedBitGroups; ++k) {
            unsigned int base = k * 3;
            int ones = (ReadBit(clean, base) ? 1 : 0) + (ReadBit(clean, base + 1) ? 1 : 0) +
                       (ReadBit(clean, base + 2) ? 1 : 0);
            if (ones == 0 || ones == 3) ++agreeing;
            ++total;
        }
    }
}

void WriteVoiceSegments(const std::array<VoiceSegment, kVoiceSegmentsPerFrame>& voice, Byte* frame) {
    Byte* payload = frame + kPayloadOffset;
    for (int i = 0; i < kVoiceSegmentsPerFrame; ++i) {
        Byte* dataChunk = payload + i * kChunkStride;
        std::memset(dataChunk, 0x00, kDchBytes);

        // voice[i] holds chip order; the air format wants natural order.
        Byte natural[kCompactBytes];
        ChipToNaturalOrder(voice[i].data(), natural);
        const Byte* compact = natural;

        Byte clean[kVchBytes] = {};
        for (unsigned int k = 0; k < kProtectedBitGroups; ++k) {
            bool b = ReadBit(compact, k);
            unsigned int base = k * 3;
            WriteBit(clean, base, b);
            WriteBit(clean, base + 1, b);
            WriteBit(clean, base + 2, b);
        }
        for (unsigned int k = 0; k < kUnprotectedBits; ++k) {
            WriteBit(clean, kProtectedBits + k, ReadBit(compact, kProtectedBitGroups + k));
        }
        WriteBit(clean, kVchBits - 1, false); // padding bit

        Byte whitened[kVchBytes];
        for (int b = 0; b < kVchBytes; ++b) {
            whitened[b] = static_cast<Byte>(clean[b] ^ kWhitening[b]);
        }

        Byte* vchRaw = dataChunk + kVchOffsetWithinPair;
        std::memset(vchRaw, 0x00, kVchBytes);
        for (unsigned int bit = 0; bit < kVchBits; ++bit) {
            WriteBit(vchRaw, kInterleaveTable[bit], ReadBit(whitened, bit));
        }
    }
}

} // namespace VdMode2Payload
} // namespace Ysf
} // namespace Bridge
