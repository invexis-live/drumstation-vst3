#!/usr/bin/env python3
"""Generate plugin/VoiceTable.h: every voice of both kits with its controls.

The data below is copied from tools/gui.py (CC_ADDRESS, LEVEL_ADDRESS, PAN_ADDRESS,
CARD_CONTROLS, KIT_BLOCKS, VOICE_NOTES, OTHER_KIT_NOTES). The script checks the
tables against each other, so a typo shows up as an error instead of a wrong knob.
Usage: python3 tools/gen_voice_table.py plugin/VoiceTable.h
"""
import sys

CC_ADDRESS = {
    23: 0x137, 24: 0x139, 25: 0x13A, 29: 0x145, 30: 0x147, 31: 0x148,
    35: 0x150, 36: 0x152, 40: 0x15A, 41: 0x15C, 45: 0x164, 46: 0x166,
    48: 0x13D, 50: 0x141, 53: 0x169, 55: 0x14B, 56: 0x14D, 58: 0x155, 59: 0x157,
    61: 0x160, 62: 0x161, 65: 0x175, 68: 0x171, 71: 0x16D, 73: 0x179, 75: 0x17D,
    76: 0x100, 77: 0x102, 78: 0x103, 79: 0x10A, 80: 0x10C, 81: 0x10D,
    85: 0x114, 86: 0x116, 90: 0x119, 91: 0x11B, 95: 0x123, 96: 0x125,
    98: 0x106, 100: 0x110, 102: 0x11E, 103: 0x120, 104: 0x132,
    113: 0x134, 115: 0x128, 116: 0x12A, 118: 0x12D, 119: 0x12F,
}
LEVEL_ADDRESS = {
    "BASS DRUM": (0x138, 0x101), "SNARE": (0x146, 0x10B),
    "LOW TOM": (0x151, 0x115), "MID TOM": (0x15B, 0x11A),
    "HIGH TOM": (0x165, 0x124), "RIM SHOT": (0x13E, 0x107),
    "HAND CLAP": (0x142, 0x111), "COWBELL": (0x16A, 0x16A),
    "CLOSED HAT": (0x14C, 0x11F), "OPEN HAT": (0x156, 0x133),
    "CRASH": (0x15F, 0x129), "RIDE": (0x15F, 0x12E),
    "LOW CONGA": (0x176, 0x176), "MID CONGA": (0x172, 0x172),
    "HIGH CONGA": (0x16E, 0x16E), "MARACAS": (0x17A, 0x17A),
    "CLAVES": (0x17E, 0x17E),
}
PAN_ADDRESS = {
    "BASS DRUM": (0x13C, 0x105), "SNARE": (0x14A, 0x10F),
    "LOW TOM": (0x154, 0x118), "MID TOM": (0x15E, 0x11D),
    "HIGH TOM": (0x168, 0x127), "RIM SHOT": (0x140, 0x109),
    "HAND CLAP": (0x144, 0x113), "COWBELL": (0x16C, 0x16C),
    "CLOSED HAT": (0x14F, 0x122), "OPEN HAT": (0x159, 0x136),
    "CRASH": (0x163, 0x12C), "RIDE": (0x163, 0x131),
    "LOW CONGA": (0x178, 0x178), "MID CONGA": (0x174, 0x174),
    "HIGH CONGA": (0x170, 0x170), "MARACAS": (0x17C, 0x17C),
    "CLAVES": (0x180, 0x180),
}
# (label, physical control group, 808 controller, 909 controller)
CARD_CONTROLS = {
    "BASS DRUM": (("LEVEL", 1, None, None), ("TUNE", 2, 23, 76), ("ATTACK / TONE", 3, 24, 77), ("DECAY", 4, 25, 78)),
    "SNARE": (("LEVEL", 5, None, None), ("TUNE", 6, 29, 79), ("TONE", 7, 30, 80), ("SNAPPY", 8, 31, 81)),
    "LOW TOM": (("LEVEL", 9, None, None), ("TUNE", 10, 35, 85), ("DECAY", 11, 36, 86)),
    "MID TOM": (("LEVEL", 9, None, None), ("TUNE", 10, 40, 90), ("DECAY", 11, 41, 91)),
    "HIGH TOM": (("LEVEL", 9, None, None), ("TUNE", 10, 45, 95), ("DECAY", 11, 46, 96)),
    "RIM SHOT": (("LEVEL", 12, None, None), ("TUNE", 13, 48, 98)),
    "HAND CLAP": (("LEVEL", 12, None, None), ("TUNE", 13, 50, 100)),
    "COWBELL": (("LEVEL", 12, None, None), ("TUNE", 13, 53, 53)),
    "CLOSED HAT": (("LEVEL", 14, None, None), ("TUNE", 15, 55, 102), ("DECAY", 16, 56, 103)),
    "OPEN HAT": (("LEVEL", 14, None, None), ("TUNE", 15, 58, 104), ("DECAY", 16, 59, 113)),
    "CRASH": (("LEVEL", 17, None, None), ("TUNE / TONE", 18, 61, 115), ("DECAY", 19, 62, 116)),
    "RIDE": (("LEVEL", 17, None, None), ("TUNE / TONE", 18, 61, 118), ("DECAY", 19, 62, 119)),
    "LOW CONGA": (("LEVEL", 20, None, None), ("TUNE", 21, 65, 65)),
    "MID CONGA": (("LEVEL", 20, None, None), ("TUNE", 21, 68, 68)),
    "HIGH CONGA": (("LEVEL", 20, None, None), ("TUNE", 21, 71, 71)),
    "MARACAS": (("LEVEL", 20, None, None), ("TUNE", 21, 73, 73)),
    "CLAVES": (("LEVEL", 20, None, None), ("TUNE", 21, 75, 75)),
}
VOICE_NOTES = {
    "BASS DRUM": 36, "SNARE": 38, "LOW TOM": 41, "MID TOM": 45,
    "HIGH TOM": 48, "RIM SHOT": 37, "HAND CLAP": 39, "COWBELL": 56,
    "CLOSED HAT": 42, "OPEN HAT": 46, "CRASH": 49, "RIDE": 51,
    "LOW CONGA": 64, "MID CONGA": 63, "HIGH CONGA": 62,
    "MARACAS": 70, "CLAVES": 75,
}
OTHER_KIT_NOTES = {
    "BASS DRUM": 24, "RIM SHOT": 25, "SNARE": 26, "HAND CLAP": 27,
    "LOW TOM": 28, "MID TOM": 29, "CLOSED HAT": 30, "HIGH TOM": 31,
    "CRASH": 32, "OPEN HAT": 34,
}
# Voices per kit in the order of the panel (KIT_BLOCKS in tools/gui.py).
KITS = (
    ("808", ("BASS DRUM", "SNARE", "RIM SHOT", "LOW TOM", "MID TOM", "HIGH TOM", "COWBELL",
             "CLOSED HAT", "OPEN HAT", "CRASH", "HAND CLAP", "LOW CONGA", "MID CONGA",
             "HIGH CONGA", "MARACAS", "CLAVES")),
    ("909", ("BASS DRUM", "SNARE", "LOW TOM", "MID TOM", "HIGH TOM", "CLOSED HAT", "OPEN HAT",
             "CRASH", "RIDE", "RIM SHOT", "HAND CLAP")),
)


FRONT_CUT_VOICES = ("BASS DRUM", "SNARE", "LOW TOM", "MID TOM", "HIGH TOM")

# Panel geometry, as in tools/gui.py (KIT_BLOCKS, card_rects, card_knobs), so the plugin's
# knobs sit on the tick rings printed on tools/assets/plate.png.
KIT_BLOCKS = (
    ("808", 47, ((("BASS DRUM", 376), ("SNARE", 376), ("RIM SHOT", 184)),
                 (("LOW TOM", 248), ("MID TOM", 248), ("HIGH TOM", 248), ("COWBELL", 184)),
                 (("CLOSED HAT", 248), ("OPEN HAT", 248), ("CRASH", 248), ("HAND CLAP", 184)),
                 (("LOW CONGA", 184), ("MID CONGA", 184), ("HIGH CONGA", 184), ("MARACAS", 184), ("CLAVES", 184)))),
    ("909", 1023, ((("BASS DRUM", 301), ("SNARE", 301)),
                   (("LOW TOM", 198), ("MID TOM", 198), ("HIGH TOM", 198)),
                   (("CLOSED HAT", 198), ("OPEN HAT", 198), ("CRASH", 198)),
                   (("RIDE", 198), ("RIM SHOT", 198), ("HAND CLAP", 198)))),
)
CARD_GAP, CARD_TOP, CARD_H, CARD_TITLE_H, CARD_STRIP_H = 8, 161, 175, 27, 54
MAIN_R, MINI_R, HEADER_R = 20, 10, 27
MASTER_KNOB = (239, 76)


def card_rects():
    for kit, left, rows in KIT_BLOCKS:
        for row, cells in enumerate(rows):
            x = left
            for title, width in cells:
                yield kit, title, x, CARD_TOP + row * (CARD_H + CARD_GAP), width, CARD_H
                x += width + CARD_GAP


def card_knobs(x, y, w, h, title):
    main_top, main_bottom = y + CARD_TITLE_H, y + h - CARD_STRIP_H
    knob_y = main_top + (main_bottom - main_top - (2 * MAIN_R + 52)) // 2 + MAIN_R + 7
    count = len(CARD_CONTROLS[title])
    minis = 3 if title in FRONT_CUT_VOICES else 2
    return ([(int(x + w * (index + 0.5) / count), knob_y) for index in range(count)],
            [(int(x + w * (index + 0.5) / minis), y + h - CARD_STRIP_H + 21) for index in range(minis)])


RECTS = {(kit, title): (x, y, w, h) for kit, title, x, y, w, h in card_rects()}
# Bits of a program byte that each kind of control owns (bit 7 of a level or cut byte is a flag).
MASKS = {"controller": 0x7f, "level": 0x7f, "frontCut": 0x7f, "pan": 0x0f, "distortion": 0xf0}


def snake(text):
    return text.lower().replace(" ", "_")


def main(path, layout_path=None):
    controls, voices, seen = [], [], {}

    def add(kit_name, title, label, route, maximum, cc, address, x, y, radius):
        # No two controls may touch the same bits of the same program byte.
        for (other_address, other_mask), owner in seen.items():
            if other_address == address and other_mask & MASKS[route]:
                raise SystemExit(f"address {address:#x} ({route}) used by {owner} and {kit_name} {title} {label}")
        seen[(address, MASKS[route])] = f"{kit_name} {title} {label}"
        if address >= 0x188:
            raise SystemExit(f"address {address:#x} outside the program image")
        prefix = f"tr{kit_name}_{snake(title)}_" if title else ""
        name = f"{kit_name} {title.title()} {label.title()}" if title else label.title()
        controls.append((prefix + snake(label), name, label.title(), maximum, route, cc, address, x, y, radius))

    for kit_name, titles in KITS:
        kit = int(kit_name == "909")
        for title in titles:
            first = len(controls)
            card = RECTS[(kit_name, title)]
            main_knobs, mini_knobs = card_knobs(*card, title)
            if len(main_knobs) != len(CARD_CONTROLS[title]):
                raise SystemExit(f"{kit_name} {title}: knob count")
            for (x, y), (label, _group, cc808, cc909) in zip(main_knobs, CARD_CONTROLS[title]):
                label = label.split(" / ")[0 if kit else -1]
                if label == "LEVEL":
                    add(kit_name, title, label, "level", 127, 0, LEVEL_ADDRESS[title][kit], x, y, MAIN_R)
                else:
                    cc = cc909 if kit else cc808
                    if cc not in CC_ADDRESS:
                        raise SystemExit(f"{kit_name} {title} {label}: controller {cc} has no address")
                    add(kit_name, title, label, "controller", 127, cc, CC_ADDRESS[cc], x, y, MAIN_R)
            # Utility strip of the panel: Front Cut (bass drum, snare, toms), Pan, Distortion.
            # Each voice's Pan byte holds Output Set in its low nibble and Distortion in its
            # high nibble; the byte before it holds Note-Off in bit 7 and Front Cut in bits 0..6.
            pan = PAN_ADDRESS[title][kit]
            utility = []
            if title in FRONT_CUT_VOICES:
                utility.append(("FRONT CUT", "frontCut", 99, pan - 1))
            utility += [("PAN", "pan", 8, pan), ("DIST", "distortion", 15, pan)]
            if len(utility) != len(mini_knobs):
                raise SystemExit(f"{kit_name} {title}: utility knob count")
            for (x, y), (label, route, maximum, address) in zip(mini_knobs, utility):
                add(kit_name, title, label, route, maximum, 0, address, x, y, MINI_R)
            # Note that plays the voice while its kit is the General MIDI map kit, and while it is not.
            mapped = VOICE_NOTES[title]
            other = OTHER_KIT_NOTES.get(title, VOICE_NOTES[title])
            voices.append((title, int(kit_name), first, len(controls) - first, mapped, other, *card))
    voice_controls = len(controls)
    # The master volume pot sends controller 7; the firmware keeps its value at RAM 0x92.
    add("", "", "MASTER VOLUME", "controller", 127, 7, 0x92, *MASTER_KNOB, HEADER_R)
    ids = [c[0] for c in controls]
    if len(ids) != len(set(ids)):
        raise SystemExit("duplicate parameter ids")
    with open(path, "w") as out:
        out.write("// Generated by tools/gen_voice_table.py from the tables in tools/gui.py. Do not edit.\n")
        out.write("#pragma once\n#include <array>\n#include <cstdint>\n\n")
        out.write("enum class Route { controller, level, frontCut, pan, distortion };\n\n")
        out.write("struct Control {\n    const char* id;     // parameter id\n    const char* name;   // parameter name in the host\n"
                  "    const char* label;  // short name under the knob\n    int maximum;\n    Route route;\n"
                  "    uint8_t cc;         // controller number for Route::controller\n"
                  "    unsigned address;   // byte in controller RAM (program image, or 0x92 for master volume)\n"
                  "    int x, y, radius;   // knob centre and radius on the panel plate (1680 x 945)\n};\n\n")
        out.write("struct Voice {\n    const char* title;\n    int kit;            // 808 or 909\n    int firstControl;\n    int controlCount;\n"
                  "    int noteWhenMapped; // MIDI note while its kit is the General MIDI map kit\n"
                  "    int noteWhenOther;  // MIDI note while the other kit is\n"
                  "    int x, y, width, height;  // card on the panel plate\n};\n\n")
        out.write(f"// Voice controls first ({voice_controls}), then the master volume.\n")
        out.write(f"inline constexpr int voiceControlCount = {voice_controls};\n\n")
        out.write(f"inline constexpr std::array<Control, {len(controls)}> controls{{{{\n")
        for ident, name, label, maximum, route, cc, address, x, y, radius in controls:
            out.write(f'    {{"{ident}", "{name}", "{label}", {maximum}, Route::{route}, {cc}, {address:#x}, {x}, {y}, {radius}}},\n')
        out.write("}};\n\n")
        out.write(f"inline constexpr std::array<Voice, {len(voices)}> voices{{{{\n")
        for title, kit, first, count, mapped, other, x, y, w, h in voices:
            out.write(f'    {{"{title}", {kit}, {first}, {count}, {mapped}, {other}, {x}, {y}, {w}, {h}}},\n')
        out.write("}};\n")
    if layout_path:
        import json
        json.dump({"controls": [dict(zip(("id", "name", "label", "maximum", "route", "cc", "address", "x", "y", "radius"), c))
                                for c in controls],
                   "voices": [dict(zip(("title", "kit", "first", "count", "mapped", "other", "x", "y", "w", "h"), v))
                              for v in voices]}, open(layout_path, "w"), indent=1)
    print(f"{len(voices)} voices, {len(controls)} controls -> {path}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "plugin/VoiceTable.h",
         sys.argv[2] if len(sys.argv) > 2 else None)
