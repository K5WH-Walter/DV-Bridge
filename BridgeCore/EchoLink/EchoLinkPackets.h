#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Bridge::EchoLink::Packets {

constexpr int kAudioPort = 5198;
constexpr int kControlPort = 5199;
constexpr size_t kGsmFramesPerPacket = 4; // 4 x 20 ms = 80 ms of audio per packet
constexpr size_t kGsmFrameBytes = 33;
constexpr size_t kVoiceHeaderBytes = 12;

enum SdesItem : uint8_t { kSdesEnd = 0, kSdesCname = 1, kSdesName = 2, kSdesEmail = 3, kSdesPhone = 4, kSdesPriv = 8 };

// RTCP control packets (sent to the remote's port 5199).
std::vector<uint8_t> BuildSdes(const std::string& callsign, const std::string& name);
std::vector<uint8_t> BuildBye();
bool IsSdes(const uint8_t* data, size_t len);
bool IsBye(const uint8_t* data, size_t len);
// Text of one SDES item (e.g. kSdesName = "K5WH           Walter, TX"), or "" if absent.
std::string GetSdesItem(const uint8_t* data, size_t len, uint8_t item);
// Callsign and name out of an SDES NAME item: "<call> <name...>".
void SplitName(const std::string& nameItem, std::string& callsign, std::string& name);
std::string SanitizeCallsign(const std::string& call);

// Audio (sent to the remote's port 5198). One packet = header + 4 GSM frames.
bool IsAudioPacket(const uint8_t* data, size_t len);
std::vector<uint8_t> BuildVoicePacket(uint16_t sequence, const uint8_t* gsm4frames /* 4 * 33 bytes */);
// Pointer to the GSM payload of a received voice packet, or nullptr if too short / not GSM.
const uint8_t* VoicePayload(const uint8_t* data, size_t len);

// "oNDATA\r" + text: the station information EchoLink clients display.
std::vector<uint8_t> BuildInfoPacket(const std::string& text);

} // namespace Bridge::EchoLink::Packets
