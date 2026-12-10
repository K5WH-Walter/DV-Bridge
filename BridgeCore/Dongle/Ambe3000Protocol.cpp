#include "Ambe3000Protocol.h"

namespace Bridge {
namespace Ambe3000 {

namespace {

ByteBuffer BuildPacket(PacketType type, const ByteBuffer& payload) {
    // payload here is [fieldId][...whatever follows fieldId]; LEN covers all of it.
    ByteBuffer packet;
    packet.reserve(4 + payload.size());
    packet.push_back(kStartByte);
    packet.push_back(static_cast<Byte>((payload.size() >> 8) & 0xFF));
    packet.push_back(static_cast<Byte>(payload.size() & 0xFF));
    packet.push_back(static_cast<Byte>(type));
    packet.insert(packet.end(), payload.begin(), payload.end());
    return packet;
}

} // namespace

ByteBuffer BuildSetRateProfilePacket(const Byte ratep[12]) {
    ByteBuffer payload;
    payload.reserve(13);
    payload.push_back(static_cast<Byte>(ControlField::RateP));
    payload.insert(payload.end(), ratep, ratep + 12);
    return BuildPacket(PacketType::Control, payload);
}

ByteBuffer BuildProdIdRequestPacket() {
    ByteBuffer payload{static_cast<Byte>(ControlField::ProdId)};
    return BuildPacket(PacketType::Control, payload);
}

ByteBuffer BuildChannelPacket(const ByteBuffer& packedAmbeBits, int bitCount) {
    ByteBuffer payload;
    payload.reserve(2 + packedAmbeBits.size());
    payload.push_back(kChannelFieldId);
    payload.push_back(static_cast<Byte>(bitCount & 0xFF));
    payload.insert(payload.end(), packedAmbeBits.begin(), packedAmbeBits.end());
    return BuildPacket(PacketType::Channel, payload);
}

ByteBuffer BuildSpeechPacket(const PcmSamples& samples) {
    ByteBuffer payload;
    payload.reserve(2 + samples.size() * 2);
    payload.push_back(kSpeechFieldId);
    payload.push_back(static_cast<Byte>(samples.size() & 0xFF));
    for (int16_t sample : samples) {
        // Big-endian per DVSI convention. Only needs to be internally
        // consistent since this app never plays PCM out to a real sound card.
        payload.push_back(static_cast<Byte>((sample >> 8) & 0xFF));
        payload.push_back(static_cast<Byte>(sample & 0xFF));
    }
    return BuildPacket(PacketType::Speech, payload);
}

ParsedPacket ParsePacket(const ByteBuffer& buffer) {
    ParsedPacket result;

    if (buffer.size() < 4) {
        result.status = ParseStatus::NeedMoreData;
        return result;
    }
    if (buffer[0] != kStartByte) {
        result.status = ParseStatus::Malformed;
        return result;
    }

    size_t length = (static_cast<size_t>(buffer[1]) << 8) | buffer[2];
    size_t totalSize = 4 + length;
    if (buffer.size() < totalSize) {
        result.status = ParseStatus::NeedMoreData;
        return result;
    }
    if (length < 1) {
        // Every known packet type carries at least a field-id byte.
        result.status = ParseStatus::Malformed;
        return result;
    }

    result.type = static_cast<PacketType>(buffer[3]);
    result.fieldId = buffer[4];
    result.fieldData.assign(buffer.begin() + 5, buffer.begin() + totalSize);
    result.bytesConsumed = totalSize;
    result.status = ParseStatus::Ok;
    return result;
}

PcmSamples ExtractSpeechSamples(const ParsedPacket& packet) {
    PcmSamples samples;
    if (packet.status != ParseStatus::Ok || packet.fieldData.empty()) {
        return samples;
    }
    Byte sampleCount = packet.fieldData[0];
    samples.reserve(sampleCount);
    for (size_t i = 0; i < sampleCount; ++i) {
        size_t offset = 1 + i * 2;
        if (offset + 2 > packet.fieldData.size()) {
            break;
        }
        int16_t sample = static_cast<int16_t>((packet.fieldData[offset] << 8) | packet.fieldData[offset + 1]);
        samples.push_back(sample);
    }
    return samples;
}

ByteBuffer ExtractChannelBits(const ParsedPacket& packet) {
    if (packet.status != ParseStatus::Ok || packet.fieldData.size() < 2) {
        return {};
    }
    // fieldData[0] is the bit count; the packed bits follow.
    return ByteBuffer(packet.fieldData.begin() + 1, packet.fieldData.end());
}

} // namespace Ambe3000
} // namespace Bridge
