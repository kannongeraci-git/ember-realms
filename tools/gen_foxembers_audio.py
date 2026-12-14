"""Generates the sound effects and music for Fox & Embers (games/foxembers/assets/audio).

Everything is synthesised from sine waves and filtered noise, so the game ships no third-party audio.
Run:  python3 tools/gen_foxembers_audio.py
"""
import os
import wave

import numpy as np

RATE = 22050
OUT = os.path.join(os.path.dirname(__file__), "..", "games", "foxembers", "assets", "audio")
rng = np.random.default_rng(7)


def t(seconds):
    return np.arange(int(seconds * RATE)) / RATE


def env(n, attack, release):
    """Attack/decay envelope in seconds over n samples."""
    e = np.ones(n)
    a = max(1, int(attack * RATE))
    r = max(1, int(release * RATE))
    e[:a] = np.linspace(0, 1, a)
    e[-r:] *= np.linspace(1, 0, r)
    return e


def tone(freq, seconds, decay=4.0, harmonics=(1.0, 0.3, 0.12)):
    x = t(seconds)
    s = sum(a * np.sin(2 * np.pi * freq * (i + 1) * x) for i, a in enumerate(harmonics))
    return s * np.exp(-decay * x)


def lowpass(x, alpha):
    y = np.empty_like(x)
    acc = 0.0
    for i, v in enumerate(x):
        acc += alpha * (v - acc)
        y[i] = acc
    return y


def save(name, x, peak=0.8):
    x = np.asarray(x, dtype=np.float64)
    m = np.max(np.abs(x)) or 1.0
    data = (x / m * peak * 32767).astype(np.int16)
    with wave.open(os.path.join(OUT, name), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(data.tobytes())
    print(f"{name}: {len(x) / RATE:.2f} s")


def mix(length, *parts):
    out = np.zeros(int(length * RATE))
    for start, sig in parts:
        i = int(start * RATE)
        j = min(len(out), i + len(sig))
        out[i:j] += sig[: j - i]
    return out


os.makedirs(OUT, exist_ok=True)

# Ember pickup: a bright two-note sparkle.
save("pickup.wav", mix(0.6, (0.0, tone(1046.5, 0.5, 7)), (0.06, tone(1568.0, 0.5, 6) * 0.8)), 0.6)

# Torch running low: a soft double tick, like a heartbeat.
tick = tone(220, 0.12, 30, (1.0, 0.5)) + lowpass(rng.normal(0, 1, int(0.12 * RATE)), 0.2) * np.exp(-40 * t(0.12)) * 0.3
save("low_torch.wav", mix(0.5, (0.0, tick), (0.18, tick * 0.7)), 0.7)

# Shrine ignites: a rising whoosh with a warm chord on top.
n = int(1.8 * RATE)
whoosh = lowpass(rng.normal(0, 1, n), 0.08) * np.sin(np.linspace(0, np.pi, n)) ** 2
chord = sum(tone(f, 1.8, 1.5) for f in (261.6, 329.6, 392.0, 523.3)) * env(n, 0.4, 0.6)
save("ignite.wav", whoosh * 1.2 + chord * 0.35, 0.8)

# Win: a little ascending fanfare.
notes = [(0.0, 523.3), (0.15, 659.3), (0.3, 784.0), (0.45, 1046.5), (0.75, 784.0), (0.9, 1046.5)]
save("win.wav", mix(2.4, *[(s, tone(f, 1.4 if i == len(notes) - 1 else 0.5, 2.5 if i == len(notes) - 1 else 5)) for i, (s, f) in enumerate(notes)]), 0.7)

# Lose: a slow falling minor phrase.
notes = [(0.0, 440.0), (0.35, 415.3), (0.7, 349.2), (1.05, 293.7)]
save("lose.wav", mix(2.6, *[(s, tone(f, 1.4, 2.2, (1.0, 0.2))) for s, f in notes]), 0.6)

# Hit by a warden: a dull thump with a buzz.
x = t(0.35)
save("hurt.wav", np.sin(2 * np.pi * 90 * x * (1 - 0.5 * x)) * np.exp(-9 * x) + 0.3 * np.sign(np.sin(2 * np.pi * 60 * x)) * np.exp(-14 * x), 0.8)

# Fell off: a falling whistle.
x = t(0.7)
save("fall.wav", np.sin(2 * np.pi * np.cumsum(900 - 700 * x / 0.7) / RATE) * env(len(x), 0.02, 0.3) * 0.8, 0.6)

# Night ambience (loops): wind + crickets.
length = 8.0
n = int(length * RATE)
wind = lowpass(rng.normal(0, 1, n), 0.01)
wind *= 0.6 + 0.4 * np.sin(2 * np.pi * np.arange(n) / n * 2)  # whole cycles, so it loops
crickets = np.zeros(n)
x = t(length)
for start in np.arange(0.0, length - 0.3, 0.37):
    if rng.random() < 0.65:
        i = int(start * RATE)
        chirp = np.sin(2 * np.pi * 4400 * t(0.06)) * (np.sin(2 * np.pi * 45 * t(0.06)) > 0) * env(int(0.06 * RATE), 0.005, 0.02)
        crickets[i:i + len(chirp)] += chirp * rng.uniform(0.2, 0.5)
fade = int(0.05 * RATE)
loop = wind / np.max(np.abs(wind)) * 0.6 + crickets * 0.35
loop[:fade] *= np.linspace(0, 1, fade) * 0.5 + 0.5
loop[-fade:] *= np.linspace(1, 0, fade) * 0.5 + 0.5
save("night_loop.wav", loop, 0.5)

# Music (loops, 32 s): slow pad chords with a gentle plucked melody, A minor.
bar = 4.0
chords = [(220.0, 261.6, 329.6), (174.6, 220.0, 261.6), (130.8, 164.8, 196.0), (196.0, 246.9, 293.7)] * 2
length = bar * len(chords)
n = int(length * RATE)
music = np.zeros(n)
for k, chord in enumerate(chords):
    seg = t(bar)
    pad = sum(np.sin(2 * np.pi * f * seg) + 0.3 * np.sin(2 * np.pi * f * 2.003 * seg) for f in chord)
    pad *= env(len(seg), 1.2, 1.4)
    i = int(k * bar * RATE)
    music[i:i + len(seg)] += pad * 0.16
melody = [659.3, 587.3, 523.3, 493.9, 523.3, 440.0, 493.9, 392.0, 440.0, 523.3, 587.3, 659.3, 587.3, 523.3, 493.9, 440.0]
for k, f in enumerate(melody):
    note = tone(f, 1.6, 2.8, (1.0, 0.25, 0.05))
    i = int(k * 2.0 * RATE)
    j = min(n, i + len(note))
    music[i:j] += note[: j - i] * 0.22
music = lowpass(music, 0.35)
save("music_loop.wav", music, 0.55)
