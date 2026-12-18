// DV-Bridge's own small replacement for the bit helpers of MMDVMHost's Utils class
// (same names, so the vendored DMR code compiles unchanged). Not derived from MMDVMHost's Utils.cpp.
#pragma once

class CUtils {
public:
    static void byteToBitsBE(unsigned char byte, bool* bits);
    static void byteToBitsLE(unsigned char byte, bool* bits);
    static void bitsToByteBE(const bool* bits, unsigned char& byte);
    static void bitsToByteLE(const bool* bits, unsigned char& byte);
    static unsigned int countBits(unsigned int v);
};
