// Test harness: the real plugin code (PluginProcessor.cpp) against a recording fake board.
// Checks the routing of every control into the firmware, state save/restore, MIDI handling,
// audition, fault handling, and renders the editor to a PNG.
#include "PluginProcessor.cpp"
#include <cstdio>
#include <map>

static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static constexpr double rate = 48000.0;
static constexpr int block = 512;

static void pump() { juce::MessageManager::getInstance()->runDispatchLoopUntil(30); }

static float run(DrumStationProcessor& p, double seconds, juce::MidiBuffer first = {}) {
    juce::AudioBuffer<float> audio(2, block);
    float peak = 0;
    const int blocks = int(seconds * rate / block) + 1;
    for (int i = 0; i < blocks; ++i) {
        juce::MidiBuffer midi;
        if (i == 0) midi = first;
        p.processBlock(audio, midi);
        peak = std::max(peak, audio.getMagnitude(0, block));
    }
    return peak;
}

static int firmwareValue(const Board& b, const Control& c) {
    const uint8_t byte = b.ram[c.address];
    switch (c.route) {
        case Route::distortion: return byte >> 4;
        case Route::pan: return std::min(8, byte & 0x0f);
        case Route::frontCut: return std::min(99, byte & 0x7f);
        default: return byte & 0x7f;
    }
}

static int param(DrumStationProcessor& p, const char* id) { return juce::roundToInt(p.apvts.getRawParameterValue(id)->load()); }
static int param(DrumStationProcessor& p, const juce::String& id) { return param(p, id.toRawUTF8()); }

// What a voice's pan nibble should be for its Pan and Output parameters (OUT1..6 = 9..14).
static int panNibble(DrumStationProcessor& p, const Control& c) {
    const int out = param(p, outputId(c));
    return out > 0 ? 8 + out : param(p, c.id);
}

static void set(DrumStationProcessor& p, const char* id, int value) {
    auto* parameter = p.apvts.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(float(value)));
}

static bool contains(const std::vector<uint8_t>& bytes, std::initializer_list<uint8_t> seq) {
    const std::vector<uint8_t> s(seq);
    return std::search(bytes.begin(), bytes.end(), s.begin(), s.end()) != bytes.end();
}

static const Control& control(const char* id) {
    for (const auto& c : controls) if (juce::String(c.id) == id) return c;
    throw std::runtime_error(std::string("no control ") + id);
}

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    const auto roms = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ds-roms");
    roms.createDirectory();
    roms.getChildFile("v1.2.u15").replaceWithData(std::vector<char>(32768).data(), 32768);
    roms.getChildFile("v1.2.u28").replaceWithData(std::vector<char>(524288).data(), 524288);
    setenv("DRUMSTATION_ROM_DIR", roms.getFullPathName().toRawUTF8(), 1);

    // --- New instance: boot, then adopt the firmware's factory values -----------------------
    auto p = std::make_unique<DrumStationProcessor>();
    Board* b = Board::last;
    CHECK(b != nullptr, "board created from the ROM directory");
    CHECK(!b->diagnostics, "diagnostic counters switched off when the board offers the switch");
    CHECK(fake_coverage_on == 0, "DSP coverage counting switched off");
    p->prepareToPlay(rate, block);
    run(*p, 1.0);
    CHECK(p->health() == DrumStationProcessor::Health::booting, "still booting after 1.0 s");
    CHECK(b->received.empty(), "nothing sent to the firmware while it boots (%zu bytes)", b->received.size());
    run(*p, 0.6);
    CHECK(p->health() == DrumStationProcessor::Health::ready, "ready after 1.6 s");
    CHECK(b->ram[0x18b] == 1, "GM map set to the 909 default");
    pump();
    run(*p, 0.05);
    int mismatched = 0;
    for (const auto& c : controls) {
        int expected = firmwareValue(*b, c), expectedOut = 0;
        if (c.route == Route::pan) {
            const int nibble = b->ram[c.address] & 0x0f;
            if (nibble >= 9 && nibble <= 14) { expectedOut = nibble - 8; expected = 4; }  // pan keeps its default
            if (param(*p, outputId(c)) != expectedOut) ++mismatched;
        }
        if (param(*p, c.id) != expected) {
            if (++mismatched <= 5) std::printf("  adopt mismatch %s: param %d firmware %d\n", c.id, param(*p, c.id), expected);
        }
    }
    CHECK(mismatched == 0, "all %zu parameters show the firmware's factory values (%d differ)", controls.size(), mismatched);
    CHECK(b->received.empty(), "adopting the factory values sends nothing back (%zu bytes)", b->received.size());

    // --- Individual outputs ----------------------------------------------------------------------
    CHECK(p->getBusCount(false) == 7, "stereo mix plus six mono outputs (%d buses)", p->getBusCount(false));
    set(*p, "tr909_bass_drum_out", 0);
    set(*p, "tr909_bass_drum_pan", 3);
    run(*p, 0.02);
    CHECK((b->ram[0x105] & 0x0f) == 3, "909 BD on Main: the nibble is its pan");
    set(*p, "tr909_bass_drum_out", 2);
    run(*p, 0.02);
    CHECK((b->ram[0x105] & 0x0f) == 10, "909 BD on Out 2: nibble 10 (%d)", b->ram[0x105] & 0x0f);
    set(*p, "tr909_bass_drum_out", 0);
    run(*p, 0.02);
    CHECK((b->ram[0x105] & 0x0f) == 3, "back on Main: its pan returns");
    for (const auto& c : controls) if (c.route == Route::pan) set(*p, outputId(c).toRawUTF8(), 0);
    run(*p, 0.02);
    b->received.clear();

    // --- Every kind of control reaches the right place ---------------------------------------
    std::map<std::string, std::vector<uint8_t>> before;
    auto ram = [&](unsigned a) { return b->ram[a]; };
    const uint8_t level909Bit7 = ram(0x101) & 0x80, cut909Bit7 = ram(0x104) & 0x80;
    set(*p, "tr909_bass_drum_tune", 100);
    set(*p, "tr909_bass_drum_level", 33);
    set(*p, "tr909_bass_drum_front_cut", 50);
    set(*p, "tr909_bass_drum_dist", 9);
    set(*p, "tr909_bass_drum_pan", 2);
    set(*p, "master_volume", 77);
    set(*p, "tr808_cowbell_tune", 5);
    run(*p, 0.02);
    CHECK(contains(b->received, {0xbe, 76, 100}), "909 BD tune -> CC 76 on channel 15");
    CHECK(contains(b->received, {0xbe, 7, 77}), "master volume -> CC 7");
    CHECK(contains(b->received, {0xbe, 53, 5}), "808 cowbell tune -> CC 53");
    CHECK((ram(0x101) & 0x7f) == 33 && (ram(0x101) & 0x80) == level909Bit7, "909 BD level -> byte 0x101, velocity bit kept");
    CHECK((ram(0x104) & 0x7f) == 50 && (ram(0x104) & 0x80) == cut909Bit7, "909 BD front cut -> byte 0x104, note-off bit kept");
    CHECK((ram(0x105) >> 4) == 9 && (ram(0x105) & 0x0f) == 2, "909 BD distortion and pan share byte 0x105 (%02x)", ram(0x105));
    const auto sent = b->received.size();
    run(*p, 0.05);
    CHECK(b->received.size() == sent, "unchanged parameters are not sent again");

    // Every controller-routed control sends its own CC number exactly.
    b->received.clear();
    int ccMissing = 0;
    for (const auto& c : controls)
        if (c.route == Route::controller) {
            const int v = (param(*p, c.id) + 1) % 128;
            set(*p, c.id, v);
            run(*p, 0.011);
            if (!contains(b->received, {0xbe, c.cc, uint8_t(v)})) ++ccMissing;
        }
    CHECK(ccMissing == 0, "every controller knob sends its CC (%d missing)", ccMissing);
    int byteWrong = 0;
    for (const auto& c : controls)
        if (c.route != Route::controller) {
            const int v = c.maximum - firmwareValue(*b, c) > 0 ? firmwareValue(*b, c) + 1 : 0;
            set(*p, c.id, v);
            run(*p, 0.011);
            if (firmwareValue(*b, c) != v) { ++byteWrong; std::printf("  %s wrote %d, firmware has %d\n", c.id, v, firmwareValue(*b, c)); }
        }
    CHECK(byteWrong == 0, "every level, cut, pan and distortion knob lands in its byte (%d wrong)", byteWrong);

    // --- GM map, notes, audition ---------------------------------------------------------------
    set(*p, "gm_map", 0); run(*p, 0.011);
    CHECK(b->ram[0x18b] == 0, "GM map to 808");
    set(*p, "gm_map", 1); run(*p, 0.011);
    CHECK(b->ram[0x18b] == 1, "GM map back to 909");
    b->received.clear();
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 38, uint8_t(90)), 10);
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 76, 3), 20);
    midi.addEvent(juce::MidiMessage::noteOff(3, 38, uint8_t(0)), 30);
    run(*p, 0.011, midi);
    CHECK(b->received == std::vector<uint8_t>({0x9e, 38, 90, 0x8e, 38, 0}),
          "notes from any channel go to channel 15, host controllers are dropped (%zu bytes)", b->received.size());
    b->received.clear();
    p->audition(36);
    run(*p, 0.011);
    CHECK(b->received == std::vector<uint8_t>({0x9e, 36, 110}), "HIT plays note 36 at velocity 110");
    run(*p, 0.2);
    CHECK(contains(b->received, {0x8e, 36, 0}), "HIT releases the note");

    // --- Output boost and resampling -------------------------------------------------------------
    set(*p, "output_boost", 16);
    run(*p, 0.2);  // let the old boost and the 5 Hz DC blocker settle
    const float unity = run(*p, 0.1);
    set(*p, "output_boost", 64);
    run(*p, 0.2);
    const float boosted = run(*p, 0.1);
    CHECK(unity > 0.05f && std::abs(boosted / unity - 4.0f) < 0.05f, "boost 64 is four times unity (%.3f / %.3f)", boosted, unity);

    // --- Save and restore --------------------------------------------------------------------------
    set(*p, "tr909_snare_out", 4);
    run(*p, 0.02);
    juce::MemoryBlock state;
    p->getStateInformation(state);
    std::map<std::string, int> saved;
    for (const auto& c : controls) saved[c.id] = c.route == Route::pan ? panNibble(*p, c) : param(*p, c.id);
    saved["gm_map"] = param(*p, "gm_map");
    auto q = std::make_unique<DrumStationProcessor>();
    Board* qb = Board::last;
    q->setStateInformation(state.getData(), int(state.getSize()));
    q->prepareToPlay(rate, block);
    run(*q, 1.7);
    pump();
    run(*q, 0.05);
    int restoredWrong = 0, firmwareWrong = 0;
    for (const auto& c : controls) {
        if ((c.route == Route::pan ? panNibble(*q, c) : param(*q, c.id)) != saved[c.id]) {
            ++restoredWrong;
            std::printf("  restored %s: %d, saved %d\n", c.id, c.route == Route::pan ? panNibble(*q, c) : param(*q, c.id), saved[c.id]);
        }
        if (c.route == Route::controller) { if (!contains(qb->received, {0xbe, c.cc, uint8_t(saved[c.id])})) ++firmwareWrong; }
        else if (c.route == Route::pan) { if ((qb->ram[c.address] & 0x0f) != saved[c.id]) ++firmwareWrong; }
        else if (firmwareValue(*qb, c) != saved[c.id]) ++firmwareWrong;
    }
    CHECK(restoredWrong == 0, "a restored set keeps its saved values, not the factory ones (%d differ)", restoredWrong);
    CHECK(firmwareWrong == 0, "a restored set sends every saved value to the firmware (%d missing)", firmwareWrong);
    CHECK(qb->ram[0x18b] == uint8_t(saved["gm_map"]), "restored GM map reaches the firmware");

    // --- Editor ---------------------------------------------------------------------------------------
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor(p->createEditor());
        editor->setSize(1680, 945);
        pump();
        const auto snapshot = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
        const juce::File out(argc > 1 ? argv[1] : "editor.png");
        out.deleteFile();
        juce::FileOutputStream stream(out);
        CHECK(stream.openedOk() && juce::PNGImageFormat().writeImageToStream(snapshot, stream), "editor rendered to %s", out.getFullPathName().toRawUTF8());
        editor->setSize(840, 472);
        pump();
        CHECK(editor->getWidth() == 840, "editor scales down");
    }

    // --- A fault in the emulator silences the plugin and leaves the host running -------------
    b->throwNext = true;
    const float afterFault = run(*p, 0.05);
    CHECK(p->health() == DrumStationProcessor::Health::fault && afterFault == 0.0f, "an emulator error goes silent");
    CHECK(p->statusText().contains("error"), "status reports the error");

    // --- Missing ROMs -----------------------------------------------------------------------------------
    setenv("DRUMSTATION_ROM_DIR", "/nonexistent", 1);
    auto none = std::make_unique<DrumStationProcessor>();
    none->prepareToPlay(rate, block);
    CHECK(run(*none, 0.05) == 0.0f && none->health() == DrumStationProcessor::Health::noRoms, "no ROMs: silent, says so");

    std::printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
