"""Sample sounds for the Music folder, synthesized from scratch (no recordings).

Kestrel Theme.wav  - a short original tune: melody, chords, bass and drums
Arcade Loop.wav    - an 8-bit chiptune loop (8-bit, 11 kHz: shows the old format works)
Chimes.wav         - Kestrel's start-up chime as a file
"""
import math
import random
import struct


def wav(samples, rate, bits=16):
    if bits == 16:
        data = b"".join(struct.pack("<h", max(-32768, min(32767, int(s * 32767)))) for s in samples)
    else:
        data = bytes(max(0, min(255, int(128 + s * 127))) for s in samples)
    fmt = struct.pack("<HHIIHH", 1, 1, rate, rate * bits // 8, bits // 8, bits)
    return (b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE" + b"fmt " + struct.pack("<I", 16) + fmt
            + b"data" + struct.pack("<I", len(data)) + data)


NOTES = {"C": -9, "D": -7, "E": -5, "F": -4, "G": -2, "A": 0, "B": 2}


def freq(name):
    if name == "-":
        return 0
    n, octave = name[:-1], int(name[-1])
    semi = NOTES[n[0]] + (1 if "#" in n else 0) - (1 if n.endswith("b") else 0)
    return 440.0 * 2 ** ((semi + (octave - 4) * 12) / 12)


def theme():
    rate, bpm = 22050, 112
    beat = 60 / bpm
    melody = [("E5", 1), ("G5", 1), ("A5", 1), ("G5", .5), ("E5", .5), ("D5", 1), ("E5", 1), ("C5", 2),
              ("E5", 1), ("G5", 1), ("A5", 1), ("C6", 1), ("B5", 1), ("G5", 1), ("A5", 2),
              ("A5", 1), ("C6", 1), ("B5", 1), ("G5", .5), ("E5", .5), ("F5", 1), ("E5", 1), ("D5", 2),
              ("E5", 1), ("G5", 1), ("D5", 1), ("B4", 1), ("C5", 4)]
    chords = [["C4", "E4", "G4"], ["A3", "C4", "E4"], ["F3", "A3", "C4"], ["G3", "B3", "D4"],
              ["F3", "A3", "C4"], ["C4", "E4", "G4"], ["G3", "B3", "D4"], ["C4", "E4", "G4"]]
    bass = ["C3", "A2", "F2", "G2", "F2", "C3", "G2", "C3"]
    bars = 8
    total = int(rate * beat * 4 * bars) + rate
    out = [0.0] * total

    def add(start, dur, f, vol, shape, decay=3.0):
        n0, n = int(start * rate), int(dur * rate)
        for i in range(n):
            if n0 + i >= total:
                break
            t = i / rate
            env = min(1.0, t / 0.01) * math.exp(-decay * t) * min(1.0, (n - i) / (0.03 * rate))
            ph = f * t
            if shape == "lead":
                vib = 1 + 0.004 * math.sin(2 * math.pi * 5.5 * t)
                ph *= vib
                s = 0.6 * (2 * abs(2 * (ph % 1) - 1) - 1) + 0.4 * (1 if ph % 1 < 0.5 else -1) * 0.5
            elif shape == "pad":
                s = math.sin(2 * math.pi * ph) + 0.3 * math.sin(4 * math.pi * ph)
            else:
                s = 2 * abs(2 * (ph % 1) - 1) - 1
            out[n0 + i] += s * vol * env

    t = 0.0
    for note, d in melody:
        if note != "-":
            add(t, d * beat * 0.95, freq(note), 0.28, "lead", 1.2)
        t += d * beat
    for b in range(bars):
        for k in (0, 2):
            for note in chords[b]:
                add((b * 4 + k) * beat, 2 * beat, freq(note), 0.06, "pad", 0.8)
        for k in range(4):
            add((b * 4 + k) * beat, beat * 0.9, freq(bass[b]), 0.22, "bass", 2.5)
    rnd = random.Random(7)
    for b in range(bars):
        for k in range(8):                                   # hi-hat on eighths
            n0 = int((b * 4 + k / 2) * beat * rate)
            for i in range(int(0.04 * rate)):
                if n0 + i < total:
                    out[n0 + i] += (rnd.random() * 2 - 1) * 0.05 * math.exp(-90 * i / rate)
        for k in (0, 2):                                     # kick on beats 1 and 3
            n0 = int((b * 4 + k) * beat * rate)
            ph = 0.0
            for i in range(int(0.15 * rate)):
                tt = i / rate
                ph += (50 + 90 * math.exp(-30 * tt)) / rate
                if n0 + i < total:
                    out[n0 + i] += math.sin(2 * math.pi * ph) * 0.35 * math.exp(-18 * tt)
    peak = max(abs(s) for s in out) or 1
    return wav([s / peak * 0.85 for s in out], rate)


def arcade():
    rate = 11025
    step = 0.125
    seq = ["C5", "E5", "G5", "C6", "A4", "C5", "E5", "A5", "F4", "A4", "C5", "F5", "G4", "B4", "D5", "G5"]
    bass = ["C3", "A2", "F2", "G2"]
    out = []
    for rep in range(4):
        for i, note in enumerate(seq):
            f, fb = freq(note), freq(bass[i // 4])
            for k in range(int(step * rate)):
                t = k / rate
                lead = 1 if (f * t) % 1 < 0.25 else -1
                b = 1 if (fb * t) % 1 < 0.5 else -1
                env = math.exp(-6 * t)
                out.append(0.35 * lead * env + 0.25 * b)
    return wav(out, rate, bits=8)


def chimes():
    rate = 22050
    total = int(rate * 2.2)
    out = [0.0] * total
    for i, n in enumerate(["G4", "C5", "E5", "G5", "C6"]):
        f, start, dur = freq(n), i * 0.13, 1.1 - i * 0.08
        for k in range(int(dur * rate)):
            t = k / rate
            idx = int(start * rate) + k
            if idx < total:
                tri = 2 * abs(2 * ((f * t) % 1) - 1) - 1
                out[idx] += tri * 0.25 * (1 - t / dur) ** 2
    for n in ("C4", "C5"):
        f = freq(n)
        for k in range(int(1.4 * rate)):
            t = k / rate
            idx = int(0.52 * rate) + k
            if idx < total:
                out[idx] += math.sin(2 * math.pi * f * t) * 0.18 * (1 - t / 1.4) ** 2
    return wav(out, rate)


def all_sounds():
    return {"Kestrel Theme.wav": theme(), "Arcade Loop.wav": arcade(), "Chimes.wav": chimes()}
