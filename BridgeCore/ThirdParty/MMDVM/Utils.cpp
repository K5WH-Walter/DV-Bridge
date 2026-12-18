// DV-Bridge's own small replacement for MMDVMHost's Utils bit helpers (see Utils.h).
#include "Utils.h"

void CUtils::byteToBitsBE(unsigned char byte, bool* bits) {
    for (int i = 0; i < 8; ++i) bits[i] = (byte & (0x80U >> i)) != 0U;
}

void CUtils::byteToBitsLE(unsigned char byte, bool* bits) {
    for (int i = 0; i < 8; ++i) bits[i] = (byte & (0x01U << i)) != 0U;
}

void CUtils::bitsToByteBE(const bool* bits, unsigned char& byte) {
    byte = 0U;
    for (int i = 0; i < 8; ++i) {
        if (bits[i]) byte |= static_cast<unsigned char>(0x80U >> i);
    }
}

void CUtils::bitsToByteLE(const bool* bits, unsigned char& byte) {
    byte = 0U;
    for (int i = 0; i < 8; ++i) {
        if (bits[i]) byte |= static_cast<unsigned char>(0x01U << i);
    }
}

unsigned int CUtils::countBits(unsigned int v) {
    unsigned int n = 0U;
    while (v) {
        n += v & 1U;
        v >>= 1;
    }
    return n;
}
