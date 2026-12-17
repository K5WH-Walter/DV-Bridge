#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace Bridge {

// A network that carries plain 8 kHz speech (EchoLink, AllStar) rather than a
// DVSI/Codec 2 vocoder stream. The engine hands it 20 ms PCM frames (160
// samples) at a steady 50 per second and receives the same; the client does its
// own GSM / mu-law coding, packetising and keep-alives.
//
// Everything is driven from the engine's tick thread except the frame callback,
// which a client may invoke from whichever thread it receives on.
class IPcmLinkClient {
public:
    static constexpr int kSamplesPerFrame = 160;

    // `caller` is who is talking (callsign or node); `end` marks the last frame
    // of the transmission (the frame itself may be silence).
    using FrameCallback = std::function<void(const std::string& caller, const int16_t* pcm160, bool end)>;

    virtual ~IPcmLinkClient() = default;

    virtual void SetFrameCallback(FrameCallback callback) = 0;
    // Where to link next (callsign / node / station); applied by the next Connect().
    virtual void SetTarget(const std::string& /*target*/) {}
    virtual bool Connect() = 0;
    virtual void Disconnect() = 0;
    virtual void Tick() = 0;
    virtual bool IsLinked() const = 0;

    // Transmitting toward the remote network: Begin, then one SendFrame per 20 ms, then End.
    virtual void BeginTransmit(const std::string& caller) = 0;
    virtual void SendFrame(const int16_t* pcm160) = 0;
    virtual void EndTransmit() = 0;

    // One line of text for the status area ("connected to W1AW", "waiting for a station list"...).
    virtual std::wstring StatusText() const { return L""; }
};

} // namespace Bridge
