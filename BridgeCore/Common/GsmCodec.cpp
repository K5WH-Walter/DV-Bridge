#include "GsmCodec.h"

#include <cstring>

extern "C" {
#include "../ThirdParty/gsm/gsm.h"
}

namespace Bridge {

GsmCodec::GsmCodec() { m_state = gsm_create(); }

GsmCodec::~GsmCodec() {
    if (m_state) gsm_destroy(static_cast<gsm>(m_state));
}

void GsmCodec::Reset() {
    if (m_state) gsm_destroy(static_cast<gsm>(m_state));
    m_state = gsm_create();
}

void GsmCodec::Encode(const int16_t* pcm160, uint8_t* frame33) {
    if (!m_state) {
        std::memset(frame33, 0, kFrameBytes);
        return;
    }
    gsm_signal samples[kSamplesPerFrame];
    for (size_t i = 0; i < kSamplesPerFrame; ++i) samples[i] = pcm160[i];
    gsm_encode(static_cast<gsm>(m_state), samples, frame33);
}

bool GsmCodec::Decode(const uint8_t* frame33, int16_t* pcm160) {
    gsm_signal samples[kSamplesPerFrame];
    if (!m_state || gsm_decode(static_cast<gsm>(m_state), const_cast<gsm_byte*>(frame33), samples) != 0) {
        std::memset(pcm160, 0, kSamplesPerFrame * sizeof(int16_t));
        return false;
    }
    for (size_t i = 0; i < kSamplesPerFrame; ++i) pcm160[i] = samples[i];
    return true;
}

} // namespace Bridge
