"""Generates the ambience and music for Ember Realms (games/realms/assets/audio).

Everything is synthesised from sine waves and filtered noise, so the game ships no third-party audio.
Every file is a seamless loop (its ends are cross-faded).
Run:  python3 tools/gen_realms_audio.py
"""
import os
import wave

import numpy as np
from scipy.signal import lfilter

RATE = 22050
OUT = os.path.join(os.path.dirname(__file__), "..", "games", "realms", "assets", "audio")
rng = np.random.default_rng(11)


def t(seconds):
    return np.arange(int(seconds * RATE)) / RATE


def lowpass(x, alpha):
    return lfilter([alpha], [1, alpha - 1], x)


def highpass(x, alpha):
    return x - lowpass(x, alpha)


def loop(x, fade=1.0):
    """Cross-fade the tail into the head so the sound repeats without a click."""
    n = int(fade * RATE)
    head, tail = x[:n].copy(), x[-n:]
    ramp = np.linspace(0, 1, n)
    out = x[:-n].copy()
    out[:n] = head * ramp + tail * (1 - ramp)
    return out


def save(name, x, peak=0.7):
    x = np.asarray(x, dtype=np.float64)
    m = np.max(np.abs(x)) or 1.0
    data = (x / m * peak * 32767).astype(np.int16)
    with wave.open(os.path.join(OUT, name), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(data.tobytes())
    print(f"{name}: {len(x) / RATE:.1f} s")


def place(out, start, sig):
    i = int(start * RATE) % len(out)
    j = min(len(out), i + len(sig))
    out[i:j] += sig[: j - i]


def wind(seconds):
    """Soft wind: brown-ish noise whose loudness swells slowly."""
    n = int(seconds * RATE)
    noise = lowpass(rng.standard_normal(n), 0.02)
    swell = 0.55 + 0.45 * np.sin(2 * np.pi * t(seconds) / 7.3) * np.sin(2 * np.pi * t(seconds) / 3.1 + 1)
    return noise * swell


def chirp(f0, f1, seconds):
    x = t(seconds)
    f = np.linspace(f0, f1, len(x))
    phase = 2 * np.pi * np.cumsum(f) / RATE
    e = np.sin(np.pi * x / seconds) ** 2
    return np.sin(phase) * e


def birdsong():
    """A few birds trading short phrases."""
    seconds = 24.0
    out = np.zeros(int(seconds * RATE))
    time = 0.5
    while time < seconds - 1.5:
        bird = rng.integers(3)
        if bird == 0:  # two-note whistle
            base = rng.uniform(2200, 2800)
            place(out, time, chirp(base, base * 1.25, 0.12) * 0.5)
            place(out, time + 0.18, chirp(base * 1.2, base * 0.9, 0.16) * 0.5)
        elif bird == 1:  # quick trill
            base = rng.uniform(3200, 4000)
            for k in range(rng.integers(5, 9)):
                place(out, time + k * 0.055, chirp(base, base * 1.1, 0.045) * 0.3)
        else:  # falling call
            base = rng.uniform(1800, 2300)
            place(out, time, chirp(base * 1.4, base, 0.3) * 0.4)
        time += rng.uniform(0.8, 2.6)
    return out


def meadow():
    seconds = 24.0
    return loop(wind(seconds + 1.0)[: int((seconds + 1.0) * RATE)] * 0.6 + np.pad(birdsong(), (0, RATE)) * 0.35)


def forest():
    seconds = 24.0
    n = int((seconds + 1.0) * RATE)
    leaves = highpass(rng.standard_normal(n), 0.15) * (0.4 + 0.6 * np.abs(np.sin(2 * np.pi * t(seconds + 1.0) / 5.0)))
    out = wind(seconds + 1.0) * 0.4 + lowpass(leaves, 0.3) * 0.25
    # an owl-ish hoot now and then, a woodpecker
    for start in (3.0, 14.5):
        for k, d in enumerate((0.35, 0.25, 0.5)):
            x = t(d)
            place(out, start + k * 0.45, np.sin(2 * np.pi * 380 * x) * np.sin(np.pi * x / d) ** 2 * 0.25)
    for start in (8.0, 19.0):
        for k in range(10):
            x = t(0.02)
            place(out, start + k * 0.06, rng.standard_normal(len(x)) * np.exp(-x * 200) * 0.5)
    birds = np.pad(birdsong(), (0, RATE)) * 0.2
    return loop(out + birds)


def river():
    seconds = 16.0
    n = int((seconds + 1.0) * RATE)
    rush = lowpass(rng.standard_normal(n), 0.25)
    rush = highpass(rush, 0.01)
    gurgle = np.zeros(n)
    for _ in range(160):  # bubbles: short rising blips
        d = rng.uniform(0.02, 0.06)
        f = rng.uniform(500, 1400)
        gurgle_sig = chirp(f, f * 1.6, d) * rng.uniform(0.1, 0.35)
        place(gurgle, rng.uniform(0, seconds), gurgle_sig)
    return loop(rush * (0.75 + 0.25 * np.sin(2 * np.pi * t(seconds + 1.0) / 4.0)) + gurgle)


def fire():
    seconds = 8.0
    n = int((seconds + 1.0) * RATE)
    roar = lowpass(rng.standard_normal(n), 0.04) * 0.6
    crackle = np.zeros(n)
    for _ in range(120):
        d = rng.uniform(0.003, 0.012)
        x = t(d)
        place(crackle, rng.uniform(0, seconds), rng.standard_normal(len(x)) * np.exp(-x * 400) * rng.uniform(0.3, 1.0))
    return loop(roar + highpass(crackle, 0.3))


def pluck(freq, seconds, bright=0.5):
    """Karplus-Strong string: sounds like a lute or harp."""
    n = int(seconds * RATE)
    period = int(RATE / freq)
    buf = rng.uniform(-1, 1, period)
    buf = lowpass(buf, bright)
    out = np.empty(n)
    for i in range(n):
        out[i] = buf[i % period]
        buf[i % period] = 0.497 * (buf[i % period] + buf[(i + 1) % period])
    return out * np.exp(-t(seconds) * 1.2)


def note(name):
    names = {"C": -9, "D": -7, "E": -5, "F": -4, "G": -2, "A": 0, "B": 2}
    pitch = names[name[0]]
    if "#" in name:
        pitch += 1
    octave = int(name[-1])
    return 440.0 * 2 ** ((pitch + 12 * (octave - 4)) / 12)


def town_music():
    """A gentle 3/4 tavern tune in D dorian: lute melody over a plucked bass and a soft drone."""
    beat = 0.42
    bars = [
        # (melody notes per beat; '-' holds, '.' rests), bass root
        ("D5 E5 F5", "D3"), ("A5 - G5", "D3"), ("F5 E5 D5", "C3"), ("E5 - -", "C3"),
        ("F5 G5 A5", "A#2"), ("C6 - A5", "A#2"), ("G5 F5 E5", "C3"), ("D5 - -", "D3"),
        ("A4 D5 E5", "D3"), ("F5 - E5", "D3"), ("D5 C5 A4", "C3"), ("C5 - -", "C3"),
        ("A#4 C5 D5", "A#2"), ("F5 - E5", "A2"), ("D5 C#5 E5", "A2"), ("D5 - -", "D3"),
    ]
    seconds = len(bars) * 3 * beat
    out = np.zeros(int((seconds + 2.5) * RATE))
    time = 0.0
    for melody, root in bars:
        place(out, time, pluck(note(root), 3 * beat + 0.6, 0.3) * 0.55)
        place(out, time + 2 * beat, pluck(note(root) * 1.5, beat + 0.4, 0.3) * 0.25)  # the fifth
        for k, tok in enumerate(melody.split()):
            if tok in ("-", "."):
                continue
            hold = 1
            rest = melody.split()[k + 1 :]
            for r in rest:
                if r == "-":
                    hold += 1
                else:
                    break
            place(out, time + k * beat, pluck(note(tok), hold * beat + 0.8, 0.6) * 0.6)
        time += 3 * beat
    # a soft drone on D and A
    x = t(len(out) / RATE)
    drone = (np.sin(2 * np.pi * note("D3") * x) + 0.6 * np.sin(2 * np.pi * note("A3") * x)) * 0.06
    drone *= 0.8 + 0.2 * np.sin(2 * np.pi * x / 6.0)
    full = out + drone
    # wrap the ringing tail onto the start, so the loop is seamless
    n = int(seconds * RATE)
    looped = full[:n].copy()
    tail = full[n:]
    looped[: len(tail)] += tail
    return looped


def chime():
    """Region banner: a soft rising arpeggio."""
    out = np.zeros(int(2.2 * RATE))
    for k, n in enumerate(("D5", "F5", "A5", "D6")):
        place(out, k * 0.11, pluck(note(n), 1.8, 0.8) * (0.7 - k * 0.08))
    return out


def drum(seconds, freq=70.0):
    x = t(seconds)
    body = np.sin(2 * np.pi * freq * x * (1 + 0.6 * np.exp(-x * 30))) * np.exp(-x * 9)
    slap = rng.standard_normal(len(x)) * np.exp(-x * 60) * 0.4
    return body + lowpass(slap, 0.3)


def battle_start():
    """Two drum hits and a rising minor stab: something wants a fight."""
    out = np.zeros(int(2.0 * RATE))
    place(out, 0.0, drum(0.6) * 0.9)
    place(out, 0.18, drum(0.6, 62) * 0.8)
    for k, n in enumerate(("D4", "F4", "A4", "C5")):
        place(out, 0.36 + k * 0.03, pluck(note(n), 1.5, 0.9) * 0.45)
        place(out, 0.36 + k * 0.03, pluck(note(n) / 2, 1.5, 0.7) * 0.3)
    return out


def victory():
    """A short major fanfare on plucked strings."""
    out = np.zeros(int(2.6 * RATE))
    seq = [("D5", 0.0), ("F#5", 0.12), ("A5", 0.24), ("D6", 0.42), ("A5", 0.66), ("D6", 0.78)]
    for n, start in seq:
        place(out, start, pluck(note(n), 1.6, 0.85) * 0.6)
    for n in ("D4", "A4", "F#5"):  # the final chord
        place(out, 0.78, pluck(note(n), 1.8, 0.6) * 0.35)
    place(out, 0.0, drum(0.5, 80) * 0.4)
    place(out, 0.78, drum(0.6, 70) * 0.5)
    return out


def swing():
    x = t(0.3)
    n = rng.standard_normal(len(x))
    sweep = np.sin(np.pi * x / 0.3) ** 2
    return highpass(lowpass(n, 0.25), 0.05) * sweep


def hit():
    x = t(0.35)
    thud = np.sin(2 * np.pi * 95 * x * (1 + 0.8 * np.exp(-x * 40))) * np.exp(-x * 16)
    crack = lowpass(rng.standard_normal(len(x)), 0.5) * np.exp(-x * 45) * 0.8
    return thud + crack


def spell():
    x = t(0.7)
    f = 500 + 1400 * (x / 0.7) ** 2
    zap = np.sin(2 * np.pi * np.cumsum(f) / RATE) * np.exp(-x * 3) * (0.6 + 0.4 * np.sin(2 * np.pi * 30 * x))
    return zap + highpass(rng.standard_normal(len(x)), 0.3) * np.exp(-x * 8) * 0.15


def heal():
    out = np.zeros(int(1.4 * RATE))
    for k, n in enumerate(("A5", "C#6", "E6", "A6")):
        x = t(0.9)
        place(out, k * 0.09, np.sin(2 * np.pi * note(n) * x) * np.exp(-x * 5) * 0.5)
    return out


def bones():
    out = np.zeros(int(1.0 * RATE))
    for k in range(9):
        x = t(0.05)
        f = rng.uniform(700, 1800)
        place(out, 0.05 + k * rng.uniform(0.05, 0.09), np.sin(2 * np.pi * f * x) * np.exp(-x * 90) * rng.uniform(0.4, 1.0))
    place(out, 0.0, hit() * 0.6)
    return out


def your_turn():
    out = np.zeros(int(0.9 * RATE))
    place(out, 0.0, pluck(note("A5"), 0.6, 0.9) * 0.6)
    place(out, 0.12, pluck(note("D6"), 0.7, 0.9) * 0.6)
    return out


def defeat():
    out = np.zeros(int(3.0 * RATE))
    for k, n in enumerate(("D5", "C5", "A#4", "A4", "D4")):
        place(out, k * 0.32, pluck(note(n), 1.6, 0.6) * 0.6)
    place(out, 0.0, drum(0.6, 55) * 0.5)
    return out


def battle_loop():
    """The battle screen's music: a driving 6/8 in D minor, bass and drums under a plucked tune."""
    beat = 0.19  # eighth notes, ~105 bpm in dotted quarters
    melody = ["D5", ".", "F5", "E5", ".", "D5", "A4", ".", "C5", "D5", ".", ".",
              "F5", ".", "G5", "A5", ".", "G5", "F5", ".", "E5", "D5", ".", ".",
              "A5", ".", "A5", "A#5", ".", "A5", "G5", ".", "F5", "E5", ".", "C5",
              "D5", ".", "E5", "F5", ".", "E5", "D5", ".", "C#5", "D5", ".", "."]
    roots = ["D3", "D3", "A#2", "C3", "D3", "D3", "A2", "A2"]  # one per bar of 6 eighths
    bars = len(melody) // 6
    seconds = bars * 6 * beat * 2  # the tune twice: the second time an octave down, harder drums
    out = np.zeros(int((seconds + 2.0) * RATE))
    for rep_ in range(2):
        base = rep_ * bars * 6 * beat
        for bar in range(bars):
            t0 = base + bar * 6 * beat
            root = note(roots[bar % len(roots)])
            for k in (0, 3):  # bass on each dotted beat
                place(out, t0 + k * beat, pluck(root, 3 * beat + 0.3, 0.35) * 0.5)
            place(out, t0, drum(0.4, 60) * 0.55)
            place(out, t0 + 3 * beat, drum(0.4, 75) * (0.5 if rep_ else 0.35))
            if rep_:
                place(out, t0 + 5 * beat, drum(0.25, 90) * 0.3)
            for k in range(6):
                tok = melody[bar * 6 + k]
                if tok == ".":
                    continue
                f = note(tok) / (2 if rep_ else 1)
                place(out, t0 + k * beat, pluck(f, 2 * beat + 0.5, 0.7) * 0.5)
    x = np.arange(len(out)) / RATE
    drone = np.sin(2 * np.pi * note("D2") * x) * 0.05 + np.sin(2 * np.pi * note("A2") * x) * 0.03
    full = out + drone
    n = int(seconds * RATE)
    looped = full[:n].copy()
    looped[: len(full) - n] += full[n:]
    return looped


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    save("meadow_loop.wav", meadow(), 0.6)
    save("forest_loop.wav", forest(), 0.6)
    save("river_loop.wav", river(), 0.6)
    save("fire_loop.wav", fire(), 0.6)
    save("town_music.wav", town_music(), 0.6)
    save("region_chime.wav", chime(), 0.6)
    save("battle_start.wav", battle_start(), 0.7)
    save("victory.wav", victory(), 0.65)
    save("battle_loop.wav", battle_loop(), 0.6)
    save("swing.wav", swing(), 0.5)
    save("hit.wav", hit(), 0.7)
    save("spell.wav", spell(), 0.5)
    save("heal.wav", heal(), 0.5)
    save("bones.wav", bones(), 0.7)
    save("your_turn.wav", your_turn(), 0.5)
    save("defeat.wav", defeat(), 0.6)
