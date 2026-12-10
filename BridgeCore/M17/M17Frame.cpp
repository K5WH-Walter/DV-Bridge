#include "M17Frame.h"

#include <cstdio>

namespace Bridge {
namespace M17 {

namespace {
constexpr char kAlphabet[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
constexpr uint64_t kMaxStandard = 0xEE6B27FFFFFFull;
constexpr uint64_t kBroadcast = 0xFFFFFFFFFFFFull;
} // namespace

Address BroadcastAddress() {
    Address a;
    a.fill(0xFF);
    return a;
}

Address EncodeAddress(const std::string& text) {
    uint64_t value = 0;
    // Encoded backwards: the first character ends up in the least significant digit.
    size_t n = text.size() > 9 ? 9 : text.size();
    for (size_t i = n; i-- > 0;) {
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        uint64_t digit = 0; // anything invalid becomes a space
        if (ch >= 'A' && ch <= 'Z') digit = static_cast<uint64_t>(ch - 'A' + 1);
        else if (ch >= '0' && ch <= '9') digit = static_cast<uint64_t>(ch - '0' + 27);
        else if (ch == '-') digit = 37;
        else if (ch == '/') digit = 38;
        else if (ch == '.') digit = 39;
        value = value * 40 + digit;
    }
    Address a;
    for (int i = 5; i >= 0; --i) {
        a[static_cast<size_t>(i)] = static_cast<uint8_t>(value & 0xFF);
        value >>= 8;
    }
    return a;
}

std::string DecodeAddress(const Address& address) {
    uint64_t value = 0;
    for (uint8_t b : address) value = (value << 8) | b;
    if (value == kBroadcast) return "@ALL";
    if (value == 0 || value > kMaxStandard) {
        // Extended / reserved address space: not a callsign. Show it in hex.
        char buf[16];
        snprintf(buf, sizeof(buf), "#%012llX", static_cast<unsigned long long>(value));
        return buf;
    }
    std::string out;
    while (value > 0) {
        out.push_back(kAlphabet[value % 40]);
        value /= 40;
    }
    return out;
}

uint16_t Crc16(const uint8_t* data, size_t length) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < length; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x5935) : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

bool ParseStreamPacket(const ByteBuffer& p, StreamFrame& out) {
    if (p.size() != kStreamPacketSize || p[0] != 'M' || p[1] != '1' || p[2] != '7' || p[3] != ' ') {
        return false;
    }
    uint16_t crc = static_cast<uint16_t>((p[52] << 8) | p[53]);
    if (crc != Crc16(p.data(), 52)) {
        return false;
    }
    out.streamId = static_cast<uint16_t>((p[4] << 8) | p[5]);
    for (size_t i = 0; i < 6; ++i) {
        out.dst[i] = p[6 + i];
        out.src[i] = p[12 + i];
    }
    out.type = static_cast<uint16_t>((p[18] << 8) | p[19]);
    for (size_t i = 0; i < kMetaBytes; ++i) out.meta[i] = p[20 + i];
    uint16_t fn = static_cast<uint16_t>((p[34] << 8) | p[35]);
    out.lastFrame = (fn & 0x8000) != 0;
    out.frameNumber = fn & 0x7FFF;
    for (size_t i = 0; i < kPayloadBytes; ++i) out.payload[i] = p[36 + i];
    return true;
}

ByteBuffer BuildStreamPacket(const StreamFrame& f) {
    ByteBuffer p(kStreamPacketSize, 0);
    p[0] = 'M'; p[1] = '1'; p[2] = '7'; p[3] = ' ';
    p[4] = static_cast<uint8_t>(f.streamId >> 8);
    p[5] = static_cast<uint8_t>(f.streamId & 0xFF);
    for (size_t i = 0; i < 6; ++i) {
        p[6 + i] = f.dst[i];
        p[12 + i] = f.src[i];
    }
    p[18] = static_cast<uint8_t>(f.type >> 8);
    p[19] = static_cast<uint8_t>(f.type & 0xFF);
    for (size_t i = 0; i < kMetaBytes; ++i) p[20 + i] = f.meta[i];
    uint16_t fn = static_cast<uint16_t>((f.frameNumber & 0x7FFF) | (f.lastFrame ? 0x8000 : 0));
    p[34] = static_cast<uint8_t>(fn >> 8);
    p[35] = static_cast<uint8_t>(fn & 0xFF);
    for (size_t i = 0; i < kPayloadBytes; ++i) p[36 + i] = f.payload[i];
    uint16_t crc = Crc16(p.data(), 52);
    p[52] = static_cast<uint8_t>(crc >> 8);
    p[53] = static_cast<uint8_t>(crc & 0xFF);
    return p;
}

} // namespace M17
} // namespace Bridge
