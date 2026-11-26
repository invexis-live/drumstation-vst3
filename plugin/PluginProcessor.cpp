// SPDX-License-Identifier: GPL-3.0-or-later
// DrumStation plugin: every voice of the TR-808 and TR-909 kits with its original controls.
//
// The firmware and the emulated chips run exactly as in the standalone engine. This
// file only adds what a DAW needs on top: automatable parameters, a saved state,
// and the routing of those parameters into the firmware the same way the Linux
// panel does it (tools/gui.py, src/core/panel.h):
//   Tune, Decay, ...  MIDI controllers on the firmware's receive channel
//   Level             low seven bits of the voice's program byte (no MIDI controller exists)
//   Distortion        high nibble of the voice's Pan byte (a Utility-mode field)
// The controller numbers and program addresses come from VoiceTable.h, which
// tools/gen_voice_table.py generates from the tables in tools/gui.py.
// Notes go to the firmware as they are (channel rewritten); host controllers are dropped.
#include <juce_audio_utils/juce_audio_utils.h>
#include "core/board.h"
#include "core/fx.h"
#include "VoiceTable.h"
#include <BinaryData.h>  // plugin/assets/*.png, from juce_add_binary_data in CMakeLists.txt
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#ifndef JucePlugin_VersionString
#define JucePlugin_VersionString "dev"  // test builds outside juce_add_plugin
#endif

namespace {

constexpr unsigned firmwareChannel = 15;   // MIDI receive channel set in the synthetic EEPROM
constexpr unsigned gmMapAddress = 0x18b;   // General MIDI map kit: 0 = 808, 1 = 909
constexpr int bootFrames = 66150;          // 1.5 s of emulated time before the firmware is trusted
constexpr const char* gmMapId = "gm_map";
constexpr const char* boostId = "output_boost";
constexpr const char* sleepId = "sleep_mode";
constexpr int sleepFrames = 2 * 44100;     // this long without sound or MIDI, and the emulation pauses
constexpr int individualOutputs = 6;        // OUT1..OUT6 on the hardware, pan settings 9..14
constexpr int factoryPrograms = 25;         // 00..24 in ROM, read only
constexpr int allPrograms = 40;             // 25..39 are the user slots in the EEPROM
constexpr unsigned kitFirst = 0x100, kitLast = 0x181;  // the program edit buffer a SysEx dump fills
// A user slot as the firmware stores it: 0x88 bytes per program from EEPROM B000 (slot 25)
// on, a copy of the edit buffer 0100..0187 (found by saving through the emulated panel).
constexpr unsigned eepromBase = 0xb000, slotBytes = 0x88;
constexpr int userSlots = allPrograms - factoryPrograms;
constexpr int kitBytes = int(kitLast - kitFirst + 1);
constexpr int settleFrames = 44100 * 3 / 10;  // after a program change or dump, before the knobs follow
const juce::StringArray outputChoices{"Main", "Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6"};

juce::String outputId(const Control& pan) { return juce::String(pan.id).replace("_pan", "_out"); }
juce::String outputName(const Control& pan) { return juce::String(pan.name).replace(" Pan", " Output"); }

std::vector<uint8_t> readRom(const juce::File& file) {
    std::ifstream input(file.getFullPathName().toStdString(), std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

juce::File romDirectory() {
    if (const auto* env = std::getenv("DRUMSTATION_ROM_DIR")) return juce::File(env);
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("DrumStation").getChildFile("roms");
}

// The user programs 25..39, shared by every instance on this computer like the EEPROM in the
// device: next to the ROM folder, 15 slots of 0x88 bytes. A slot of all 0xFF is empty.
juce::File userProgramFile() { return romDirectory().getParentDirectory().getChildFile("user_programs.bin"); }

std::vector<uint8_t> readUserPrograms() {
    std::vector<uint8_t> data(size_t(userSlots) * slotBytes, 0xff);
    juce::MemoryBlock block;
    if (userProgramFile().loadFileAsData(block))
        std::copy_n(static_cast<const uint8_t*>(block.getData()), std::min(block.getSize(), data.size()), data.begin());
    return data;
}

bool slotIsEmpty(const std::vector<uint8_t>& data, int program) {
    const auto first = data.begin() + (program - factoryPrograms) * int(slotBytes);
    return std::all_of(first, first + slotBytes, [](uint8_t x) { return x == 0xff; }) ||
           std::all_of(first, first + slotBytes, [](uint8_t x) { return x == 0x00; });
}

juce::AudioProcessorValueTreeState::ParameterLayout createLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    // Which kit answers the General MIDI drum notes; the other kit's shared voices get the
    // low notes instead (see VoiceTable.h). Starts on the 909.
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{gmMapId, 1}, "GM Map Kit", juce::StringArray{"TR-808", "TR-909"}, 1));
    // The emulator's post-DSP gain (src/core/fx.h): 16 is unity, 64 (+12 dB) is the engine's default.
    layout.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{boostId, 1}, "Output Boost", 0, 127, 64));
    for (const auto& control : controls)
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{control.id, 1}, control.name, 0, control.maximum, control.maximum / 2));
    // Pause the emulation after two seconds of silence without MIDI; the next note wakes it in
    // the same block. Saved with the set; on for new instances and for sets saved before it existed.
    layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{sleepId, 1}, "Sleep When Idle", true));
    // Where each voice goes: the stereo mix (with its Pan) or one of the six mono individual
    // outputs. In the firmware this is the same nibble as Pan (9..14 = OUT1..OUT6).
    for (const auto& control : controls)
        if (control.route == Route::pan)
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{outputId(control), 1}, outputName(control), outputChoices, 0));
    return layout;
}

int noteFor(const Voice& voice, int gmKit) {
    const bool mapped = voice.kit == (gmKit == 1 ? 909 : 808);
    return mapped ? voice.noteWhenMapped : voice.noteWhenOther;
}

} // namespace

class DrumStationProcessor final : public juce::AudioProcessor, private juce::AsyncUpdater, private juce::Timer {
public:
    DrumStationProcessor()
        : AudioProcessor(busLayout()),
          apvts(*this, nullptr, "DrumStationState", createLayout()) {
        for (size_t i = 0; i < controls.size(); ++i) raw[i] = apvts.getRawParameterValue(controls[i].id);
        gmRaw = apvts.getRawParameterValue(gmMapId);
        boostRaw = apvts.getRawParameterValue(boostId);
        sleepRaw = apvts.getRawParameterValue(sleepId);
        for (size_t i = 0; i < controls.size(); ++i)
            if (controls[i].route == Route::pan) outRaw[i] = apvts.getRawParameterValue(outputId(controls[i]));
        lastSent.fill(-1);
        try {
            const auto dir = romDirectory();
            board = std::make_unique<Board>(readRom(dir.getChildFile("v1.2.u15")),
                                            readRom(dir.getChildFile("v1.2.u28")));
            board->set_synthetic_eeprom(firmwareChannel);
            board->experimental = true;
            board->sport_log = false;
            // Drop the per-step diagnostic counters when the board offers the switch
            // (tools/apply_lean_patch.py adds it). The sound is the same either way.
            [](auto& b) { if constexpr (requires { b.set_diagnostics(false); }) b.set_diagnostics(false); }(*board);
            adsp2181_coverage_gate(board->dsp.get(), 0);  // the DSP core's own per-instruction count
            // Up to eight DSP instructions per call with the same results, when the board offers it
            // (tools/apply_plugin_patches.py adds it). Roughly halves the CPU load.
            [](auto& b) { if constexpr (requires { b.enable_batching(); }) b.enable_batching(); }(*board);
        } catch (const std::exception& e) { error = e.what(); }
        startTimerHz(20);
    }
    ~DrumStationProcessor() override { stopTimer(); cancelPendingUpdate(); }

    // The stereo mix and the six mono individual outputs of the hardware.
    static BusesProperties busLayout() {
        auto buses = BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true);
        for (int i = 1; i <= individualOutputs; ++i)
            buses = buses.withOutput("Out " + juce::String(i), juce::AudioChannelSet::mono(), true);
        return buses;
    }

    const juce::String getName() const override { return "DrumStation"; }
    void prepareToPlay(double rate, int) override {
        sampleRate = rate > 0 ? rate : 44100.0; position = 0;
        dcPole = float(std::exp(-2.0 * juce::MathConstants<double>::pi * dcCutoffHz / sampleRate));
        dcIn.fill(0.0f); dcOut.fill(0.0f);
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        if (l.getMainOutputChannelSet() != juce::AudioChannelSet::stereo() || !l.getMainInputChannelSet().isDisabled())
            return false;
        for (int i = 1; i < l.outputBuses.size(); ++i)
            if (!l.outputBuses[i].isDisabled() && l.outputBuses[i] != juce::AudioChannelSet::mono()) return false;
        return true;
    }

    void processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) override {
        juce::ScopedNoDenormals noDenormals;
        audio.clear();
        lastProcess.store(juce::Time::getMillisecondCounter());
        if (!board || faulted.load()) return;
        const juce::ScopedTryLock lock(engineLock);
        if (!lock.isLocked()) return;  // the panel is finishing a load while the host stood still
        std::array<int, individualOutputs> auxChannel{};
        for (int k = 0; k < individualOutputs; ++k) {
            const auto* bus = getBus(false, k + 1);
            const int channel = bus && bus->isEnabled() && bus->getNumberOfChannels() > 0
                ? getChannelIndexInProcessBlockBuffer(false, k + 1, 0) : -1;
            auxChannel[size_t(k)] = channel < audio.getNumChannels() ? channel : -1;  // a host may pass fewer
        }
        const int count = audio.getNumSamples();
        auto it = midi.cbegin();
        try {
            const bool sleepAllowed = beginBlock(count);
            for (int i = 0; i < count; ++i) {
                while (it != midi.cend() && (*it).samplePosition <= i) { forwardNote((*it).getMessage()); ++it; }
                position += 44100.0 / sampleRate;
                while (position >= 1.0) {
                    position -= 1.0;
                    stepFrame(sleepAllowed);
                }
                // The firmware runs at 44.1 kHz: interpolate between its last two frames.
                const float f = float(position);
                for (int c = 0; c < 2; ++c)
                    audio.setSample(c, i, blockDc(size_t(c), (previous[c] + (latest[c] - previous[c]) * f) / 32768.0f));
                for (size_t k = 0; k < size_t(individualOutputs); ++k) {
                    const float x = blockDc(2 + k, (previousOuts[k] + (latestOuts[k] - previousOuts[k]) * f) / 32768.0f);
                    if (auxChannel[k] >= 0) audio.setSample(auxChannel[k], i, x);
                }
            }
        } catch (...) {
            // The emulator throws on states it does not model. Go silent, never take the host down.
            faulted.store(true);
            audio.clear();
        }
        asleep.store(sleeping);
    }

    juce::String statusText() const {
        if (!board) return "ROMs required in " + romDirectory().getFullPathName() + " (" + error + ")";
        if (faulted.load()) return "Emulator stopped after an error. Reload the plugin.";
        if (!ready.load()) return "Booting firmware...";
        if (stage == Stage::loading || stage == Stage::adopting) return "Loading...";
        if (asleep.load()) return "Ready, asleep: paused after 2 s of silence, the next note wakes it";
        if (lastAction.isNotEmpty()) return "Ready, " + lastAction;
        return "Ready";
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    // The parameters, plus the program shown on the display and the firmware's whole program
    // edit buffer (so the bits of a loaded dump that have no knob come back too).
    void getStateInformation(juce::MemoryBlock& destination) override {
        auto state = apvts.copyState();
        state.setProperty("program", currentProgram.load(), nullptr);
        if (kitValid.load()) {
            juce::MemoryBlock kit(static_cast<size_t>(kitBytes), false);
            for (int i = 0; i < kitBytes; ++i) static_cast<uint8_t*>(kit.getData())[i] = kitImage[size_t(i)].load();
            state.setProperty("kit", kit.toBase64Encoding(), nullptr);
        } else state.removeProperty("kit", nullptr);
        if (auto xml = state.createXml()) copyXmlToBinary(*xml, destination);
    }
    void setStateInformation(const void* data, int size) override {
        if (auto xml = getXmlFromBinary(data, size))
            if (xml->hasTagName(apvts.state.getType())) {
                const auto tree = juce::ValueTree::fromXml(*xml);
                currentProgram.store(int(tree.getProperty("program", 0)));
                juce::MemoryBlock kit;
                if (kit.fromBase64Encoding(tree.getProperty("kit").toString()) && kit.getSize() > 0 && kit.getSize() <= size_t(kitBytes)) {
                    for (int i = 0; i < kitBytes; ++i)
                        kitImage[size_t(i)].store(size_t(i) < kit.getSize() ? static_cast<const uint8_t*>(kit.getData())[i] : board ? board->ram[kitFirst + unsigned(i)] : 0);
                    kitValid.store(true);
                    kitRestorePending.store(true);
                }
                apvts.replaceState(tree);
                stateRestored.store(true);
            }
    }

    int gmKit() const { return juce::roundToInt(gmRaw->load()); }
    bool isAsleep() const { return asleep.load(); }
    int program() const { return currentProgram.load(); }

    // Message thread: recall a factory program; the knobs follow once the firmware has it.
    // Message thread: recall a program, 00..24 from ROM or a user slot 25..39. Returns a reason
    // when it cannot (an empty slot); the knobs follow once the firmware has it.
    juce::String selectProgram(int number) {
        number = juce::jlimit(0, allPrograms - 1, number);
        if (number >= factoryPrograms) {
            const auto data = readUserPrograms();
            if (slotIsEmpty(data, number)) return "Program " + juce::String(number) + " is empty. Save a kit there first.";
            for (unsigned i = 0; i < slotBytes; ++i) recallSlot[i].store(data[size_t(number - factoryPrograms) * slotBytes + i]);
        }
        programRequest.store(number);
        lastAction = "program " + juce::String(number).paddedLeft('0', 2);
        return {};
    }

    // Message thread: store the current settings in a user slot 25..39 (in every instance's file).
    void saveProgram(int number) {
        if (number < factoryPrograms || number >= allPrograms) return;
        saveRequest.store(number);
    }

    // Message thread: a SysEx file as saved by SysEx Librarian. The firmware reads it at MIDI
    // speed exactly as from a cable; a kit dump lands in the program edit buffer.
    juce::String loadSysex(const juce::File& file) {
        juce::MemoryBlock bytes;
        if (!file.loadFileAsData(bytes) || bytes.getSize() < 8 || bytes.getSize() > 16384)
            return "Not a SysEx file: " + file.getFileName();
        const auto* b = static_cast<const uint8_t*>(bytes.getData());
        if (b[0] != 0xf0 || b[bytes.getSize() - 1] != 0xf7) return "Not a SysEx file: " + file.getFileName();
        if (b[1] != 0x00 || b[2] != 0x20 || b[3] != 0x29) return "Not a Novation SysEx file: " + file.getFileName();
        {
            const juce::SpinLock::ScopedLockType lock(sysexLock);
            pendingSysex.assign(b, b + bytes.getSize());
        }
        sysexRequest.store(true);
        lastAction = "kit loaded from " + file.getFileName();
        return {};
    }

    enum class Health { noRoms, booting, ready, fault };
    Health health() const {
        if (!board) return Health::noRoms;
        if (faulted.load()) return Health::fault;
        return ready.load() ? Health::ready : Health::booting;
    }

    // Message thread: play a note as the panel's HIT button does (velocity 110, released after 120 ms).
    void audition(int note) { auditionRequest.store(note); }

    juce::AudioProcessorValueTreeState apvts;

private:
    enum class Stage { booting, adopting, running, loading };

    // Three bytes in the firmware's receive queue, or none, so a message is never cut.
    bool enqueue(uint8_t a, uint8_t b, uint8_t c) {
        auto& queue = board->live_midi;
        if (queue.capacity - queue.size() < 3) return false;
        board->enqueue_midi(a); board->enqueue_midi(b); board->enqueue_midi(c);
        return true;
    }

    void serviceAudition(int blockSamples) {
        const uint8_t channel = uint8_t(firmwareChannel - 1);
        if (const int note = auditionRequest.exchange(-1); note >= 0 && note < 128) {
            if (auditionNote >= 0) enqueue(uint8_t(0x80 | channel), uint8_t(auditionNote), 0);
            enqueue(uint8_t(0x90 | channel), uint8_t(note), 110);
            auditionNote = note;
            auditionRemaining = int(sampleRate * 0.12);
        } else if (auditionNote >= 0 && (auditionRemaining -= blockSamples) <= 0) {
            enqueue(uint8_t(0x80 | channel), uint8_t(auditionNote), 0);
            auditionNote = -1;
        }
    }

    // Once per block (or per idle tick, see timerCallback): requests from the panel, parameters.
    // Returns whether the emulation may fall asleep in this block.
    bool beginBlock(int count) {
        if (stage == Stage::adopting && adoptApplied.load()) stage = Stage::running;
        if (stage == Stage::running && kitRestorePending.exchange(false)) restoreKit();
        if (stage == Stage::running) startRequestedLoad();
        if (stage != Stage::booting) { pushGmMap(); keepIndividualOutputsAudible(); }
        if (stage == Stage::running) pushParameters();
        output.set_output_gain(uint8_t(juce::jlimit(0, 127, juce::roundToInt(boostRaw->load()))));
        serviceAudition(count);
        return sleepRaw->load() >= 0.5f && stage == Stage::running && auditionNote < 0;
    }

    // One 44.1 kHz frame of both chips, or none while asleep.
    void stepFrame(bool sleepAllowed) {
        // Anything for the firmware to read (notes, controller changes, HIT) restarts the
        // two seconds and wakes a sleeping emulation before this frame.
        if (board->live_midi.size() != 0) quietFrames = 0;
        if (sleeping && (quietFrames == 0 || !sleepAllowed)) sleeping = false;
        if (sleeping) { previous = latest; previousOuts = latestOuts; return; }  // both chips stay frozen
        const auto frame = board->firmware_frame();
        previous = latest;
        latest = output.process(frame);
        previousOuts = latestOuts;
        latestOuts = board->live_outs;
        if (stage == Stage::booting && ++framesRun >= bootFrames) finishBoot();
        if (stage == Stage::loading) {
            // A safety net as well: never stay here longer than two seconds.
            if ((board->live_midi_delivered >= loadTarget && --loadWait <= 0) || ++loadFrames > 2 * 44100)
                adoptFromFirmware();
        } else if (stage == Stage::adopting && ++loadFrames > 4 * 44100) {
            stage = Stage::running;  // the message thread never answered; carry on with the knobs as they are
        }
        // The firmware outputs exact zeros once every voice has died away.
        bool sound = frame[0] != 0 || frame[1] != 0;
        for (auto v : latestOuts) sound = sound || v != 0;
        if (sound) quietFrames = 0;
        else if (quietFrames < sleepFrames) ++quietFrames;
        if (sleepAllowed && quietFrames >= sleepFrames && board->live_midi.size() == 0) sleeping = true;
    }

    // Message thread, 20 times a second. A host may stop calling processBlock while its transport
    // stands still and the plugin is silent; then a RECALL, SAVE or LOAD from the panel would wait
    // for the next note. When something is pending and no block has come for a quarter second,
    // the emulation runs here instead (its output is not heard, nothing is playing anyway).
    void timerCallback() override {
        if (!board || faulted.load()) return;
        const bool pending = programRequest.load() >= 0 || sysexRequest.load() || saveRequest.load() >= 0 ||
                             stage == Stage::loading || stage == Stage::adopting || kitRestorePending.load();
        if (!pending || juce::Time::getMillisecondCounter() - lastProcess.load() < 250) return;
        const juce::ScopedTryLock lock(engineLock);
        if (!lock.isLocked()) return;
        try {
            beginBlock(2205);
            for (int i = 0; i < 2205; ++i) stepFrame(false);
        } catch (...) { faulted.store(true); }
    }

    // Audio thread, running stage: start a program change or a SysEx dump asked for by the panel.
    void startRequestedLoad() {
        const uint8_t channel = uint8_t(firmwareChannel - 1);
        if (const int slot = saveRequest.exchange(-1); slot >= factoryPrograms) {
            // SAVE: the edit buffer into the slot, the way the firmware's own save lays it out.
            for (unsigned i = 0; i < slotBytes; ++i) {
                const uint8_t x = board->ram[kitFirst + i];
                board->ram[eepromBase + unsigned(slot - factoryPrograms) * slotBytes + i] = x;
                savedSlot[i].store(x);
            }
            savedSlotNumber.store(slot);
            currentProgram.store(slot);
            triggerAsyncUpdate();  // the message thread writes the file
            return;
        }
        if (const int number = programRequest.exchange(-1); number >= 0) {
            if (number >= factoryPrograms) {  // a user slot: its current content from the shared file
                for (unsigned i = 0; i < slotBytes; ++i)
                    board->ram[eepromBase + unsigned(number - factoryPrograms) * slotBytes + i] = recallSlot[i].load();
            }
            board->enqueue_midi(uint8_t(0xc0 | channel));
            board->enqueue_midi(uint8_t(number));
            currentProgram.store(number);
        } else if (sysexRequest.load()) {
            const juce::SpinLock::ScopedTryLockType lock(sysexLock);
            if (!lock.isLocked()) return;  // the panel is just handing it over; next block
            if (board->live_midi.capacity - board->live_midi.size() < pendingSysex.size()) return;
            for (auto x : pendingSysex) board->enqueue_midi(x);
            sysexRequest.store(false);
        } else return;
        // Done once the firmware has read every byte queued up to and including ours, then
        // settleFrames later. Notes played meanwhile queue up behind and do not hold it up.
        loadTarget = board->live_midi_delivered + board->live_midi.size();
        loadWait = settleFrames;
        loadFrames = 0;
        stage = Stage::loading;
    }

    // The knobs take over what the firmware now holds (after boot, a program change or a dump).
    void adoptFromFirmware() {
        for (size_t i = 0; i < controls.size(); ++i) {
            const auto& control = controls[i];
            if (control.route == Route::pan) {
                const int nibble = board->ram[control.address] & 0x0f;
                const bool individual = nibble >= 9 && nibble <= 8 + individualOutputs;
                const int pan = individual ? juce::jlimit(0, 8, juce::roundToInt(raw[i]->load())) : std::min(8, nibble);
                adopted[i].store(pan);
                adoptedOut[i].store(individual ? nibble - 8 : 0);
                lastSent[i] = individual ? nibble : pan;
            } else {
                adopted[i].store(firmwareValue(control));
                lastSent[i] = adopted[i].load();
            }
        }
        for (int i = 0; i < kitBytes; ++i) kitImage[size_t(i)].store(board->ram[kitFirst + unsigned(i)]);
        kitValid.store(true);
        adoptApplied.store(false);
        adoptPending.store(true);
        loadFrames = 0;
        stage = Stage::adopting;
        triggerAsyncUpdate();
    }

    // A restored set: the saved edit buffer first, then every knob is sent again on top.
    void restoreKit() {
        if (!kitValid.load()) return;
        for (int i = 0; i < kitBytes; ++i) board->ram[kitFirst + unsigned(i)] = kitImage[size_t(i)].load();
        lastSent.fill(-1);
    }

    // The firmware sets the individual outputs' level from the master volume as
    // (127 - volume) * 8 - 128 and mutes a voice whose sum with its own level comes out
    // negative, so above about 111 they fall silent in the emulation. The hardware's outputs
    // work at any volume, so the emulated chip must differ there; until it is known how, the
    // level is held at its value for volume 111 instead of wrapping.
    void keepIndividualOutputsAudible() {
        for (unsigned a = 0x220; a < 0x22c; a += 2)
            if (board->ram[a + 1] & 0x80) { board->ram[a] = 0; board->ram[a + 1] = 0; }
    }

    void forwardNote(const juce::MidiMessage& message) {
        if (!(message.isNoteOn() || message.isNoteOff())) return;
        const uint8_t status = uint8_t((message.isNoteOn() ? 0x90 : 0x80) | (firmwareChannel - 1));
        enqueue(status, uint8_t(message.getNoteNumber()), message.getRawData()[2]);
    }

    int firmwareValue(const Control& control) const {
        const uint8_t byte = board->ram[control.address];
        switch (control.route) {
            case Route::distortion: return byte >> 4;
            case Route::pan:        return std::min(8, byte & 0x0f);   // 9..14 are individual outputs
            case Route::frontCut:   return std::min(99, byte & 0x7f);
            default:                return byte & 0x7f;
        }
    }

    void pushGmMap() {
        const int kit = juce::jlimit(0, 1, gmKit());
        if (kit == lastGm) return;
        board->ram[gmMapAddress] = uint8_t(kit);
        lastGm = kit;
    }

    // Called once the firmware has had time to boot and recall its first program.
    void finishBoot() {
        ready.store(true);
        if (stateRestored.load()) {
            kitRestorePending.store(false);
            restoreKit();
            lastSent.fill(-1);          // a restored project: send every saved value
            stage = Stage::running;
        } else {
            adoptFromFirmware();        // a new instance starts from the firmware's factory sound
        }
        pushGmMap();
    }

    // Message thread: show the factory values in the parameters.
    void handleAsyncUpdate() override {
        if (const int slot = savedSlotNumber.exchange(-1); slot >= factoryPrograms) {
            auto data = readUserPrograms();
            for (unsigned i = 0; i < slotBytes; ++i) data[size_t(slot - factoryPrograms) * slotBytes + i] = savedSlot[i].load();
            userProgramFile().getParentDirectory().createDirectory();
            juce::TemporaryFile temporary(userProgramFile());
            const bool ok = temporary.getFile().replaceWithData(data.data(), data.size()) && temporary.overwriteTargetFileWithTemporary();
            lastAction = ok ? "saved to program " + juce::String(slot) : "could not write " + userProgramFile().getFullPathName();
        }
        if (!adoptPending.exchange(false)) return;
        for (size_t i = 0; i < controls.size(); ++i) {
            if (auto* parameter = apvts.getParameter(controls[i].id))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(float(adopted[i].load())));
            if (controls[i].route == Route::pan)
                if (auto* parameter = apvts.getParameter(outputId(controls[i])))
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(float(adoptedOut[i].load())));
        }
        adoptApplied.store(true);
    }

    // Audio thread: send whatever changed since the last block.
    void pushParameters() {
        for (size_t i = 0; i < controls.size(); ++i) {
            const auto& control = controls[i];
            int value = juce::jlimit(0, control.maximum, juce::roundToInt(raw[i]->load()));
            if (control.route == Route::pan)  // an individual output replaces the pan position
                if (const int out = juce::jlimit(0, individualOutputs, juce::roundToInt(outRaw[i]->load())); out > 0)
                    value = 8 + out;
            if (value == lastSent[i]) continue;
            switch (control.route) {
                case Route::controller:
                    if (!enqueue(uint8_t(0xb0 | (firmwareChannel - 1)), control.cc, uint8_t(value))) continue;
                    break;
                case Route::level: {
                    auto& byte = board->ram[control.address];
                    byte = uint8_t((byte & 0x80) | value);  // bit 7 is the velocity flag
                    break;
                }
                case Route::frontCut: {
                    auto& byte = board->ram[control.address];
                    byte = uint8_t((byte & 0x80) | value);  // bit 7 is the Note-Off flag
                    break;
                }
                case Route::pan: {
                    auto& byte = board->ram[control.address];
                    byte = uint8_t((byte & 0xf0) | value);  // high nibble is the distortion
                    break;
                }
                case Route::distortion: {
                    auto& byte = board->ram[control.address];
                    byte = uint8_t((byte & 0x0f) | (value << 4));  // low nibble is the output set
                    break;
                }
            }
            lastSent[i] = value;
        }
    }

    std::unique_ptr<Board> board;
    juce::String error;
    OutputStage output;
    double sampleRate = 44100.0, position = 0;
    // The hardware's analog outputs are AC coupled; the DACs' DC offset never reaches the jacks.
    // A first-order high-pass at 5 Hz does the same here (inaudible, about 7 degrees at 40 Hz).
    static constexpr double dcCutoffHz = 5.0;
    float dcPole = 0.99929f;
    std::array<float, 2 + individualOutputs> dcIn{}, dcOut{};
    float blockDc(size_t channel, float x) {
        const float y = x - dcIn[channel] + dcPole * dcOut[channel];
        dcIn[channel] = x; dcOut[channel] = y;
        return y;
    }
    std::array<int16_t, 2> previous{}, latest{};

    std::array<std::atomic<float>*, controls.size()> raw{};
    std::atomic<float>* gmRaw = nullptr;
    std::atomic<float>* boostRaw = nullptr;
    std::atomic<float>* sleepRaw = nullptr;
    std::array<std::atomic<float>*, controls.size()> outRaw{};
    std::array<std::atomic<int>, controls.size()> adoptedOut{};
    std::array<int16_t, individualOutputs> previousOuts{}, latestOuts{};
    std::atomic<int> programRequest{-1}, currentProgram{0}, saveRequest{-1}, savedSlotNumber{-1};
    std::array<std::atomic<uint8_t>, slotBytes> recallSlot{}, savedSlot{};
    std::atomic<bool> adoptPending{false};
    std::atomic<juce::uint32> lastProcess{0};
    juce::CriticalSection engineLock;  // processBlock or, while the host stands still, timerCallback
    std::atomic<bool> sysexRequest{false}, kitValid{false}, kitRestorePending{false};
    juce::SpinLock sysexLock;
    std::vector<uint8_t> pendingSysex;
    std::array<std::atomic<uint8_t>, kitBytes> kitImage{};
    int loadWait = 0, loadFrames = 0;
    uint64_t loadTarget = 0;
    juce::String lastAction;  // message thread only
    bool sleeping = false;
    int quietFrames = 0;
    std::atomic<bool> asleep{false};
    std::atomic<int> auditionRequest{-1};
    int auditionNote = -1, auditionRemaining = 0;
    std::array<int, controls.size()> lastSent{};
    std::array<std::atomic<int>, controls.size()> adopted{};
    int lastGm = -1;
    std::atomic<bool> stateRestored{false}, adoptApplied{false}, ready{false}, faulted{false};
    std::atomic<Stage> stage{Stage::booting};  // read by the panel's status line
    int framesRun = 0;
};


// ---------------------------------------------------------------------------------------------
// Editor: the emulator's own panel artwork (tools/assets), drawn at 1680 x 945 and scaled to
// the window. Knob centres come from VoiceTable.h, which uses the geometry of tools/gui.py, so
// every knob sits on the tick ring printed on the plate.
// ---------------------------------------------------------------------------------------------
namespace {

constexpr int plateWidth = 1680, plateHeight = 945;
constexpr std::array<const char*, 9> panNames{"L4", "L3", "L2", "L1", "C", "R1", "R2", "R3", "R4"};

juce::Image asset(const char* data, int size) { return juce::ImageCache::getFromMemory(data, size); }

juce::Font panelFont(float pixels, bool bold = true) {
    return juce::Font(juce::FontOptions(pixels * 1.2f, bold ? juce::Font::bold : juce::Font::plain));
}

void centredText(juce::Graphics& g, const juce::String& text, float x, float y, float width) {
    g.drawText(text, juce::Rectangle<float>(x - width / 2, y - 9, width, 18), juce::Justification::centred, false);
}

struct Strip { juce::Image image; int size; };

Strip knobStrip(int radius) {
    switch (radius) {
        case 10: return {asset(BinaryData::knob10_png, BinaryData::knob10_pngSize), 24};
        case 27: return {asset(BinaryData::knob27_png, BinaryData::knob27_pngSize), 58};
        default: return {asset(BinaryData::knob20_png, BinaryData::knob20_pngSize), 44};
    }
}

// A knob drawn from the 128-frame filmstrip, with its caption and value underneath like the
// Linux panel. Dragging is vertical, about 254 pixels for the full range, as there.
class SpriteKnob final : public juce::Slider {
public:
    SpriteKnob(int centreX, int centreY, int radiusIn, juce::String captionIn,
               std::function<juce::String(int)> formatIn)
        : juce::Slider(juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox),
          radius(radiusIn), strip(knobStrip(radiusIn)), caption(std::move(captionIn)), format(std::move(formatIn)) {
        setMouseDragSensitivity(254);
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        const int width = radius == 10 ? 66 : radius == 27 ? 120 : 72;
        const int below = radius == 10 ? radius + 22 : radius + 34;
        setBounds(centreX - width / 2, centreY - strip.size / 2, width, strip.size / 2 + below);
    }

    bool hitTest(int x, int y) override {
        if (onCaptionClick && y > strip.size) return true;  // the caption opens a menu
        const int dx = x - getWidth() / 2, dy = y - strip.size / 2, reach = radius + 6;
        return dx * dx + dy * dy <= reach * reach;
    }

    // Optional: a click on the caption (or a right-click) calls this instead of turning the knob.
    std::function<void()> onCaptionClick;
    // Optional: drawn faded while this returns true (a voice on an individual output ignores Pan).
    std::function<bool()> faded;

    void mouseDown(const juce::MouseEvent& e) override {
        captionClicked = onCaptionClick && (e.y > strip.size || e.mods.isPopupMenu());
        if (captionClicked) { onCaptionClick(); return; }
        juce::Slider::mouseDown(e);
    }
    void mouseDrag(const juce::MouseEvent& e) override { if (!captionClicked) juce::Slider::mouseDrag(e); }
    void mouseUp(const juce::MouseEvent& e) override { if (!captionClicked) juce::Slider::mouseUp(e); captionClicked = false; }

    void valueChanged() override { repaint(); }

    void paint(juce::Graphics& g) override {
        const int value = juce::roundToInt(getValue());
        const double maximum = getMaximum();
        const int frame = maximum > 0 ? juce::jlimit(0, 127, juce::roundToInt(value * 127.0 / maximum)) : 0;
        const int s = strip.size;
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        const bool fade = faded && faded();
        g.setOpacity(fade ? 0.3f : 1.0f);
        g.drawImage(strip.image, getWidth() / 2 - s / 2, 0, s, s, 0, frame * s, s, s);
        g.setOpacity(1.0f);
        const float x = getWidth() / 2.0f, centre = s / 2.0f, w = float(getWidth());
        if (radius == 10) {
            g.setColour(fade ? juce::Colour(0xfff0d15b) : juce::Colour(0xffded6b8));
            g.setFont(panelFont(10));
            centredText(g, caption.isEmpty() ? format(value) : caption + " " + format(value), x, centre + radius + 13, w);
        } else {
            g.setColour(juce::Colour(0xffded6b8));
            g.setFont(panelFont(10));
            centredText(g, caption, x, centre + radius + 14, w);
            g.setColour(juce::Colour(0xffa3aea8));
            g.setFont(panelFont(9));
            centredText(g, format(value), x, centre + radius + 26, w);
        }
    }

private:
    int radius;
    Strip strip;
    bool captionClicked = false;
    juce::String caption;
    std::function<juce::String(int)> format;
};

// A pre-rendered panel button. `x`, `y` and the size are the button's own rectangle on the
// plate; the sprite carries a 4 pixel shadow margin around it.
class SpriteButton final : public juce::Button {
public:
    SpriteButton(const juce::String& text, int x, int y, int width, int height,
                 juce::Image plainUp, juce::Image plainDown, juce::Image litUp, juce::Image litDown, float textSize)
        : juce::Button(text), images{std::move(plainUp), std::move(plainDown), std::move(litUp), std::move(litDown)},
          size(textSize) {
        setBounds(x - 4, y - 4, width + 8, height + 8);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }
    void setLit(bool on) { if (lit != on) { lit = on; repaint(); } }

    void paintButton(juce::Graphics& g, bool, bool down) override {
        const auto& image = images[size_t((lit ? 2 : 0) + (down ? 1 : 0))];
        g.drawImageAt(image, 0, 0);
        g.setColour(lit ? juce::Colour(0xfffff4d4) : juce::Colour(0xffd5ddda));
        g.setFont(panelFont(size));
        g.drawText(getButtonText(), getLocalBounds().toFloat().translated(0, down ? 1.0f : 0.0f),
                   juce::Justification::centred, false);
    }

private:
    std::array<juce::Image, 4> images;
    float size;
    bool lit = false;
};

class Panel final : public juce::Component {
public:
    explicit Panel(DrumStationProcessor& p)
        : processor(p),
          gmAttachment(*p.apvts.getParameter(gmMapId), [this](float value) { showGmKit(juce::roundToInt(value)); }),
          sleepAttachment(*p.apvts.getParameter(sleepId), [this](float value) { if (sleepButton) sleepButton->setLit(value >= 0.5f); }) {
        setBounds(0, 0, plateWidth, plateHeight);
        plate = asset(BinaryData::plate_png, BinaryData::plate_pngSize);
        for (size_t i = 0; i < controls.size(); ++i) addKnob(controls[i]);
        // OUT BOOST sits where the Linux panel has it; COMP and REVERB are painted out of the plate.
        addKnob(p.apvts, boostId, 1591, 84, 20, "OUT BOOST", [](int v) { return juce::String(v).paddedLeft('0', 3); });

        const auto gmUp = asset(BinaryData::gm_plain_0_png, BinaryData::gm_plain_0_pngSize);
        const auto gmDown = asset(BinaryData::gm_plain_1_png, BinaryData::gm_plain_1_pngSize);
        const auto gmLit = asset(BinaryData::gm_lit_0_png, BinaryData::gm_lit_0_pngSize);
        const auto gmLitDown = asset(BinaryData::gm_lit_1_png, BinaryData::gm_lit_1_pngSize);
        for (int kit = 0; kit < 2; ++kit) {
            auto button = std::make_unique<SpriteButton>(kit ? "TR-909" : "TR-808", kit ? 389 : 319, 48, 62, 28,
                                                         gmUp, gmDown, gmLit, gmLitDown, 12.0f);
            button->onClick = [this, kit] { gmAttachment.setValueAsCompleteGesture(float(kit)); };
            addAndMakeVisible(*button);
            gmButtons[size_t(kit)] = std::move(button);
        }

        // Program recall and SysEx kit files, next to the display. PROG -/+ only choose a number
        // (it blinks on the display); RECALL and LOAD replace the knobs only after a confirmation.
        for (int step : {-1, 1}) {
            auto button = std::make_unique<SpriteButton>(step < 0 ? "PROG -" : "PROG +", step < 0 ? 556 : 624, 48, 62, 28,
                                                         gmUp, gmDown, gmUp, gmDown, 11.0f);
            button->onClick = [this, step] {
                chosenProgram = (chosenProgram + step + allPrograms) % allPrograms;
                repaint(440, 28, 120, 90);
            };
            addAndMakeVisible(*button);
            programButtons.push_back(std::move(button));
        }
        recallButton = std::make_unique<SpriteButton>("RECALL", 692, 48, 62, 28, gmUp, gmDown, gmUp, gmDown, 11.0f);
        recallButton->onClick = [this] { confirmRecall(); };
        addAndMakeVisible(*recallButton);
        saveButton = std::make_unique<SpriteButton>("SAVE", 760, 48, 62, 28, gmUp, gmDown, gmUp, gmDown, 11.0f);
        saveButton->onClick = [this] { confirmSave(); };
        addAndMakeVisible(*saveButton);
        loadButton = std::make_unique<SpriteButton>("LOAD", 848, 48, 62, 28, gmUp, gmDown, gmUp, gmDown, 11.0f);
        loadButton->onClick = [this] { chooseSysex(); };
        addAndMakeVisible(*loadButton);

        // SLEEP: lit when the emulation may pause in silence. The ENGINE LED dims while it sleeps.
        sleepButton = std::make_unique<SpriteButton>("SLEEP", 1307, 52, 62, 28, gmUp, gmDown, gmLit, gmLitDown, 12.0f);
        sleepButton->onClick = [this] {
            const bool on = sleepOn();
            sleepAttachment.setValueAsCompleteGesture(on ? 0.0f : 1.0f);
        };
        addAndMakeVisible(*sleepButton);

        const auto hitUp = asset(BinaryData::hit_red_0_png, BinaryData::hit_red_0_pngSize);
        const auto hitDown = asset(BinaryData::hit_red_1_png, BinaryData::hit_red_1_pngSize);
        for (const auto& voice : voices) {
            auto button = std::make_unique<SpriteButton>("HIT", voice.x + voice.width - 38, voice.y + 5, 30, 18,
                                                         hitUp, hitDown, hitUp, hitDown, 10.0f);
            button->setLit(true);
            button->onClick = [this, &voice] { processor.audition(noteFor(voice, gmKit)); };
            addAndMakeVisible(*button);
            hitButtons.push_back(std::move(button));
        }
        gmAttachment.sendInitialUpdate();
        sleepAttachment.sendInitialUpdate();
    }

    // Timer, message thread: repaint what depends on the processor's state.
    void refresh() {
        const auto now = processor.health();
        const auto text = processor.statusText();
        const bool nowAsleep = processor.isAsleep();
        const int nowProgram = processor.program();
        if (nowProgram != shownProgram) chosenProgram = nowProgram;  // a recall or a restored set
        const bool blinkNow = chosenProgram != nowProgram && (juce::Time::getMillisecondCounter() / 300) % 2 == 0;
        if (blinkNow != blinkOff) { blinkOff = blinkNow; repaint(440, 28, 120, 90); }
        if (now != health || text != status || nowAsleep != asleep || nowProgram != shownProgram) {
            health = now;
            status = text;
            asleep = nowAsleep;
            shownProgram = nowProgram;
            repaint(0, 28, 1680, 110);      // display and engine LED in the header
            repaint(47, 897, 1586, 29);     // status strip
        }
    }

    void paint(juce::Graphics& g) override {
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.drawImageAt(plate, 0, 0);

        g.setColour(juce::Colour(0xffd5c979));
        g.setFont(panelFont(11));
        centredText(g, "GM MAP KIT", 385, 104, 140);
        g.setColour(juce::Colour(0xffbebfac));
        g.setFont(panelFont(10));
        centredText(g, "DISPLAY", 500, 108, 90);
        centredText(g, "PROGRAM  (00-24 FACTORY, 25-39 USER)", 689, 104, 300);
        centredText(g, "SYSEX KIT", 879, 104, 90);
        drawDisplay(g);

        const bool lit = health == DrumStationProcessor::Health::ready;
        const auto led = lit ? asset(BinaryData::led_green_png, BinaryData::led_green_pngSize)
                             : asset(BinaryData::led_red_png, BinaryData::led_red_pngSize);
        g.setOpacity(lit && asleep ? 0.3f : 1.0f);
        g.drawImageAt(led, 1338 - 14, 117 - 14);
        g.setOpacity(1.0f);
        g.setColour(juce::Colour(0xffe5e9e0));
        g.setFont(panelFont(11));
        g.drawText("ENGINE", juce::Rectangle<float>(1353, 108, 80, 18), juce::Justification::centredLeft, false);

        g.setColour(juce::Colour(0xffdae2da));
        g.setFont(panelFont(12));
        for (int kit : {808, 909}) {
            const int count = int(std::count_if(voices.begin(), voices.end(), [kit](const Voice& v) { return v.kit == kit; }));
            const float left = kit == 808 ? 47.0f : 1023.0f;
            g.drawText("TR-" + juce::String(kit) + juce::String::fromUTF8("  \xe2\x80\xa2  ") + juce::String(count) + " VOICES",
                       juce::Rectangle<float>(left, 140, 300, 18), juce::Justification::centredLeft, false);
        }

        g.setFont(panelFont(11));
        for (const auto& voice : voices) {
            g.setColour(juce::Colour(0xfff0d15b));
            g.drawText(juce::String(voice.title), juce::Rectangle<float>(float(voice.x + 7), float(voice.y + 6), 200, 18),
                       juce::Justification::centredLeft, false);
            g.setColour(juce::Colour(0xffc9b56a));
            g.drawText("NOTE " + juce::String(noteFor(voice, gmKit)),
                       juce::Rectangle<float>(float(voice.x + voice.width - 120), float(voice.y + 6), 76, 18),
                       juce::Justification::centredRight, false);
        }

        g.setColour(juce::Colour(0xffc9d5cb));
        g.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
        g.drawText(status, juce::Rectangle<float>(61, 902, 1380, 18), juce::Justification::centredLeft, false);
        g.setColour(juce::Colour(0xff7f8a83));
        g.drawText("v" JucePlugin_VersionString, juce::Rectangle<float>(1460, 902, 160, 18), juce::Justification::centredRight, false);
    }

private:
    void addKnob(const Control& control) {
        std::function<juce::String(int)> format;
        juce::String caption = juce::String(control.label).toUpperCase();
        std::atomic<float>* out = control.route == Route::pan ? processor.apvts.getRawParameterValue(outputId(control)) : nullptr;
        switch (control.route) {
            case Route::frontCut: caption = "CUT"; format = [](int v) { return juce::String(v) + "ms"; }; break;
            case Route::pan:
                caption = {};
                format = [out](int v) {
                    if (const int o = juce::roundToInt(out->load()); o > 0) return "OUT " + juce::String(o);
                    return "PAN " + juce::String(panNames[size_t(juce::jlimit(0, 8, v))]);
                };
                break;
            case Route::distortion: format = [](int v) { return juce::String(v); }; break;
            default: format = [](int v) { return juce::String(v).paddedLeft('0', 3); }; break;
        }
        addKnob(processor.apvts, control.id, control.x, control.y, control.radius, caption, format);
        if (out) {
            auto* knob = knobs.back().get();
            knob->faded = [out] { return juce::roundToInt(out->load()) > 0; };
            auto attachment = std::make_unique<juce::ParameterAttachment>(
                *processor.apvts.getParameter(outputId(control)), [knob](float) { knob->repaint(); });
            auto* routing = attachment.get();
            knob->onCaptionClick = [knob, routing, out] {
                juce::PopupMenu menu;
                const int current = juce::roundToInt(out->load());
                for (int i = 0; i < outputChoices.size(); ++i)
                    menu.addItem(i + 1, i == 0 ? juce::String("Main (stereo mix, Pan)") : outputChoices[i] + " (mono)", true, i == current);
                menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(knob), [routing](int chosen) {
                    if (chosen > 0) routing->setValueAsCompleteGesture(float(chosen - 1));
                });
            };
            attachment->sendInitialUpdate();
            outputAttachments.push_back(std::move(attachment));
        }
    }

    void chooseSysex() {
        auto start = juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("SysEx Librarian");
        if (!start.isDirectory()) start = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        chooser = std::make_unique<juce::FileChooser>("Load a DrumStation kit (SysEx)", start, "*.syx;*.SYX");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser& c) {
            const auto file = c.getResult();
            if (file == juce::File()) return;
            confirm("Load the kit from " + file.getFileName() + "?\nThe current settings of all voices will be replaced.",
                    [this, file] {
                        if (const auto problem = processor.loadSysex(file); problem.isNotEmpty())
                            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "DrumStation", problem);
                    });
        });
    }

    void confirmRecall() {
        if (processor.health() != DrumStationProcessor::Health::ready) return;
        const int number = chosenProgram;
        confirm("Recall program " + juce::String(number).paddedLeft('0', 2) +
                "?\nThe current settings of all voices will be replaced.",
                [this, number] {
                    if (const auto problem = processor.selectProgram(number); problem.isNotEmpty())
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, "DrumStation", problem);
                });
    }

    void confirmSave() {
        if (processor.health() != DrumStationProcessor::Health::ready) return;
        const int number = chosenProgram;
        if (number < factoryPrograms) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, "DrumStation",
                "Programs 00-24 are the factory programs and cannot be overwritten.\n"
                "Choose a user program 25-39 with PROG - / PROG +, then press SAVE.");
            return;
        }
        const bool empty = slotIsEmpty(readUserPrograms(), number);
        confirm("Save the current settings as user program " + juce::String(number) + "?" +
                (empty ? juce::String() : juce::String("\nIts previous content will be replaced.")),
                [this, number] { processor.saveProgram(number); }, "Save");
    }

    void confirm(const juce::String& question, std::function<void()> action, const juce::String& yes = "Replace") {
        auto options = juce::MessageBoxOptions::makeOptionsOkCancel(juce::MessageBoxIconType::QuestionIcon, "DrumStation",
                                                                    question, yes, "Cancel", this);
        juce::AlertWindow::showAsync(options, [action = std::move(action)](int result) { if (result == 1) action(); });
    }

    void addKnob(juce::AudioProcessorValueTreeState& state, const char* id, int x, int y, int radius,
                 const juce::String& caption, std::function<juce::String(int)> format) {
        auto knob = std::make_unique<SpriteKnob>(x, y, radius, caption, std::move(format));
        addAndMakeVisible(*knob);
        attachments.push_back(std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(state, id, *knob));
        knobs.push_back(std::move(knob));
    }

    bool sleepOn() const { return processor.apvts.getRawParameterValue(sleepId)->load() >= 0.5f; }

    void showGmKit(int kit) {
        gmKit = juce::jlimit(0, 1, kit);
        for (int i = 0; i < 2; ++i)
            if (gmButtons[size_t(i)]) gmButtons[size_t(i)]->setLit(i == gmKit);
        repaint();  // the note numbers in the card titles change with the map
    }

    // Two seven-segment digits: "--" while booting, "00" (factory program) when ready, "Er" on a fault.
    void drawDisplay(juce::Graphics& g) {
        static const std::array<std::pair<char, const char*>, 13> glyphs{{
            {'-', "g"}, {'0', "abcdef"}, {'1', "bc"}, {'2', "abdeg"}, {'3', "abcdg"}, {'4', "bcfg"},
            {'5', "acdfg"}, {'6', "acdefg"}, {'7', "abc"}, {'8', "abcdefg"}, {'9', "abcdfg"}, {'E', "adefg"}, {'r', "eg"}}};
        char number[3] = {char('0' + chosenProgram / 10 % 10), char('0' + chosenProgram % 10), 0};
        if (blinkOff) number[0] = number[1] = ' ';  // a chosen, not yet recalled program blinks
        const char* text = health == DrumStationProcessor::Health::ready ? number
                         : health == DrumStationProcessor::Health::fault ? "Er" : "--";
        const std::array<juce::Image, 7> segments{
            asset(BinaryData::seg_a_png, BinaryData::seg_a_pngSize), asset(BinaryData::seg_b_png, BinaryData::seg_b_pngSize),
            asset(BinaryData::seg_c_png, BinaryData::seg_c_pngSize), asset(BinaryData::seg_d_png, BinaryData::seg_d_pngSize),
            asset(BinaryData::seg_e_png, BinaryData::seg_e_pngSize), asset(BinaryData::seg_f_png, BinaryData::seg_f_pngSize),
            asset(BinaryData::seg_g_png, BinaryData::seg_g_pngSize)};
        for (int digit = 0; digit < 2; ++digit) {
            const char* lit = "";
            for (const auto& [c, segs] : glyphs) if (c == text[digit]) lit = segs;
            for (const char* s = lit; *s; ++s)
                g.drawImageAt(segments[size_t(*s - 'a')], (digit ? 502 : 468) - 5, 48 - 5);
        }
    }

    DrumStationProcessor& processor;
    juce::Image plate;
    juce::ParameterAttachment gmAttachment;
    std::vector<std::unique_ptr<SpriteButton>> programButtons;
    std::unique_ptr<SpriteButton> recallButton, saveButton, loadButton;
    std::unique_ptr<juce::FileChooser> chooser;
    int shownProgram = 0, chosenProgram = 0;
    bool blinkOff = false;
    std::unique_ptr<SpriteButton> sleepButton;  // declared before sleepAttachment, which updates it
    juce::ParameterAttachment sleepAttachment;
    bool asleep = false;
    int gmKit = 1;
    DrumStationProcessor::Health health = DrumStationProcessor::Health::booting;
    juce::String status;
    std::vector<std::unique_ptr<SpriteKnob>> knobs;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> attachments;
    std::vector<std::unique_ptr<juce::ParameterAttachment>> outputAttachments;
    std::array<std::unique_ptr<SpriteButton>, 2> gmButtons;
    std::vector<std::unique_ptr<SpriteButton>> hitButtons;
};

class DrumStationEditor final : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit DrumStationEditor(DrumStationProcessor& p) : juce::AudioProcessorEditor(p), panel(p) {
        addAndMakeVisible(panel);
        setResizable(true, true);
        setResizeLimits(plateWidth / 2, plateHeight / 2, plateWidth * 5 / 4, plateHeight * 5 / 4);
        if (auto* constrainer = getConstrainer()) constrainer->setFixedAspectRatio(double(plateWidth) / plateHeight);
        setSize(plateWidth * 3 / 4, plateHeight * 3 / 4);
        panel.refresh();
        startTimerHz(10);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff101415)); }
    void resized() override {
        panel.setTransform(juce::AffineTransform::scale(float(getWidth()) / plateWidth));
    }

private:
    void timerCallback() override { panel.refresh(); }
    Panel panel;
};

} // namespace

juce::AudioProcessorEditor* DrumStationProcessor::createEditor() { return new DrumStationEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DrumStationProcessor(); }
