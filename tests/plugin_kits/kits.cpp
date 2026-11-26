// Real firmware, real plugin code: SysEx kit load, program recall, individual outputs, saved kit.
#include "PluginProcessor.cpp"
#include <cstdio>
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL: "); } else std::printf("ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } while (0)
static void pump() { juce::MessageManager::getInstance()->runDispatchLoopUntil(30); }
static int param(DrumStationProcessor& p, const juce::String& id) { return juce::roundToInt(p.apvts.getRawParameterValue(id)->load()); }
static void set(DrumStationProcessor& p, const juce::String& id, float v) { auto* q = p.apvts.getParameter(id); q->setValueNotifyingHost(q->convertTo0to1(v)); }
// rms per channel of the 8-channel output over `seconds`, with an optional note at the start
static std::array<double, 8> run(DrumStationProcessor& p, double seconds, int note = -1) {
    juce::AudioBuffer<float> audio(8, 512);
    std::array<double, 8> e{}; long n = 0;
    for (int b = 0; b < int(seconds * 44100 / 512); ++b) {
        juce::MidiBuffer midi; if (b == 0 && note >= 0) midi.addEvent(juce::MidiMessage::noteOn(1, note, uint8_t(120)), 0);
        p.processBlock(audio, midi);
        for (int c = 0; c < 8; ++c) for (int i = 0; i < 512; ++i) e[size_t(c)] += double(audio.getSample(c, i)) * audio.getSample(c, i);
        n += 512;
        if (b % 8 == 0) pump();
    }
    for (auto& x : e) x = std::sqrt(x / n);
    return e;
}
// mean per channel over `seconds` of silence: what a DC offset would leave
static std::array<double, 8> meanRun(DrumStationProcessor& p, double seconds) {
    juce::AudioBuffer<float> audio(8, 512);
    std::array<double, 8> m{}; long n = 0;
    for (int b = 0; b < int(seconds * 44100 / 512); ++b) {
        juce::MidiBuffer midi; p.processBlock(audio, midi);
        for (int c = 0; c < 8; ++c) for (int i = 0; i < 512; ++i) m[size_t(c)] += audio.getSample(c, i);
        n += 512;
        if (b % 8 == 0) pump();
    }
    for (auto& x : m) x /= double(n);
    return m;
}
static void show(const char* what, const std::array<double, 8>& e) {
    std::printf("      %-28s L %.4f R %.4f |", what, e[0], e[1]); for (int k = 2; k < 8; ++k) std::printf(" out%d %.4f", k - 1, e[size_t(k)]); std::printf("\n");
}
int main(int, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    auto p = std::make_unique<DrumStationProcessor>();
    p->prepareToPlay(44100, 512);
    run(*p, 2.0); pump(); run(*p, 0.1);
    CHECK(p->health() == DrumStationProcessor::Health::ready, "booted");
    {
        set(*p, "sleep_mode", 0.0f);
        auto m = meanRun(*p, 1.0);
        double worst = 0; for (auto x : m) worst = std::max(worst, std::abs(x));
        std::printf("      DC in silence: L %.6f R %.6f, worst of all outputs %.6f\n", m[0], m[1], worst);
        CHECK(worst < 1e-4, "no DC offset on any output (AC coupled like the hardware)");
        set(*p, "sleep_mode", 1.0f);
    }
    const int factoryTune = param(*p, "tr909_snare_tune");
    // program recall
    p->selectProgram(5);
    run(*p, 0.6); pump(); run(*p, 0.1);
    CHECK(p->program() == 5, "program 05 recalled");
    CHECK(param(*p, "tr808_bass_drum_tune") == 94, "808 BD tune follows program 05 (%d, firmware test said 94)", param(*p, "tr808_bass_drum_tune"));
    p->selectProgram(0);
    run(*p, 0.6); pump(); run(*p, 0.1);
    CHECK(param(*p, "tr909_snare_tune") == factoryTune, "program 00 again: 909 snare tune back to %d", factoryTune);
    // SysEx kit
    const auto problem = p->loadSysex(juce::File(argv[1]));
    CHECK(problem.isEmpty(), "SysEx accepted %s", problem.toRawUTF8());
    run(*p, 1.0); pump(); run(*p, 0.1);
    std::printf("      status: %s\n", p->statusText().toRawUTF8());
    CHECK(param(*p, "tr909_snare_tune") == 116 && param(*p, "tr909_snare_snappy") == 110 && param(*p, "tr909_snare_dist") == 15,
          "909 snare from the dump: tune %d snappy %d dist %d (116/110/15)", param(*p, "tr909_snare_tune"), param(*p, "tr909_snare_snappy"), param(*p, "tr909_snare_dist"));
    CHECK(param(*p, "tr909_bass_drum_out") == 1 && param(*p, "tr909_snare_out") == 1 && param(*p, "tr909_closed_hat_out") == 2 &&
          param(*p, "tr909_ride_out") == 2 && param(*p, "tr909_hand_clap_out") == 3 && param(*p, "tr909_low_tom_out") == 0,
          "outputs from the dump: BD/SD Out 1, hats/ride Out 2, clap Out 3, low tom Main");
    std::printf("      master volume %d\n", param(*p, "master_volume"));
    run(*p, 1.0);
    for (int vol : {100, 127}) {
        set(*p, "master_volume", float(vol)); run(*p, 0.3);
        auto bd = run(*p, 0.5, 36); show(("909 BD, volume " + std::to_string(vol)).c_str(), bd);
        CHECK(bd[2] > 0.01 && bd[0] < 1e-4, "909 BD on Out 1 only at master volume %d", vol);
        run(*p, 1.0);
    }
    auto tom = run(*p, 0.5, 41); show("909 low tom", tom);
    CHECK(tom[0] > 0.001 && tom[2] < 1e-4, "909 low tom in the stereo mix");
    run(*p, 1.0);
    auto clap = run(*p, 0.5, 39); show("909 clap", clap);
    CHECK(clap[4] > 0.001, "909 clap on Out 3");
    // routing a voice by hand
    set(*p, "tr909_low_tom_out", 6); run(*p, 0.1);
    auto tom6 = run(*p, 0.5, 41); show("909 low tom on Out 6", tom6);
    CHECK(tom6[7] > 0.001 && tom6[0] < 1e-4, "909 low tom moved to Out 6");
    // every individual output: the firmware's own Out n setting must arrive on plugin output n
    // and nowhere else (MAME's driver pairs the DACs the other way round for 1/2 and 5/6)
    for (int out = 1; out <= 6; ++out) {
        set(*p, "tr909_low_tom_out", float(out)); run(*p, 1.0);
        auto e = run(*p, 0.5, 41);
        show(("909 low tom on Out " + std::to_string(out)).c_str(), e);
        bool others = true;
        for (int c = 0; c < 8; ++c) if (c != out + 1 && e[size_t(c)] > 1e-4) others = false;
        CHECK(e[size_t(out + 1)] > 0.001 && others, "Out %d only on plugin output %d", out, out);
    }
    run(*p, 1.0);
    auto hat = run(*p, 0.3, 42); show("909 closed hat (dump: Out 2)", hat);
    CHECK(hat[3] > 0.001 && hat[2] < 1e-4 && hat[0] < 1e-4, "909 closed hat from the dump on Out 2, not Out 1");
    set(*p, "tr909_low_tom_out", 0); run(*p, 1.0);
    // user slots: save the loaded kit to 27, recall factory 00, then 27 again
    userProgramFile().deleteFile();
    CHECK(p->selectProgram(27).isNotEmpty(), "an empty user slot is refused");
    p->saveProgram(27); run(*p, 0.1); pump(); pump();
    CHECK(userProgramFile().existsAsFile() && p->program() == 27, "SAVE wrote %s, display shows 27", userProgramFile().getFullPathName().toRawUTF8());
    p->selectProgram(0); run(*p, 0.6); pump(); run(*p, 0.1);
    CHECK(param(*p, "tr909_snare_tune") == 64 && param(*p, "tr909_bass_drum_out") == 0, "program 00 recalled over the kit");
    p->selectProgram(27); run(*p, 0.6); pump(); run(*p, 0.1);
    CHECK(p->program() == 27 && param(*p, "tr909_snare_tune") == 116 && param(*p, "tr909_bass_drum_out") == 1, "user program 27 brings the kit back");
    // a second instance (another set) sees the same slot
    {
        auto other = std::make_unique<DrumStationProcessor>();
        other->prepareToPlay(44100, 512); run(*other, 2.0); pump(); run(*other, 0.1);
        other->selectProgram(27); run(*other, 0.6); pump(); run(*other, 0.1);
        CHECK(param(*other, "tr909_snare_snappy") == 110, "another instance recalls the same user program 27");
        // the host stands still: no processBlock, only the message loop
        other->selectProgram(3);
        for (int i = 0; i < 40; ++i) pump();
        CHECK(other->program() == 3, "a recall completes while the host calls no processBlock (program %d)", other->program());
        for (int i = 0; i < 40; ++i) pump();
        CHECK(param(*other, "tr808_bass_drum_tune") != 0 && other->statusText().startsWith("Ready"), "and the knobs follow (%s)", other->statusText().toRawUTF8());
    }
    // while the host plays: a hi-hat every 116 ms keeps the firmware's MIDI queue busy
    auto playing = [&](DrumStationProcessor& q, double seconds) {
        juce::AudioBuffer<float> audio(8, 512);
        for (int b = 0; b < int(seconds * 44100 / 512); ++b) {
            juce::MidiBuffer midi;
            if (b % 10 == 0) { midi.addEvent(juce::MidiMessage::noteOn(1, 42, uint8_t(90)), 0); midi.addEvent(juce::MidiMessage::noteOff(1, 42), 200); }
            q.processBlock(audio, midi);
            if (b % 8 == 0) pump();
        }
    };
    int recalled = 0;
    for (int number : {5, 1, 27, 12, 0, 27}) {
        p->selectProgram(number);
        playing(*p, 1.0);
        if (p->program() == number && p->statusText().startsWith("Ready")) ++recalled;
        else std::printf("      recall %d while playing: display %d, status %s\n", number, p->program(), p->statusText().toRawUTF8());
    }
    CHECK(recalled == 6, "six recalls in a row while notes keep coming (%d done)", recalled);
    CHECK(param(*p, "tr909_snare_tune") == 116, "and the last one, user program 27, is the kit");
    set(*p, "tr909_low_tom_tune", 10); playing(*p, 0.2);
    CHECK(p->statusText().startsWith("Ready"), "knobs still reach the firmware after them");
    // save, restore in a new instance
    juce::MemoryBlock state; p->getStateInformation(state);
    auto q = std::make_unique<DrumStationProcessor>();
    q->setStateInformation(state.getData(), int(state.getSize()));
    q->prepareToPlay(44100, 512);
    run(*q, 2.0); pump(); run(*q, 0.3);
    CHECK(param(*q, "tr909_snare_tune") == 116 && param(*q, "tr909_bass_drum_out") == 1, "restored set keeps the loaded kit");
    auto a = run(*p, 0.5, 38), b = run(*q, 0.5, 38);
    show("909 snare, original", a); show("909 snare, restored", b);
    CHECK(std::abs(a[2] - b[2]) < 0.02 * a[2] + 1e-6, "restored snare sounds the same on Out 1");
    std::printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
