#pragma once

#include "../Common/Types.h"

namespace Bridge {

// Packet framing for the DVSI AMBE3000/AMBE3003 family serial protocol, as
// used over USB-CDC by ThumbDV, DV3000, and DVstick-33 dongles.
//
// Wire format: [0x61 START][LEN_HI][LEN_LO][PKT_TYPE][FIELD_ID][FIELD_DATA...]
// LEN is the byte count of everything from FIELD_ID onward (i.e. it does NOT
// include the START/LEN/PKT_TYPE bytes themselves).
//
// Field values below (start byte, packet types, RATEP field id, PRODID field
// id) are cross-checked against two independent packet-transcription passes
// of the open-source serialDV project (github.com/f4exb/serialDV,
// dvcontroller.h/.cpp, GPLv2) and were consistent both times.
//
// The two RATEP data tables (DStarRatep / YsfVdMode1Ratep) come from the same
// source but were obtained via automated web-content summarization rather
// than a byte-for-byte manual diff, so there is residual transcription risk
// on those specific 12-byte tables. They are isolated here as the single
// place to correct if DongleTestTool's hardware round-trip test (Phase 1)
// shows the dongle rejecting/misbehaving on SetRateProfile(). Authoritative
// source if correction is needed: DVSI AMBE-3000F manual
// (https://www.dvsinc.com/manuals/AMBE-3000F_manual.pdf, pages 93-94) or a
// hand-verified read of serialDV's dvcontroller.h.
namespace Ambe3000 {

constexpr Byte kStartByte = 0x61;

enum class PacketType : Byte {
    Control = 0x00,
    Channel = 0x01, // compressed AMBE bits
    Speech = 0x02,  // linear PCM samples
};

enum class ControlField : Byte {
    RateP = 0x0A,
    ProdId = 0x30,
    Ready = 0x39,
};

constexpr Byte kChannelFieldId = 0x01; // "CHAND": [bitCount][packed bits...]
constexpr Byte kSpeechFieldId = 0x00;  // "SPEECHD": [sampleCount][16-bit samples...]

constexpr int kDStarChannelBits = 72;     // 9 bytes packed
constexpr int kYsfVdMode1ChannelBits = 72; // 9 bytes packed (same chip word width, different RATEP)
constexpr int kYsfVdMode2ChannelBits = 49; // 7 bytes packed - confirmed via serialDV dvcontroller.cpp's
                                            // getNbMbeBits(DVRate2450)==49 / getNbMbeBytes(DVRate2450)==7,
                                            // fetched as complete verbatim source (not summarized).
constexpr int kSamplesPerFrame = 160;      // 8kHz * 20ms

// RATEP configuration payload (12 bytes, following the 0x0A field-id byte)
// for each profile this bridge needs. See the file-level comment above about
// transcription-risk on these specific tables. kYsfVdMode2Ratep ("DVRate2450"
// in serialDV) was pulled from a complete verbatim fetch of dvcontroller.h,
// not summarized, so it doesn't carry the same residual risk as the other two.
constexpr Byte kDStarRatep[12] = {
    0x01, 0x30, 0x07, 0x63, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
};
constexpr Byte kYsfVdMode1Ratep[12] = {
    0x04, 0x31, 0x07, 0x54, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6F, 0x48,
};
constexpr Byte kYsfVdMode2Ratep[12] = {
    0x04, 0x31, 0x07, 0x54, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x70, 0x31,
};

// Builds a full Control/RateP packet for the given 12-byte RATEP table.
ByteBuffer BuildSetRateProfilePacket(const Byte ratep[12]);

// Builds a Control/ProdId query packet (no payload beyond the field id).
ByteBuffer BuildProdIdRequestPacket();

// Builds a Channel packet carrying `bitCount` bits of packed AMBE data.
ByteBuffer BuildChannelPacket(const ByteBuffer& packedAmbeBits, int bitCount);

// Builds a Speech packet carrying 16-bit PCM samples (big-endian, per DVSI
// convention) for one vocoder frame.
ByteBuffer BuildSpeechPacket(const PcmSamples& samples);

enum class ParseStatus {
    Ok,
    NeedMoreData, // buffer doesn't yet contain a full packet; read more and retry
    Malformed,    // bad start byte; caller should discard/resync
};

struct ParsedPacket {
    ParseStatus status = ParseStatus::NeedMoreData;
    PacketType type{};
    Byte fieldId = 0;
    ByteBuffer fieldData; // everything after fieldId
    size_t bytesConsumed = 0; // valid only when status == Ok
};

// Parses one complete packet from the start of `buffer`.
ParsedPacket ParsePacket(const ByteBuffer& buffer);

// Extracts PCM samples from a parsed Speech packet's fieldData.
PcmSamples ExtractSpeechSamples(const ParsedPacket& packet);

// Extracts packed AMBE bits from a parsed Channel packet's fieldData.
ByteBuffer ExtractChannelBits(const ParsedPacket& packet);

} // namespace Ambe3000

} // namespace Bridge
