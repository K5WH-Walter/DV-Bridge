#include "YsfConvolution.h"

#include <algorithm>
#include <cassert>

#include "YsfBits.h"

namespace Bridge {
namespace Ysf {

namespace {

constexpr uint8_t kBranchTable1[] = {0, 0, 0, 0, 1, 1, 1, 1};
constexpr uint8_t kBranchTable2[] = {0, 1, 1, 0, 0, 1, 1, 0};

constexpr unsigned int kNumStatesD2 = 8;
constexpr unsigned int kNumStates = 16;
constexpr uint16_t kM = 2;
constexpr unsigned int kK = 5;

} // namespace

YsfConvolution::YsfConvolution()
    : m_metrics1(kNumStates, 0), m_metrics2(kNumStates, 0), m_decisions(180, 0) {}

void YsfConvolution::Start() {
    std::fill(m_metrics1.begin(), m_metrics1.end(), uint16_t{0});
    std::fill(m_metrics2.begin(), m_metrics2.end(), uint16_t{0});
    m_oldMetrics = m_metrics1.data();
    m_newMetrics = m_metrics2.data();
    m_dp = 0;
}

void YsfConvolution::Decode(uint8_t s0, uint8_t s1) {
    m_decisions[m_dp] = 0;

    for (uint8_t i = 0; i < kNumStatesD2; ++i) {
        uint8_t j = i * 2;

        uint16_t metric = static_cast<uint16_t>((kBranchTable1[i] ^ s0) + (kBranchTable2[i] ^ s1));

        uint16_t m0 = static_cast<uint16_t>(m_oldMetrics[i] + metric);
        uint16_t m1 = static_cast<uint16_t>(m_oldMetrics[i + kNumStatesD2] + (kM - metric));
        uint8_t decision0 = (m0 >= m1) ? 1 : 0;
        m_newMetrics[j + 0] = decision0 != 0 ? m1 : m0;

        m0 = static_cast<uint16_t>(m_oldMetrics[i] + (kM - metric));
        m1 = static_cast<uint16_t>(m_oldMetrics[i + kNumStatesD2] + metric);
        uint8_t decision1 = (m0 >= m1) ? 1 : 0;
        m_newMetrics[j + 1] = decision1 != 0 ? m1 : m0;

        m_decisions[m_dp] |= (uint64_t(decision1) << (j + 1)) | (uint64_t(decision0) << (j + 0));
    }

    ++m_dp;
    assert(m_dp <= 180);

    std::swap(m_oldMetrics, m_newMetrics);
}

void YsfConvolution::Chainback(uint8_t* out, unsigned int nBits) {
    uint32_t state = 0;

    while (nBits-- > 0) {
        --m_dp;

        uint32_t i = state >> (9 - kK);
        uint8_t bit = static_cast<uint8_t>(m_decisions[m_dp] >> i) & 1;
        state = static_cast<uint32_t>((bit << 7) | (state >> 1));

        WriteBit(out, nBits, bit != 0);
    }
}

void YsfConvolution::Encode(const uint8_t* in, uint8_t* out, unsigned int nBits) const {
    uint8_t d1 = 0, d2 = 0, d3 = 0, d4 = 0;
    uint32_t k = 0;
    for (unsigned int i = 0; i < nBits; ++i) {
        uint8_t d = ReadBit(in, i) ? 1 : 0;

        uint8_t g1 = (d + d3 + d4) & 1;
        uint8_t g2 = (d + d1 + d2 + d4) & 1;

        d4 = d3;
        d3 = d2;
        d2 = d1;
        d1 = d;

        WriteBit(out, k, g1 != 0);
        ++k;
        WriteBit(out, k, g2 != 0);
        ++k;
    }
}

} // namespace Ysf
} // namespace Bridge
