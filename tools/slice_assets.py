#!/usr/bin/env python3
"""Cut the plugin's images out of the panel artwork (rectangles as in tools/assets/skin.json).

Writes plugin/assets: the knob filmstrips (128 frames each), the GM and HIT buttons, the LEDs,
the display segments, and the plate with the parts the plugin leaves out painted over.
Needs Pillow. Run from the repository root:
    python3 tools/slice_assets.py tools/assets/plate.png tools/assets/sprites.png plugin/assets
"""
import sys
from PIL import Image
plate_path, atlas_path, out = sys.argv[1:4]
atlas = Image.open(atlas_path).convert("RGBA")

def crop(x, y, w, h):
    return atlas.crop((x, y, x + w, y + h))

def strip(size, rows, start_x, wrap=2048):
    """128 knob frames packed row by row from start_x on the given row y values."""
    frames, x, row = [], start_x, 0
    for _ in range(128):
        if x + size > wrap:
            x, row = 0, row + 1
        frames.append(crop(x, rows[row], size, size))
        x += size
    image = Image.new("RGBA", (size, size * 128))
    for i, frame in enumerate(frames):
        image.paste(frame, (0, i * size))
    return image

# Frame positions checked against skin.json: knob27:35 at (0,58), knob20:35 at (0,286),
# knob20:127 at (0,374), knob10:37 at (0,479), knob10:122 at (0,503).
strip(58, (0, 58, 116, 174), 0).save(f"{out}/knob27.png")
strip(44, (232, 286, 330, 374), 484).save(f"{out}/knob20.png")
strip(24, (451, 479, 503), 1150).save(f"{out}/knob10.png")
for name, (x, y, w, h) in {
    "gm_plain_0": (44, 374, 70, 36), "gm_plain_1": (114, 374, 70, 36),
    "gm_lit_0": (184, 374, 70, 36), "gm_lit_1": (254, 374, 70, 36),
    "hit_red_0": (688, 451, 38, 26), "hit_red_1": (726, 451, 38, 26),
    "led_green": (480, 451, 28, 28), "led_red": (508, 451, 28, 28),
    "seg_a": (1754, 174, 44, 54), "seg_b": (1930, 174, 44, 54), "seg_c": (0, 232, 44, 54),
    "seg_d": (1842, 174, 44, 54), "seg_e": (1974, 174, 44, 54), "seg_f": (1886, 174, 44, 54),
    "seg_g": (1798, 174, 44, 54),
}.items():
    crop(x, y, w, h).save(f"{out}/{name}.png")

# The plate without what the plugin leaves out: the five mode LEDs and the compressor and
# reverb knobs. Each is covered with a piece of empty header from the same row.
plate = Image.open(plate_path).convert("RGB")
def cover(box, source_x):
    x0, y0, x1, y1 = box
    plate.paste(plate.crop((source_x, y0, source_x + x1 - x0, y1)), (x0, y0))
cover((604, 32, 630, 120), 660)        # mode LEDs (616, 42..110)
cover((1428, 44, 1560, 128), 950)      # COMP and REVERB knobs (1463, 84) and (1527, 84)
plate.save(f"{out}/plate.png", optimize=True)
