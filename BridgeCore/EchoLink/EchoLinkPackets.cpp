#include "EchoLinkPackets.h"

#include <cstdio>
#include <cstring>

namespace Bridge::EchoLink::Packets {

namespace {

constexpr uint8_t kRtpVersion = 3;
constexpr uint8_t kRtcpSr = 200, kRtcpRr = 201, kRtcpSdes = 202, kRtcpBye = 203;

void AddText(std::vector<uint8_t>& out, const std::string& text) {
    size_t n = text.size() > 255 ? 255 : text.size();
    out.push_back(static_cast<uint8_t>(n));
    out.insert(out.end(), text.begin(), text.begin() + n);
}

// The empty receiver report every EchoLink control packet starts with.
void AddReceiverReport(std::vector<uint8_t>& out) {
    out.push_back(kRtpVersion << 6);
    out.push_back(kRtcpRr);
    out.push_back(0);
    out.push_back(1);
    for (int i = 0; i < 4; ++i) out.push_back(0);
}

void FinishChunk(std::vector<uint8_t>& out, size_t chunkStart) {
    while ((out.size() - chunkStart) & 3) out.push_back(0);
    size_t words = (out.size() - chunkStart) / 4 - 1;
    out[chunkStart + 2] = static_cast<uint8_t>(words >> 8);
    out[chunkStart + 3] = static_cast<uint8_t>(words);
}

bool StartsWithReport(const uint8_t* p, size_t len) {
    if (len < 4) return false;
    const int version = (p[0] >> 6) & 3;
    if (version != kRtpVersion && version != 1) return false;
    if (p[0] & 0x20) return false; // padding
    return p[1] == kRtcpSr || p[1] == kRtcpRr;
}

// True if one of the chunks of a compound RTCP packet has the given type.
bool HasChunk(const uint8_t* p, size_t len, uint8_t type) {
    if (!StartsWithReport(p, len)) return false;
    const uint8_t* end = p + len;
    bool seen = false;
    while (p + 4 <= end) {
        const int version = (p[0] >> 6) & 3;
        if (version != kRtpVersion && version != 1) break;
        if (p[1] == type) seen = true;
        size_t chunk = (static_cast<size_t>(p[2]) << 8 | p[3]) * 4 + 4;
        if (p + chunk > end) break;
        p += chunk;
    }
    return seen;
}

} // namespace

std::vector<uint8_t> BuildSdes(const std::string& callsign, const std::string& name) {
    std::vector<uint8_t> out;
    AddReceiverReport(out);

    const size_t chunk = out.size();
    out.push_back(static_cast<uint8_t>((kRtpVersion << 6) | 1)); // version + one source
    out.push_back(kRtcpSdes);
    out.push_back(0); // length, set below
    out.push_back(0);
    for (int i = 0; i < 4; ++i) out.push_back(0); // SSRC

    out.push_back(kSdesCname);
    AddText(out, "CALLSIGN");

    char combined[256];
    std::snprintf(combined, sizeof(combined), "%-15s%s", callsign.c_str(), name.c_str());
    out.push_back(kSdesName);
    AddText(out, combined);

    out.push_back(kSdesEmail);
    AddText(out, "CALLSIGN");
    out.push_back(kSdesPhone);
    AddText(out, "08:30");

    out.push_back(kSdesEnd);
    out.push_back(0);
    FinishChunk(out, chunk);
    return out;
}

std::vector<uint8_t> BuildBye() {
    std::vector<uint8_t> out;
    AddReceiverReport(out);
    const size_t chunk = out.size();
    out.push_back(static_cast<uint8_t>((kRtpVersion << 6) | 1));
    out.push_back(kRtcpBye);
    out.push_back(0);
    out.push_back(0);
    for (int i = 0; i < 4; ++i) out.push_back(0);
    AddText(out, "jan2002");
    FinishChunk(out, chunk);
    return out;
}

bool IsSdes(const uint8_t* data, size_t len) { return HasChunk(data, len, kRtcpSdes); }
bool IsBye(const uint8_t* data, size_t len) { return HasChunk(data, len, kRtcpBye); }

std::string GetSdesItem(const uint8_t* p, size_t len, uint8_t item) {
    const uint8_t* end = p + len;
    while (p + 4 <= end) {
        const int version = (p[0] >> 6) & 3;
        if (version != kRtpVersion && version != 1) break;
        size_t chunk = (static_cast<size_t>(p[2]) << 8 | p[3]) * 4 + 4;
        if (chunk == 0 || p + chunk > end) break;
        if (p[1] == kRtcpSdes && (p[0] & 0x1F) > 0) {
            const uint8_t* cp = p + 8;
            const uint8_t* lp = p + chunk;
            while (cp + 2 <= lp) {
                uint8_t type = cp[0], n = cp[1];
                if (type == kSdesEnd) break;
                if (cp + 2 + n > lp) break;
                if (type == item) return std::string(reinterpret_cast<const char*>(cp + 2), n);
                cp += 2 + n;
            }
            break;
        }
        p += chunk;
    }
    return "";
}

std::string SanitizeCallsign(const std::string& call) {
    std::string out;
    for (char ch : call) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '/' ||
            ch == '*' || ch == '_') {
            out.push_back(ch);
            if (out.size() >= 32) break;
        }
    }
    return out;
}

void SplitName(const std::string& nameItem, std::string& callsign, std::string& name) {
    callsign.clear();
    name.clear();
    size_t sp = nameItem.find_first_of(" \t\r\n");
    callsign = SanitizeCallsign(sp == std::string::npos ? nameItem : nameItem.substr(0, sp));
    if (sp != std::string::npos) {
        size_t rest = nameItem.find_first_not_of(" \t\r\n", sp);
        if (rest != std::string::npos) name = nameItem.substr(rest);
    }
}

bool IsAudioPacket(const uint8_t* data, size_t len) { return len >= kVoiceHeaderBytes && data[0] == 0xC0; }

std::vector<uint8_t> BuildVoicePacket(uint16_t sequence, const uint8_t* gsm4frames) {
    std::vector<uint8_t> out(kVoiceHeaderBytes + kGsmFramesPerPacket * kGsmFrameBytes);
    out[0] = 0xC0; // version
    out[1] = 0x03; // payload type: GSM
    out[2] = static_cast<uint8_t>(sequence >> 8);
    out[3] = static_cast<uint8_t>(sequence);
    // time stamp and SSRC stay 0, as EchoLink sends them
    std::memcpy(out.data() + kVoiceHeaderBytes, gsm4frames, kGsmFramesPerPacket * kGsmFrameBytes);
    return out;
}

const uint8_t* VoicePayload(const uint8_t* data, size_t len) {
    if (!IsAudioPacket(data, len)) return nullptr;
    if (data[1] != 0x03) return nullptr; // not GSM
    if (len < kVoiceHeaderBytes + kGsmFramesPerPacket * kGsmFrameBytes) return nullptr;
    return data + kVoiceHeaderBytes;
}

std::vector<uint8_t> BuildInfoPacket(const std::string& text) {
    std::string body = "oNDATA\r" + text;
    for (char& c : body) {
        if (c == '\n') c = '\r';
    }
    std::vector<uint8_t> out(body.begin(), body.end());
    out.push_back(0);
    return out;
}

} // namespace Bridge::EchoLink::Packets
