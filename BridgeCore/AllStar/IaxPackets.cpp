#include "IaxPackets.h"

#include <cstring>

namespace Bridge::AllStar::Iax {

namespace {
uint16_t Be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t Be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
void PutBe16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(static_cast<uint8_t>(x >> 8)); v.push_back(static_cast<uint8_t>(x)); }
void PutBe32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(static_cast<uint8_t>(x >> 24)); v.push_back(static_cast<uint8_t>(x >> 16));
    v.push_back(static_cast<uint8_t>(x >> 8)); v.push_back(static_cast<uint8_t>(x));
}

// A subclass of 128 or more travels as a power of two: 0x80 | log2.
uint8_t CompressSubclass(uint32_t sub) {
    if (sub < 0x80) return static_cast<uint8_t>(sub);
    for (uint8_t bit = 0; bit < 32; ++bit) {
        if ((1u << bit) == sub) return static_cast<uint8_t>(0x80 | bit);
    }
    return 0;
}
uint32_t UncompressSubclass(uint8_t csub) {
    if (csub & 0x80) return 1u << (csub & 0x1F);
    return csub;
}
} // namespace

bool Parse(const uint8_t* data, size_t size, Packet& out) {
    out = Packet{};
    if (size < kMiniHeaderBytes) return false;
    const uint16_t first = Be16(data);
    if (first & 0x8000) { // full frame
        if (size < kFullHeaderBytes) return false;
        out.full = true;
        out.sourceCall = first & 0x7FFF;
        const uint16_t second = Be16(data + 2);
        out.retransmit = (second & 0x8000) != 0;
        out.destCall = second & 0x7FFF;
        out.timestamp = Be32(data + 4);
        out.outSeq = data[8];
        out.inSeq = data[9];
        out.type = data[10];
        out.subclass = UncompressSubclass(data[11]);
        out.payload.assign(data + kFullHeaderBytes, data + size);
        return true;
    }
    out.full = false; // mini voice frame
    out.sourceCall = first & 0x7FFF;
    out.timestamp = Be16(data + 2);
    out.type = kVoice;
    out.payload.assign(data + kMiniHeaderBytes, data + size);
    return true;
}

std::vector<uint8_t> BuildFull(uint16_t sourceCall, uint16_t destCall, bool retransmit, uint32_t timestamp, uint8_t outSeq,
                               uint8_t inSeq, uint8_t type, uint32_t subclass, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> v;
    v.reserve(kFullHeaderBytes + payload.size());
    PutBe16(v, static_cast<uint16_t>(0x8000 | (sourceCall & 0x7FFF)));
    PutBe16(v, static_cast<uint16_t>((retransmit ? 0x8000 : 0) | (destCall & 0x7FFF)));
    PutBe32(v, timestamp);
    v.push_back(outSeq);
    v.push_back(inSeq);
    v.push_back(type);
    v.push_back(CompressSubclass(subclass));
    v.insert(v.end(), payload.begin(), payload.end());
    return v;
}

std::vector<uint8_t> BuildMini(uint16_t sourceCall, uint16_t timestamp16, const uint8_t* audio, size_t size) {
    std::vector<uint8_t> v;
    v.reserve(kMiniHeaderBytes + size);
    PutBe16(v, static_cast<uint16_t>(sourceCall & 0x7FFF));
    PutBe16(v, timestamp16);
    v.insert(v.end(), audio, audio + size);
    return v;
}

void IeWriter::Str(uint8_t ie, const std::string& value) {
    const size_t n = value.size() > 255 ? 255 : value.size();
    m_data.push_back(ie);
    m_data.push_back(static_cast<uint8_t>(n));
    m_data.insert(m_data.end(), value.begin(), value.begin() + n);
}
void IeWriter::U8(uint8_t ie, uint8_t value) { m_data.push_back(ie); m_data.push_back(1); m_data.push_back(value); }
void IeWriter::U16(uint8_t ie, uint16_t value) { m_data.push_back(ie); m_data.push_back(2); PutBe16(m_data, value); }
void IeWriter::U32(uint8_t ie, uint32_t value) { m_data.push_back(ie); m_data.push_back(4); PutBe32(m_data, value); }

bool ParseIes(const std::vector<uint8_t>& payload, IeMap& out) {
    out.clear();
    size_t pos = 0;
    while (pos < payload.size()) {
        if (pos + 2 > payload.size()) return false;
        const uint8_t ie = payload[pos];
        const size_t len = payload[pos + 1];
        pos += 2;
        if (pos + len > payload.size()) return false;
        out[ie] = std::vector<uint8_t>(payload.begin() + pos, payload.begin() + pos + len);
        pos += len;
    }
    return true;
}

std::string IeString(const IeMap& ies, uint8_t ie) {
    auto it = ies.find(ie);
    return it == ies.end() ? std::string() : std::string(it->second.begin(), it->second.end());
}
bool IePresent(const IeMap& ies, uint8_t ie) { return ies.find(ie) != ies.end(); }
uint32_t IeU32(const IeMap& ies, uint8_t ie, uint32_t fallback) {
    auto it = ies.find(ie);
    if (it == ies.end() || it->second.size() != 4) return fallback;
    return Be32(it->second.data());
}

// ---- G.711 mu-law ----------------------------------------------------------

uint8_t LinearToUlaw(int16_t sample) {
    constexpr int kBias = 0x84, kClip = 32635;
    int s = sample;
    const int sign = (s < 0) ? 0x80 : 0;
    if (s < 0) s = -s;
    if (s > kClip) s = kClip;
    s += kBias;
    int exponent = 7;
    for (int mask = 0x4000; (s & mask) == 0 && exponent > 0; mask >>= 1) --exponent;
    const int mantissa = (s >> (exponent + 3)) & 0x0F;
    return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
}

int16_t UlawToLinear(uint8_t code) {
    code = static_cast<uint8_t>(~code);
    const int sign = code & 0x80;
    const int exponent = (code >> 4) & 0x07;
    const int mantissa = code & 0x0F;
    int sample = ((mantissa << 3) + 0x84) << exponent;
    sample -= 0x84;
    return static_cast<int16_t>(sign ? -sample : sample);
}

} // namespace Bridge::AllStar::Iax
