// Test double for src/core/board.h: the same interface the plugin uses, recording what it is sent.
#pragma once
#include "adsp2181_core.h"
#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>
template<typename T, size_t Capacity> struct Ring {
    static constexpr size_t capacity = Capacity;
    size_t size() const { return 0; }  // the fake firmware consumes every byte at once
};
struct Board {
    std::unique_ptr<adsp2181_t, decltype(&adsp2181_destroy)> dsp{adsp2181_create(), adsp2181_destroy};
    Ring<uint8_t, 1u << 16> live_midi;
    std::array<int16_t, 6> live_outs{};
    uint64_t live_midi_delivered = 0;
    std::array<uint8_t, 65536> ram{};
    bool experimental = false, sport_log = true, diagnostics = true;
    std::vector<uint8_t> received;  // every byte queued for the firmware's UART
    bool throwNext = false;
    uint64_t frames = 0;
    static inline Board* last = nullptr;
    Board(std::vector<uint8_t> u15, std::vector<uint8_t> u28) {
        if (u15.size() != 32768 || u28.size() != 524288) throw std::runtime_error("Wrong ROM size");
        last = this;
        // A recognisable "factory program": every byte of the program image differs.
        for (unsigned a = 0x100; a < 0x188; ++a) ram[a] = uint8_t(a * 37 + 11);
        ram[0x92] = 100;  // master volume
        ram[0x18b] = 0;
    }
    void set_synthetic_eeprom(unsigned) {}
    void set_diagnostics(bool on) { diagnostics = on; }
    bool enqueue_midi(uint8_t value) { received.push_back(value); return true; }
    std::array<int16_t, 2> firmware_frame() {
        if (throwNext) throw std::runtime_error("unmodelled opcode");
        ++frames;
        return {int16_t((int(frames % 64) - 32) * 100), int16_t(-(int(frames % 64) - 32) * 100)};  // zero mean: the outputs have a DC blocker
    }
};
