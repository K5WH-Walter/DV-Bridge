#pragma once

#include <cstdint>

namespace Bridge {
namespace Ysf {

// Frame Information CHannel: a 6-byte logical structure (FI/CM/BN/BT/FN/FT/
// DT/MR/Dev/DGId fields + CCITT16 checksum) carried, after Golay(24,12,8) x4
// + K=5 convolutional coding + a fixed bit-interleave, in the 25 bytes
// following the 5-byte sync word of every on-air YSF frame.
//
// Wire format verified against g4klx/YSFClients (YSFGateway/YSFFICH.cpp,
// GPLv2): the interleave table, Golay/convolution wrapping, and CRC
// placement are a direct port. The exact bit ordering used for FI/CM/BN/BT/
// FN/FT/DT/MR/Dev/DGId within their host bytes was inferred (LSB-first
// convention) rather than obtained as literal shift/mask source, so treat
// those specific field values as needing confirmation against live traffic
// (YSFClientTestTool's job) even though the framing/FEC layer around them
// round-trips correctly on its own.
class YsfFich {
public:
    YsfFich() = default;

    // frame points at the start of the 120-byte on-air frame (sync included).
    // Returns false if the CRC or FEC decode failed.
    bool Decode(const uint8_t* frame);
    void Encode(uint8_t* frame) const;

    uint8_t GetFI() const { return static_cast<uint8_t>((m_fich[0] >> 6) & 0x03); }
    void SetFI(uint8_t v) { m_fich[0] = static_cast<uint8_t>((m_fich[0] & ~0xC0) | ((v & 0x03) << 6)); }

    uint8_t GetCM() const { return static_cast<uint8_t>((m_fich[0] >> 2) & 0x03); }
    void SetCM(uint8_t v) { m_fich[0] = static_cast<uint8_t>((m_fich[0] & ~0x0C) | ((v & 0x03) << 2)); }

    uint8_t GetBN() const { return static_cast<uint8_t>(m_fich[0] & 0x03); }
    void SetBN(uint8_t v) { m_fich[0] = static_cast<uint8_t>((m_fich[0] & ~0x03) | (v & 0x03)); }

    uint8_t GetBT() const { return static_cast<uint8_t>((m_fich[1] >> 6) & 0x03); }
    void SetBT(uint8_t v) { m_fich[1] = static_cast<uint8_t>((m_fich[1] & ~0xC0) | ((v & 0x03) << 6)); }

    uint8_t GetFN() const { return static_cast<uint8_t>((m_fich[1] >> 3) & 0x07); }
    void SetFN(uint8_t v) { m_fich[1] = static_cast<uint8_t>((m_fich[1] & ~0x38) | ((v & 0x07) << 3)); }

    uint8_t GetFT() const { return static_cast<uint8_t>(m_fich[1] & 0x07); }
    void SetFT(uint8_t v) { m_fich[1] = static_cast<uint8_t>((m_fich[1] & ~0x07) | (v & 0x07)); }

    uint8_t GetDT() const { return static_cast<uint8_t>(m_fich[2] & 0x03); }
    void SetDT(uint8_t v) { m_fich[2] = static_cast<uint8_t>((m_fich[2] & ~0x03) | (v & 0x03)); }

    uint8_t GetMR() const { return static_cast<uint8_t>((m_fich[2] >> 3) & 0x03); }
    void SetMR(uint8_t v) { m_fich[2] = static_cast<uint8_t>((m_fich[2] & ~0x18) | ((v & 0x03) << 3)); }

    bool GetDev() const { return ((m_fich[2] >> 6) & 0x01) != 0; }
    void SetDev(bool v) { m_fich[2] = static_cast<uint8_t>((m_fich[2] & ~0x40) | (v ? 0x40 : 0x00)); }

    uint8_t GetDGId() const { return static_cast<uint8_t>(m_fich[3] & 0x7F); }
    void SetDGId(uint8_t v) { m_fich[3] = static_cast<uint8_t>((m_fich[3] & ~0x7F) | (v & 0x7F)); }

private:
    uint8_t m_fich[6] = {0, 0, 0, 0, 0, 0};
};

// DT (Data Type) field values.
namespace DataType {
constexpr uint8_t VdMode1 = 0x00;
constexpr uint8_t DataFrMode = 0x01;
constexpr uint8_t VdMode2 = 0x02;
constexpr uint8_t VoiceFrMode = 0x03;
} // namespace DataType

// FI (Frame Information) field values.
namespace FrameInfo {
constexpr uint8_t Header = 0x00;
constexpr uint8_t Communications = 0x01;
constexpr uint8_t Terminator = 0x02;
constexpr uint8_t Test = 0x03;
} // namespace FrameInfo

} // namespace Ysf
} // namespace Bridge
