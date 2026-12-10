#include "DStarFrame.h"

#include <algorithm>

namespace Bridge {
namespace DStar {

namespace {
// Callsigns arrive from other protocols (notably YSF clients such as QSOone,
// which pad their 10-byte name field with NUL bytes rather than spaces) and
// must come out as plain space-padded printable text: a D-Star header with a
// NUL or control byte in MY/RPT/UR is rejected by strict gateways even though
// the reflector forwards it. Stops at the first NUL, replaces any other
// non-printable byte with a space, and upper-cases.
template <size_t N>
std::array<char, N> SanitizePad(const std::string& callsign) {
    std::array<char, N> result;
    result.fill(' ');
    size_t n = std::min(callsign.size(), result.size());
    for (size_t i = 0; i < n; ++i) {
        char c = callsign[i];
        if (c == '\0') {
            break;
        }
        if (c < 32 || c > 126) {
            c = ' ';
        } else if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
        result[i] = c;
    }
    return result;
}
} // namespace

Callsign8 PadCallsign8(const std::string& callsign) {
    return SanitizePad<kLongCallsignLength>(callsign);
}

Callsign4 PadCallsign4(const std::string& callsign) {
    return SanitizePad<kShortCallsignLength>(callsign);
}

uint16_t ComputeHeaderCrc(const Header& header) {
    Byte bytes[3 + 8 + 8 + 8 + 8 + 4];
    size_t n = 0;
    bytes[n++] = header.flag1;
    bytes[n++] = header.flag2;
    bytes[n++] = header.flag3;
    for (char c : header.rpt2) bytes[n++] = static_cast<Byte>(c);
    for (char c : header.rpt1) bytes[n++] = static_cast<Byte>(c);
    for (char c : header.urCall) bytes[n++] = static_cast<Byte>(c);
    for (char c : header.myCall1) bytes[n++] = static_cast<Byte>(c);
    for (char c : header.myCall2) bytes[n++] = static_cast<Byte>(c);

    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; ++i) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1) ? static_cast<uint16_t>((crc >> 1) ^ 0x8408) : static_cast<uint16_t>(crc >> 1);
        }
    }
    return static_cast<uint16_t>(~crc);
}

std::string TrimCallsign(const char* field, size_t length) {
    size_t end = length;
    while (end > 0 && (field[end - 1] == ' ' || field[end - 1] == '\0')) {
        --end;
    }
    return std::string(field, end);
}

} // namespace DStar
} // namespace Bridge
