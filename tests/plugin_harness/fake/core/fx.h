// Test double for src/core/fx.h: OutputStage with its effects idle, which is the path the plugin
// uses (it never turns the master compressor or reverb on). Scaling copied from the original.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
struct OutputStage {
    uint8_t output_gain=64; // Post-DSP boost: 16 is unity and 127 is almost +18 dB.
    void set_output_gain(uint8_t value) { output_gain=value; }
    std::array<int16_t,2> process(std::array<int16_t,2> firmware) {
        auto scale=[this](int16_t sample) {
            int value=int(sample)*int(output_gain)/16;
            return int16_t(std::clamp(value,-32768,32767));
        };
        return {scale(firmware[0]), scale(firmware[1])};
    }
};
