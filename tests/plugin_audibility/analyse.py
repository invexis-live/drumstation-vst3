"""Does each control change the sound? Onset-aligned features, compared against the spread
between three factory takes of the same voice."""
import collections
import pathlib
import sys

import numpy as np

RATE = 44100
takes = pathlib.Path(sys.argv[1])


def load(path):
    data = np.fromfile(path, dtype="<f4").reshape(-1, 2)
    return data


def features(stereo):
    mono = stereo.sum(axis=1)
    peak = np.abs(mono).max()
    if peak < 1e-6:
        return None
    onset = int(np.argmax(np.abs(mono) > 0.05 * peak))
    seg = np.zeros(int(0.45 * RATE))
    part = mono[onset:onset + len(seg)]
    seg[:len(part)] = part
    def rms(a, b):
        x = seg[int(a * RATE):int(b * RATE)]
        return float(np.sqrt(np.mean(x * x)) + 1e-9)
    env = np.sqrt(np.convolve(seg * seg, np.ones(441) / 441, mode="same"))
    above = np.nonzero(env > 0.1 * env.max())[0]
    length = float(above[-1] / RATE) if len(above) else 0.0
    head = seg[:int(0.2 * RATE)] * np.hanning(int(0.2 * RATE))
    spec = np.abs(np.fft.rfft(head, 1 << 15))
    freqs = np.fft.rfftfreq(1 << 15, 1 / RATE)
    centroid = float((spec * freqs).sum() / (spec.sum() + 1e-12))
    band = (freqs > 25) & (freqs < 5000)
    pitch = float(freqs[band][np.argmax(spec[band])])
    edges = np.geomspace(30, 16000, 25)
    bands = np.array([spec[(freqs >= lo) & (freqs < hi)].sum() for lo, hi in zip(edges[:-1], edges[1:])])
    bands = 20 * np.log10(bands + 1e-6)
    l, r = stereo[:, 0], stereo[:, 1]
    balance = float((np.sum(r * r) - np.sum(l * l)) / (np.sum(r * r) + np.sum(l * l) + 1e-12))
    return dict(onset=onset / RATE * 1000, rms=rms(0, 0.45), attack=rms(0, 0.02), tail=rms(0.06, 0.4),
                length=length * 1000, centroid=centroid, pitch=pitch, bands=bands, balance=balance)


# feature: (kind, minimum relative or absolute change)
TESTS = {"rms": ("ratio", 0.15), "attack": ("ratio", 0.2), "tail": ("ratio", 0.25), "length": ("abs", 15.0),
         "onset": ("abs", 5.0), "centroid": ("ratio", 0.05), "pitch": ("ratio", 0.03), "balance": ("abs", 0.2)}


def verdict(base, test):
    if test is None:
        return ["silent"]
    reasons = []
    for name, (kind, minimum) in TESTS.items():
        values = np.array([b[name] for b in base])
        mean, spread = values.mean(), values.max() - values.min()
        delta = test[name] - mean
        if kind == "ratio":
            change = abs(delta) / (abs(mean) + 1e-9)
            noise = spread / (abs(mean) + 1e-9)
        else:
            change, noise = abs(delta), spread
        if change > max(minimum, 2.0 * noise):
            reasons.append(f"{name} {mean:.4g}->{test[name]:.4g}")
    base_bands = np.array([b["bands"] for b in base])
    noise_db = np.abs(base_bands - base_bands.mean(axis=0)).mean(axis=1).max()
    dist = np.abs(test["bands"] - base_bands.mean(axis=0)).mean()
    if dist > max(1.5, 2.5 * noise_db):
        reasons.append(f"spectrum {dist:.1f} dB")
    return reasons


groups = collections.defaultdict(dict)
for f in sorted(takes.glob("*.f32")):
    stem, rest = f.stem.split("__", 1)
    groups[stem][rest] = features(load(f))

clear, unclear = 0, []
for stem, entries in groups.items():
    base = [entries[k] for k in ("base0", "base1", "base2")]
    print(f"{stem}: onset jitter {max(b['onset'] for b in base) - min(b['onset'] for b in base):.1f} ms, "
          f"pitch {base[0]['pitch']:.0f} Hz, centroid {base[0]['centroid']:.0f} Hz")
    for name, test in entries.items():
        if name.startswith("base"):
            continue
        reasons = verdict(base, test)
        ok = bool(reasons)
        clear += ok
        if not ok:
            unclear.append(f"{stem} {name}")
        print(f"    {name:24s} {'changes: ' + '; '.join(reasons) if ok else '<-- NO CLEAR CHANGE'}")
print(f"\ncontrols that clearly change the sound: {clear}, without a clear change: {len(unclear)}")
for u in unclear:
    print("   ", u)
