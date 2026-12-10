#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "../Common/Types.h"

namespace Bridge {
namespace M17 {

// M17 over IP (UDP, default port 17000) - verified against the reference
// reflector (n7tae/mrefd, GPLv3): protocol.cpp / packet.cpp / Packet-Description.md.
//
// Link packets:  "CONN"+src(6)+module(1) = 11 bytes   client -> reflector (link)
//                "LSTN"+src(6)+module(1) = 11 bytes   same, receive-only
//                "ACKN" (4)                           reflector -> client (linked)
//                "NACK" (4)                           reflector -> client (refused)
//                "PING"/"PONG"+callsign(6) = 10 bytes keepalive, both ways, ~3 s
//                "DISC"+callsign(6) = 10 bytes        unlink (either direction)
// Stream packet: 54 bytes
//   0  "M17 "      4   magic
//   4  StreamID    2   big endian, never zero
//   6  DST         6   encoded address
//   12 SRC         6   encoded address
//   18 TYPE        2   big endian
//   20 META        14
//   34 FN          2   big endian; bit 15 set on the last frame of the stream
//   36 PAYLOAD     16  two Codec 2 3200 frames (8 bytes = 20 ms each) = 40 ms
//   52 CRC         2   big endian, CRC-16 (poly 0x5935, init 0xFFFF) of bytes 0..51

constexpr uint16_t kDefaultPort = 17000;
constexpr size_t kStreamPacketSize = 54;
constexpr size_t kPayloadBytes = 16;
constexpr size_t kMetaBytes = 14;

// LSF TYPE: stream (bit 0) + data type "voice" (bits 2:1 = 10b) + no encryption,
// CAN 0. A stream whose TYPE differs (voice+data, encrypted, ...) is not
// something this bridge can transcode.
constexpr uint16_t kTypeVoiceStream = 0x0005;

using Address = std::array<uint8_t, 6>;

struct StreamFrame {
    uint16_t streamId = 0;
    Address dst{};
    Address src{};
    uint16_t type = kTypeVoiceStream;
    std::array<uint8_t, kMetaBytes> meta{};
    uint16_t frameNumber = 0; // 15-bit counter
    bool lastFrame = false;
    std::array<uint8_t, kPayloadBytes> payload{};
};

// Base-40 address encoding (alphabet " A-Z0-9-/."), per the M17 specification.
Address EncodeAddress(const std::string& text);
// Returns the text; the broadcast address decodes to "@ALL".
std::string DecodeAddress(const Address& address);
Address BroadcastAddress();

uint16_t Crc16(const uint8_t* data, size_t length);

// Parses / builds the 54-byte stream packet (CRC checked / written).
bool ParseStreamPacket(const ByteBuffer& packet, StreamFrame& out);
ByteBuffer BuildStreamPacket(const StreamFrame& frame);

} // namespace M17
} // namespace Bridge
