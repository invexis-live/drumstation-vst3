> **This project has moved to [invexis-live/drumstation-emulator-plugin](https://github.com/invexis-live/drumstation-emulator-plugin).** New releases, including the Audio Unit, are published there. This repository is archived.

# DrumStation VST3

A VST3 plugin build of [Aileen Morgan's DrumStation emulator](https://github.com/amorgan101010/drumstation-emulator), made for and used live by Invexis ([Instagram](https://www.instagram.com/invexis_live/), [SoundCloud](https://soundcloud.com/invexis_official)).

The Novation DrumStation (1998) is a TR-808 and TR-909 sound module. This plugin runs its original v1.2 firmware on emulated chips inside your DAW. There are no samples and no modelling of its sounds: the drum sounds are calculated by the DrumStation's own code, as in the hardware.

![The plugin panel](screenshots/plugin-panel.jpg)

## Credits

- **Emulator and panel design:** Aileen Morgan. She wrote the emulation of the board (how the two chips, memory, controls, MIDI and outputs work together) and drew the panel artwork. Her README is kept in [docs/EMULATOR_README.md](docs/EMULATOR_README.md).
- **Processor cores:** adapted from MAME. The ADSP-2181 DSP core is Aaron Giles's MAME core in a standalone version from [cryan209/modem-dsp-emu](https://github.com/cryan209/modem-dsp-emu); the MN1880 controller core is by AJR. Details in [THIRD_PARTY.md](THIRD_PARTY.md).
- **Plugin layer:** Invexis, written with Claude (Anthropic). That is the VST3 panel and parameters, saving with the project, programs and SysEx kits, the six individual outputs, the sleep mode and the CPU optimisations listed below.

This project is not affiliated with Novation or Focusrite.

## What the plugin does

- **The original panel** with every voice of both kits: level, tune, tone, decay and the other controls of each voice, pan, cut and distortion. All controls are automatable and are saved with your project.
- **Programs:** PROG - / PROG + choose a program (00 to 24 factory, 25 to 39 user), RECALL loads it after a confirmation. SAVE stores the current kit in a user slot (25 to 39). User programs are shared by all instances on the computer, like the EEPROM of the hardware.
- **SysEx kits:** LOAD reads a DrumStation kit dump (`.syx`) and feeds it to the firmware at MIDI speed, exactly as from a cable.
- **Six individual outputs** (mono) besides the stereo mix. Click the PAN caption of a voice (or right-click its knob) to send it to Out 1 to Out 6. In the firmware this is the same setting as on the hardware.
- **GM map:** choose whether General MIDI drum notes play the 808 or the 909 kit. The note of each voice is shown on its card.
- **Sleep mode:** after 2 seconds without sound or MIDI the emulation pauses and uses almost no CPU. The next note wakes it in the same audio block.
- **CPU:** the DSP runs in batches and its idle loop is skipped when that provably changes nothing, which brings the load to about a third of a naive emulation. Expect roughly 30 to 40 % of one core on an Apple M1 while playing.

The emulator's own compressor and reverb (from the Linux app) are not part of the hardware and are switched off in the plugin. A 5 Hz high-pass on every output removes the DC offset of the emulated converters, as the AC-coupled analog outputs of the hardware do.

## How close is it?

A recording of the factory demo from a real DrumStation (firmware v1.3) against the plugin: the frequency response matches within 0.4 dB from 40 Hz to 19 kHz, the stereo image and pitch are the same. Known differences:

- The analog output stage and converters of the hardware are not modelled beyond the DC filter.
- The plugin runs firmware v1.2. Units with v1.3 exist; no differences were found so far.
- Individual-output levels at master volume 127 follow a workaround (see the comment in `keepIndividualOutputsAudible`), not yet checked on hardware.

## ROMs

**The firmware belongs to Novation and is not included.** You need your own legally obtained `v1.2.u15` and `v1.2.u28`, and as far as I know there is no official download.

A SysEx dump from the DrumStation only contains kits, not the firmware. The ROMs sit on chips inside the unit and have to be read with an EPROM programmer, which a synth tech or repair shop can do.

Please don't ask me for the files, I can't share them.

Put the two files here:

| System | Folder |
|---|---|
| macOS | `~/Library/DrumStation/roms` |
| Windows | `%APPDATA%\DrumStation\roms` |
| Linux | `~/.config/DrumStation/roms` |

Or set the environment variable `DRUMSTATION_ROM_DIR` to a folder that contains them. Without ROMs the plugin shows where it looks for them. User programs are stored next to that folder in `user_programs.bin`.

## Install

Builds for macOS (one universal plugin for Apple Silicon and Intel, macOS 10.15 or newer) and Windows come from the GitHub Actions workflow of this repository, see Releases.

**macOS:** copy `DrumStation.vst3` to `~/Library/Audio/Plug-Ins/VST3`. The build is not notarised, so macOS blocks it until you run once in Terminal:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/DrumStation.vst3
codesign --force --deep -s - ~/Library/Audio/Plug-Ins/VST3/DrumStation.vst3
```

**macOS, Audio Unit (Logic, GarageBand, Ableton with Audio Units on):** copy `DrumStation.component` to `~/Library/Audio/Plug-Ins/Components`, then run once in Terminal:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/DrumStation.component
codesign --force --deep -s - ~/Library/Audio/Plug-Ins/Components/DrumStation.component
killall -9 AudioComponentRegistrar
```

**Windows:** copy `DrumStation.vst3` to `C:\Program Files\Common Files\VST3`.

Then rescan plug-ins in your DAW and put DrumStation on a MIDI track. The status line shows "Ready" once the firmware has booted (about 1.5 seconds).

## Build

You need CMake 3.20 or newer, a C++20 compiler and JUCE 8.0.8 checked out next to this repository.

```sh
git clone --branch 8.0.8 --depth 1 https://github.com/juce-framework/JUCE.git ../JUCE
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDRUMSTATION_PLUGIN=ON -DJUCE_DIR=../JUCE
cmake --build build --config Release
```

On macOS add `"-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"` for a universal build. The workflow in `.github/workflows/build.yml` shows the exact steps for all three systems; it also validates the plugin with [pluginval](https://github.com/Tracktion/pluginval) at strictness level 10.

Tests: `tests/plugin_harness` checks the plugin logic without ROMs; `tests/plugin_kits` and `tests/plugin_audibility` need the ROMs and a kit dump of your own.

## Support

This is a hobby project, provided as is. There is no support and there are no feature requests; issues are switched off. You are welcome to fork it.

## License

GPL-3.0-or-later, like the emulator it is built on; see [LICENSE](LICENSE). The vendored processor cores keep their BSD-3-Clause notices, see [THIRD_PARTY.md](THIRD_PARTY.md).
