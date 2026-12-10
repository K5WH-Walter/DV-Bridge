#pragma once

#include <cstdint>
#include <vector>

struct CODEC2;

namespace Bridge {

// Software Codec 2 (3200 bit/s) encoder + decoder, the voice codec M17 uses.
// One 20 ms frame = 160 PCM samples (8 kHz, signed 16-bit) <-> 8 bytes. The
// encoder and decoder keep independent state, so one instance serves one
// direction of one call; use a separate instance per concurrent stream.
class Codec2Vocoder {
public:
    static constexpr int kSamplesPerFrame = 160;
    static constexpr int kBytesPerFrame = 8;

    Codec2Vocoder();
    ~Codec2Vocoder();
    Codec2Vocoder(const Codec2Vocoder&) = delete;
    Codec2Vocoder& operator=(const Codec2Vocoder&) = delete;

    bool IsValid() const { return m_encoder != nullptr && m_decoder != nullptr; }

    // pcm: exactly kSamplesPerFrame samples; out: kBytesPerFrame bytes.
    bool Encode(const int16_t* pcm, uint8_t* out);
    // in: kBytesPerFrame bytes; pcm: room for kSamplesPerFrame samples.
    bool Decode(const uint8_t* in, int16_t* pcm);

    // Forget all history (call at the start of a new transmission).
    void Reset();

private:
    CODEC2* m_encoder = nullptr;
    CODEC2* m_decoder = nullptr;
};

} // namespace Bridge
