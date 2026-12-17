#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// IAX2 (RFC 5456) framing, just the parts an AllStar node link needs:
// full frames (signalling, control, text, the first voice frame), mini voice
// frames, information elements and mu-law audio.
namespace Bridge::AllStar::Iax {

enum FrameType : uint8_t { kDtmf = 1, kVoice = 2, kVideo = 3, kControl = 4, kNull = 5, kIax = 6, kText = 7 };

enum IaxCommand : uint8_t {
    kNew = 1, kPing = 2, kPong = 3, kAck = 4, kHangup = 5, kReject = 6, kAccept = 7, kAuthReq = 8, kAuthRep = 9,
    kInval = 10, kLagRq = 11, kLagRp = 12, kVnak = 18, kCallToken = 40,
};

enum ControlCommand : uint8_t { kCtlHangup = 1, kCtlRinging = 3, kCtlAnswer = 4, kCtlBusy = 5, kCtlCongestion = 8,
                                kCtlRadioKey = 12, kCtlRadioUnkey = 13 };

enum InfoElement : uint8_t {
    kIeCalledNumber = 1, kIeCallingNumber = 2, kIeCallingName = 4, kIeCalledContext = 5, kIeUsername = 6,
    kIeCapability = 8, kIeFormat = 9, kIeVersion = 11, kIeAuthMethods = 14, kIeChallenge = 15, kIeMd5Result = 16,
    kIeApparentAddr = 18, kIeRefresh = 19, kIeCause = 22, kIeCallToken = 54,
};

constexpr uint32_t kFormatUlaw = 4;
constexpr size_t kFullHeaderBytes = 12;
constexpr size_t kMiniHeaderBytes = 4;

struct Packet {
    bool full = false;
    uint16_t sourceCall = 0; // the sender's call number
    uint16_t destCall = 0;   // full frames: the receiver's call number
    bool retransmit = false;
    uint32_t timestamp = 0;  // full: ms; mini: low 16 bits
    uint8_t outSeq = 0;
    uint8_t inSeq = 0;
    uint8_t type = 0;
    uint32_t subclass = 0;
    std::vector<uint8_t> payload; // IEs, text, or audio
};

bool Parse(const uint8_t* data, size_t size, Packet& out);

std::vector<uint8_t> BuildFull(uint16_t sourceCall, uint16_t destCall, bool retransmit, uint32_t timestamp, uint8_t outSeq,
                               uint8_t inSeq, uint8_t type, uint32_t subclass, const std::vector<uint8_t>& payload);
std::vector<uint8_t> BuildMini(uint16_t sourceCall, uint16_t timestamp16, const uint8_t* audio, size_t size);

// Information elements
class IeWriter {
public:
    void Str(uint8_t ie, const std::string& value);
    void U8(uint8_t ie, uint8_t value);
    void U16(uint8_t ie, uint16_t value);
    void U32(uint8_t ie, uint32_t value);
    void Empty(uint8_t ie) { m_data.push_back(ie); m_data.push_back(0); }
    const std::vector<uint8_t>& Data() const { return m_data; }

private:
    std::vector<uint8_t> m_data;
};

using IeMap = std::map<uint8_t, std::vector<uint8_t>>;
bool ParseIes(const std::vector<uint8_t>& payload, IeMap& out); // false if truncated
std::string IeString(const IeMap& ies, uint8_t ie);
bool IePresent(const IeMap& ies, uint8_t ie);
uint32_t IeU32(const IeMap& ies, uint8_t ie, uint32_t fallback = 0);

// G.711 mu-law
uint8_t LinearToUlaw(int16_t sample);
int16_t UlawToLinear(uint8_t code);

} // namespace Bridge::AllStar::Iax
