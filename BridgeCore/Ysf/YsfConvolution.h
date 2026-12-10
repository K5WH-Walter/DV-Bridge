#pragma once

#include <cstdint>
#include <vector>

namespace Bridge {
namespace Ysf {

// K=5, rate-1/2 convolutional encoder / Viterbi decoder used to protect the
// YSF FICH. Direct port of G4KLX's YSFConvolution (YSFClients, GPLv2) - a
// fully self-contained algorithmic implementation (no vendor lookup tables),
// so it can be round-trip self-tested independent of live traffic.
class YsfConvolution {
public:
    YsfConvolution();

    void Start();
    void Decode(uint8_t s0, uint8_t s1);
    void Chainback(uint8_t* out, unsigned int nBits);

    void Encode(const uint8_t* in, uint8_t* out, unsigned int nBits) const;

private:
    std::vector<uint16_t> m_metrics1;
    std::vector<uint16_t> m_metrics2;
    uint16_t* m_oldMetrics = nullptr;
    uint16_t* m_newMetrics = nullptr;
    std::vector<uint64_t> m_decisions;
    size_t m_dp = 0;
};

} // namespace Ysf
} // namespace Bridge
