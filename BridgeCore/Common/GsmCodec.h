#pragma once

#include <cstddef>
#include <cstdint>

namespace Bridge {

// GSM 06.10 full-rate speech (the codec EchoLink uses on the air): 160 samples
// of 8 kHz 16-bit PCM <-> one 33-byte frame (13 kbit/s). Wraps the TU-Berlin
// libgsm in ThirdParty/gsm. One instance holds the codec state of a single
// audio stream, so use one for encoding and a separate one for decoding.
class GsmCodec {
public:
    static constexpr size_t kSamplesPerFrame = 160;
    static constexpr size_t kFrameBytes = 33;

    GsmCodec();
    ~GsmCodec();
    GsmCodec(const GsmCodec&) = delete;
    GsmCodec& operator=(const GsmCodec&) = delete;

    bool Ok() const { return m_state != nullptr; }
    void Reset(); // forget history (call at the start of a transmission)

    void Encode(const int16_t* pcm160, uint8_t* frame33);
    // Returns false if the frame is malformed; `pcm160` is then silence.
    bool Decode(const uint8_t* frame33, int16_t* pcm160);

private:
    void* m_state = nullptr;
};

} // namespace Bridge
