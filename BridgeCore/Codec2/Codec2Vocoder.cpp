#include "Codec2Vocoder.h"

extern "C" {
#include "codec2.h"
}

namespace Bridge {

Codec2Vocoder::Codec2Vocoder() {
    m_encoder = codec2_create(CODEC2_MODE_3200);
    m_decoder = codec2_create(CODEC2_MODE_3200);
}

Codec2Vocoder::~Codec2Vocoder() {
    if (m_encoder) codec2_destroy(m_encoder);
    if (m_decoder) codec2_destroy(m_decoder);
}

void Codec2Vocoder::Reset() {
    if (m_encoder) codec2_destroy(m_encoder);
    if (m_decoder) codec2_destroy(m_decoder);
    m_encoder = codec2_create(CODEC2_MODE_3200);
    m_decoder = codec2_create(CODEC2_MODE_3200);
}

bool Codec2Vocoder::Encode(const int16_t* pcm, uint8_t* out) {
    if (!m_encoder) return false;
    // codec2_encode takes a non-const sample buffer but does not modify it.
    codec2_encode(m_encoder, out, const_cast<short*>(pcm));
    return true;
}

bool Codec2Vocoder::Decode(const uint8_t* in, int16_t* pcm) {
    if (!m_decoder) return false;
    codec2_decode(m_decoder, pcm, in);
    return true;
}

} // namespace Bridge
