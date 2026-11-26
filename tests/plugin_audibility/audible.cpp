// Part of tests/plugin_audibility, see CMakeLists.txt there.
// Every plugin control against the real firmware: does turning it change the sound?
// For each voice the hit is rendered twice at factory settings (noise floor: snares and hats
// never sound the same twice), then once per control with the knob at the other end.
#include "PluginProcessor.cpp"
#include <cmath>
#include <cstdio>

static constexpr double rate = 44100.0;
static constexpr int block = 441;

using Take = std::vector<float>;  // interleaved stereo

static void process(DrumStationProcessor& p, int samples, Take* out = nullptr, int note = -1) {
    juce::AudioBuffer<float> audio(2, block);
    for (int done = 0; done < samples; done += block) {
        juce::MidiBuffer midi;
        if (note >= 0 && done == 0) midi.addEvent(juce::MidiMessage::noteOn(1, note, uint8_t(110)), 0);
        p.processBlock(audio, midi);
        if (out) for (int i = 0; i < block; ++i) { out->push_back(audio.getSample(0, i)); out->push_back(audio.getSample(1, i)); }
    }
}

static void set(DrumStationProcessor& p, const char* id, int value) {
    auto* parameter = p.apvts.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(float(value)));
}
static int get(DrumStationProcessor& p, const char* id) { return juce::roundToInt(p.apvts.getRawParameterValue(id)->load()); }

static Take hit(DrumStationProcessor& p, int note) {
    process(p, int(rate * 1.2));   // let everything die away and the settings arrive
    Take take;
    process(p, int(rate * 0.5), &take, note);
    return take;
}

static juce::String dumpDir;
static void dump(const juce::String& name, const Take& t) {
    juce::File f(dumpDir + "/" + name + ".f32");
    f.deleteFile();
    f.appendData(t.data(), t.size() * sizeof(float));
}
static juce::String slug(const char* s) { return juce::String(s).toLowerCase().replaceCharacter(' ', '_'); }

static double rms(const Take& t) { double s = 0; for (float v : t) s += v * double(v); return std::sqrt(s / t.size()); }
static double difference(const Take& a, const Take& b) {
    double s = 0; for (size_t i = 0; i < a.size(); ++i) { const double d = a[i] - b[i]; s += d * d; }
    return std::sqrt(s / a.size());
}
// Left/right balance, for pan.
static double balance(const Take& t) { double l = 0, r = 0; for (size_t i = 0; i < t.size(); i += 2) { l += t[i] * double(t[i]); r += t[i + 1] * double(t[i + 1]); } return (r - l) / (r + l + 1e-12); }

int main() {
    juce::ScopedJuceInitialiser_GUI gui;
    dumpDir = juce::String(getenv("DUMP_DIR"));
    juce::File(dumpDir).createDirectory();
    DrumStationProcessor p;
    p.prepareToPlay(rate, block);
    process(p, int(rate * 1.7));
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    process(p, block);
    if (p.health() != DrumStationProcessor::Health::ready) { std::printf("not ready: %s\n", p.statusText().toRawUTF8()); return 1; }
    const int gm = p.gmKit();
    int silent = 0, weak = 0, ok = 0;
    for (const auto& voice : voices) {
        const int note = noteFor(voice, gm);
        const Take a = hit(p, note), a2 = hit(p, note), a3 = hit(p, note);
        const juce::String stem = juce::String(voice.kit) + "_" + slug(voice.title);
        dump(stem + "__base0", a); dump(stem + "__base1", a2); dump(stem + "__base2", a3);
        const double level = rms(a), floor = difference(a, a2);
        std::printf("%s %-10s note %2d  rms %.4f  noise floor %.4f%s\n", voice.kit == 909 ? "909" : "808", voice.title, note,
                    level, floor, level < 1e-4 ? "  <-- SILENT" : "");
        if (level < 1e-4) { ++silent; continue; }
        for (int i = 0; i < voice.controlCount; ++i) {
            const auto& c = controls[size_t(voice.firstControl + i)];
            const int base = get(p, c.id);
            const int test = base > c.maximum / 2 ? 0 : c.maximum;
            set(p, c.id, test);
            const Take b = hit(p, note);
            set(p, c.id, base);
            dump(stem + "__" + slug(c.label) + "__" + juce::String(base) + "_" + juce::String(test), b);
            const double change = difference(a, b);
            const double score = change / std::max(floor, level * 0.01);
            std::string extra;
            if (c.route == Route::pan) {
                char buf[64]; std::snprintf(buf, sizeof buf, "  balance %+.2f -> %+.2f", balance(a), balance(b)); extra = buf;
            }
            const bool audible = score > 2.0 || (c.route == Route::pan && std::abs(balance(a) - balance(b)) > 0.2);
            (audible ? ok : weak) += 1;
            std::printf("    %-11s %3d -> %3d  change %.4f  (%5.1f x floor)%s%s\n", c.label, base, test, change, score, extra.c_str(),
                        audible ? "" : "  <-- NO CLEAR CHANGE");
        }
    }
    // Master volume, on the 909 kick.
    const Voice& kick = voices[16];
    const Take a = hit(p, noteFor(kick, gm));
    const int base = get(p, "master_volume");
    set(p, "master_volume", base > 63 ? 10 : 127);
    const Take b = hit(p, noteFor(kick, gm));
    set(p, "master_volume", base);
    std::printf("master volume %d -> %d: rms %.4f -> %.4f\n", base, base > 63 ? 10 : 127, rms(a), rms(b));
    std::printf("controls with a clear change: %d, without: %d, silent voices: %d\n", ok, weak, silent);
}
