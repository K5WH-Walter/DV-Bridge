#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace Bridge {

// What every network client the engine drives besides D-Star, YSF and M17 has in
// common: link up/down, transmit begin/end and a line of status text.
//
// Everything is driven from the engine's tick thread except the frame callback,
// which a client may invoke from whichever thread it receives on.
class ILinkClient {
public:
    virtual ~ILinkClient() = default;

    // Where to link next (callsign / node / station / talkgroup); applied by the next Connect().
    virtual void SetTarget(const std::string& /*target*/) {}
    virtual bool Connect() = 0;
    virtual void Disconnect() = 0;
    virtual void Tick() = 0;
    virtual bool IsLinked() const = 0;

    // Transmitting toward the remote network: Begin, then one SendFrame per 20 ms, then End.
    virtual void BeginTransmit(const std::string& caller) = 0;
    virtual void EndTransmit() = 0;

    // One line of text for the status area ("connected to W1AW", "waiting for a station list"...).
    virtual std::wstring StatusText() const { return L""; }
};

// A network that carries plain 8 kHz speech (EchoLink, AllStar) rather than a
// DVSI/Codec 2 vocoder stream. The engine hands it 20 ms PCM frames (160
// samples) at a steady 50 per second and receives the same; the client does its
// own GSM / mu-law coding, packetising and keep-alives.
class IPcmLinkClient : public ILinkClient {
public:
    static constexpr int kSamplesPerFrame = 160;

    // `caller` is who is talking (callsign or node); `end` marks the last frame
    // of the transmission (the frame itself may be silence).
    using FrameCallback = std::function<void(const std::string& caller, const int16_t* pcm160, bool end)>;

    virtual void SetFrameCallback(FrameCallback callback) = 0;
    virtual void SendFrame(const int16_t* pcm160) = 0;
};

// A network that carries AMBE+2 voice (DMR). Frames are the 72-bit 3600x2450 channel
// frames the vocoder chip's YSF Mode 1 profile produces and consumes: 9 bytes every 20 ms.
class IAmbeLinkClient : public ILinkClient {
public:
    static constexpr int kFrameBytes = 9;

    // `caller` is who is talking (a DMR ID as digits); `end` marks the last frame of the
    // transmission (the frame itself may be silence).
    using FrameCallback = std::function<void(const std::string& caller, const uint8_t* ambe9, bool end)>;

    virtual void SetFrameCallback(FrameCallback callback) = 0;
    virtual void SendFrame(const uint8_t* ambe9) = 0;
};

} // namespace Bridge
