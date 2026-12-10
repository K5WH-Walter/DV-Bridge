#pragma once

#include <cstdint>
#include <vector>

namespace Bridge {

using Byte = uint8_t;
using ByteBuffer = std::vector<Byte>;

// 8 kHz, 16-bit signed, mono PCM samples for one 20ms vocoder frame (160 samples).
using PcmSamples = std::vector<int16_t>;

enum class VocoderProfile {
    DStar,      // AMBE+2 3600 bps, 2400 bps vocoder / 1200 bps FEC (DVSI "3600x2400")
    YsfVdMode1, // AMBE+2 3600 bps, 2450 bps vocoder / 1150 bps FEC (DVSI "3600x2450", DMR/dPMR/YSF V/D type 1)
    YsfVdMode2, // AMBE+2 2450 bps, no vocoder-internal FEC (DVSI "2450") - YSF V/D type 2; the network layer
                // adds its own external repetition-FEC on top, handled separately in the YSF payload layer.
};

} // namespace Bridge
