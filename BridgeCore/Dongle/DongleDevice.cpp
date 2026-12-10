#include "DongleDevice.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cwchar>

#include "../Common/Logger.h"

namespace Bridge {

using namespace std::chrono;

namespace {
// The AMBE3000 chip appears to have a finite internal request queue:
// empirically (DongleTestTool's "sweep" mode against a real ThumbDV) pipelined
// batches were lossless through 50 in-flight requests, started dropping at 59
// (Windows-side SetupComm buffer size made no difference, pointing at a
// chip-side limit, not a driver one), and lost a contiguous block from there
// to the end of the batch - the chip silently stops accepting requests past
// its queue depth rather than erroring. Chunking at a safe margin below that
// keeps DecodeBatch/EncodeBatch reliable regardless of how large a list a
// caller passes in.
constexpr size_t kMaxPipelineDepth = 40;

// A target is a UDP endpoint if it starts with "udp:" or contains a ':'
// (COM port names never do). Accepts "udp:host:port" or "host:port".
bool IsUdpTarget(const std::wstring& target) {
    return (target.size() >= 4 && _wcsnicmp(target.c_str(), L"udp:", 4) == 0) ||
           target.find(L':') != std::wstring::npos;
}

bool ParseUdpTarget(const std::wstring& target, UdpEndpoint& out) {
    std::wstring s = target;
    if (s.size() >= 4 && _wcsnicmp(s.c_str(), L"udp:", 4) == 0) {
        s = s.substr(4);
    }
    size_t colon = s.rfind(L':');
    if (colon == std::wstring::npos || colon == 0 || colon + 1 >= s.size()) {
        return false;
    }
    wchar_t* end = nullptr;
    long port = std::wcstol(s.c_str() + colon + 1, &end, 10);
    if (end == nullptr || *end != L'\0' || port < 1 || port > 65535) {
        return false;
    }
    out.host = s.substr(0, colon);
    out.port = static_cast<uint16_t>(port);
    return true;
}
} // namespace

DongleDevice::DongleDevice() = default;

bool DongleDevice::SplitUdpTarget(const std::wstring& target, std::wstring& host, uint16_t& port) {
    if (!IsUdpTarget(target)) {
        return false;
    }
    UdpEndpoint endpoint;
    if (!ParseUdpTarget(target, endpoint)) {
        return false;
    }
    host = endpoint.host;
    port = endpoint.port;
    return true;
}

bool DongleDevice::Open(const std::wstring& target, uint32_t baudRate) {
    Close();
    // A fresh connection says nothing about the chip's current rate profile
    // (a network server's virtual chip keeps its state between our sessions),
    // so never trust a profile cached from before.
    m_hasCurrentProfile = false;

    if (IsUdpTarget(target)) {
        UdpEndpoint endpoint;
        if (!ParseUdpTarget(target, endpoint)) {
            m_lastError = L"Bad UDP target '" + target + L"' (expected host:port, e.g. 192.168.3.27:2460)";
            return false;
        }
        if (!m_udp.Open(0)) {
            m_lastError = L"Failed to open UDP socket: " + m_udp.LastError();
            return false;
        }
        m_udpEndpoint = endpoint;
        m_useUdp = true;
        return true;
    }

    m_useUdp = false;
    if (!m_serial.Open(target, baudRate)) {
        m_lastError = L"Failed to open " + target + L": " + m_serial.LastError();
        return false;
    }
    return true;
}

void DongleDevice::Close() {
    m_serial.Close();
    m_udp.Close();
    m_useUdp = false;
    m_readBuffer.clear();
}

bool DongleDevice::TransportWrite(const ByteBuffer& data) {
    if (m_useUdp) {
        return m_udp.SendTo(m_udpEndpoint, data);
    }
    return m_serial.Write(data);
}

bool DongleDevice::TransportRead(ByteBuffer& out, size_t maxBytes, uint32_t timeoutMs) {
    if (m_useUdp) {
        UdpEndpoint from;
        return m_udp.RecvFrom(out, from, timeoutMs);
    }
    return m_serial.Read(out, maxBytes, timeoutMs);
}

Ambe3000::ParsedPacket DongleDevice::ReadOnePacket(uint32_t timeoutMs) {
    auto deadline = steady_clock::now() + milliseconds(timeoutMs);

    while (true) {
        auto parsed = Ambe3000::ParsePacket(m_readBuffer);
        if (parsed.status == Ambe3000::ParseStatus::Ok) {
            m_readBuffer.erase(m_readBuffer.begin(), m_readBuffer.begin() + parsed.bytesConsumed);
            return parsed;
        }
        if (parsed.status == Ambe3000::ParseStatus::Malformed) {
            // Resync: drop the bad leading byte and keep looking.
            m_readBuffer.erase(m_readBuffer.begin());
            continue;
        }

        if (steady_clock::now() >= deadline) {
            return parsed; // NeedMoreData - caller treats as timeout/failure
        }

        ByteBuffer chunk;
        auto remaining = duration_cast<milliseconds>(deadline - steady_clock::now()).count();
        uint32_t chunkTimeout = remaining > 0 ? static_cast<uint32_t>(remaining) : 1;
        if (!TransportRead(chunk, 512, chunkTimeout)) {
            Ambe3000::ParsedPacket failure;
            failure.status = Ambe3000::ParseStatus::Malformed;
            return failure;
        }
        if (!chunk.empty()) {
            m_readBuffer.insert(m_readBuffer.end(), chunk.begin(), chunk.end());
        }
    }
}

std::wstring DongleDevice::QueryProductId() {
    ByteBuffer request = Ambe3000::BuildProdIdRequestPacket();
    if (!TransportWrite(request)) {
        m_lastError = L"Write failed sending PRODID request";
        return L"";
    }

    auto response = ReadOnePacket(1000);
    if (response.status != Ambe3000::ParseStatus::Ok ||
        response.type != Ambe3000::PacketType::Control ||
        response.fieldId != static_cast<Byte>(Ambe3000::ControlField::ProdId)) {
        m_lastError = L"No valid PRODID response from dongle";
        return L"";
    }

    std::wstring result;
    result.reserve(response.fieldData.size());
    for (Byte b : response.fieldData) {
        if (b == 0) {
            break;
        }
        result.push_back(static_cast<wchar_t>(b));
    }
    return result;
}

bool DongleDevice::SetRateProfile(VocoderProfile profile) {
    if (m_hasCurrentProfile && profile == m_currentProfile) {
        return true; // already set - see the header comment for why skipping matters here
    }

    const Byte* ratep = Ambe3000::kDStarRatep;
    if (profile == VocoderProfile::YsfVdMode1) {
        ratep = Ambe3000::kYsfVdMode1Ratep;
    } else if (profile == VocoderProfile::YsfVdMode2) {
        ratep = Ambe3000::kYsfVdMode2Ratep;
    }
    ByteBuffer request = Ambe3000::BuildSetRateProfilePacket(ratep);
    if (!TransportWrite(request)) {
        m_lastError = L"Write failed sending RateP config";
        return false;
    }

    // Best-effort: some firmware acks with an echoed Control packet, some
    // don't. Either way, log what (if anything) comes back so Phase 1
    // hardware testing can confirm which behavior this dongle exhibits.
    auto response = ReadOnePacket(300);
    if (response.status == Ambe3000::ParseStatus::Ok) {
        Logger::Instance().Info(L"SetRateProfile: dongle responded to RateP config");
    } else {
        Logger::Instance().Info(L"SetRateProfile: no response to RateP config (may be normal for this firmware)");
    }
    m_currentProfile = profile;
    m_hasCurrentProfile = true;
    return true;
}

PcmSamples DongleDevice::Decode(const ByteBuffer& packedAmbeBits, int bitCount) {
    ByteBuffer request = Ambe3000::BuildChannelPacket(packedAmbeBits, bitCount);
    if (!TransportWrite(request)) {
        m_lastError = L"Write failed sending Channel packet";
        return {};
    }

    auto response = ReadOnePacket(200);
    if (response.status != Ambe3000::ParseStatus::Ok || response.type != Ambe3000::PacketType::Speech) {
        m_lastError = L"No valid Speech response from dongle (decode)";
        return {};
    }
    return Ambe3000::ExtractSpeechSamples(response);
}

ByteBuffer DongleDevice::Encode(const PcmSamples& samples) {
    ByteBuffer request = Ambe3000::BuildSpeechPacket(samples);
    if (!TransportWrite(request)) {
        m_lastError = L"Write failed sending Speech packet";
        return {};
    }

    auto response = ReadOnePacket(200);
    if (response.status != Ambe3000::ParseStatus::Ok || response.type != Ambe3000::PacketType::Channel) {
        m_lastError = L"No valid Channel response from dongle (encode)";
        return {};
    }
    return Ambe3000::ExtractChannelBits(response);
}

std::vector<PcmSamples> DongleDevice::DecodeBatch(const std::vector<ByteBuffer>& packedAmbeBitsList, int bitCount) {
    std::vector<PcmSamples> results(packedAmbeBitsList.size());

    for (size_t chunkStart = 0; chunkStart < packedAmbeBitsList.size(); chunkStart += kMaxPipelineDepth) {
        size_t chunkEnd = std::min(chunkStart + kMaxPipelineDepth, packedAmbeBitsList.size());

        for (size_t i = chunkStart; i < chunkEnd; ++i) {
            ByteBuffer request = Ambe3000::BuildChannelPacket(packedAmbeBitsList[i], bitCount);
            if (!TransportWrite(request)) {
                m_lastError = L"Write failed sending Channel packet (pipelined batch)";
                return results; // abort rather than desync the stream
            }
        }

        for (size_t i = chunkStart; i < chunkEnd; ++i) {
            auto response = ReadOnePacket(200);
            if (response.status != Ambe3000::ParseStatus::Ok || response.type != Ambe3000::PacketType::Speech) {
                m_lastError = L"No valid Speech response from dongle (pipelined decode)";
                continue; // leave results[i] empty; subsequent reads still resync off m_readBuffer
            }
            results[i] = Ambe3000::ExtractSpeechSamples(response);
        }
    }
    return results;
}

std::vector<ByteBuffer> DongleDevice::EncodeBatch(const std::vector<PcmSamples>& samplesList) {
    std::vector<ByteBuffer> results(samplesList.size());

    for (size_t chunkStart = 0; chunkStart < samplesList.size(); chunkStart += kMaxPipelineDepth) {
        size_t chunkEnd = std::min(chunkStart + kMaxPipelineDepth, samplesList.size());

        for (size_t i = chunkStart; i < chunkEnd; ++i) {
            ByteBuffer request = Ambe3000::BuildSpeechPacket(samplesList[i]);
            if (!TransportWrite(request)) {
                m_lastError = L"Write failed sending Speech packet (pipelined batch)";
                return results;
            }
        }

        for (size_t i = chunkStart; i < chunkEnd; ++i) {
            auto response = ReadOnePacket(200);
            if (response.status != Ambe3000::ParseStatus::Ok || response.type != Ambe3000::PacketType::Channel) {
                m_lastError = L"No valid Channel response from dongle (pipelined encode)";
                continue;
            }
            results[i] = Ambe3000::ExtractChannelBits(response);
        }
    }
    return results;
}

} // namespace Bridge
