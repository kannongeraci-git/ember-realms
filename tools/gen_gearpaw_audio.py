#!/usr/bin/env python3
"""Synthesize Gearpaw's sound effects (no samples, no licences needed). No music, by choice.

    python3 tools/gen_gearpaw_audio.py            -> games/gearpaw/assets/audio/*.wav

Everything is built from sine/square/noise with envelopes. Tweak a function and re-run.
"""
import os, wave
import numpy as np

SR = 22050
OUT = os.path.join(os.path.dirname(__file__), "..", "games", "gearpaw", "assets", "audio")
rng = np.random.default_rng(7)


def t(sec):
    return np.arange(int(SR * sec)) / SR


def env(n, attack=0.005, decay=None, curve=4.0):
    x = np.arange(n) / SR
    a = np.clip(x / max(attack, 1e-4), 0, 1)
    dur = n / SR
    d = np.exp(-curve * x / (decay or dur))
    return a * d


def noise(sec):
    return rng.uniform(-1, 1, int(SR * sec))


def lowpass(x, cutoff):
    a = np.exp(-2 * np.pi * cutoff / SR)
    y = np.zeros_like(x)
    acc = 0.0
    for i, v in enumerate(x):
        acc = (1 - a) * v + a * acc
        y[i] = acc
    return y


def highpass(x, cutoff):
    return x - lowpass(x, cutoff)


def sweep(f0, f1, sec, shape=np.sin):
    tt = t(sec)
    f = f0 * (f1 / f0) ** (tt / sec)
    ph = 2 * np.pi * np.cumsum(f) / SR
    return shape(ph)


def square(ph):
    return np.sign(np.sin(ph)) * 0.6


def tone(freq, sec, shape=np.sin):
    return shape(2 * np.pi * freq * t(sec))


def metal(freq, sec, decay=0.3):
    """Inharmonic partials: clangs and bells."""
    out = np.zeros(int(SR * sec))
    for ratio, amp in ((1.0, 1.0), (2.76, 0.6), (5.4, 0.4), (8.93, 0.25)):
        out += amp * np.sin(2 * np.pi * freq * ratio * t(sec)) * env(len(out), 0.001, decay / ratio ** 0.5)
    return out / 2.2


def mix(*parts):
    n = max(len(p) for p in parts)
    out = np.zeros(n)
    for p in parts:
        out[:len(p)] += p
    return out


def save(name, x, gain=0.9):
    x = np.asarray(x, float)
    peak = np.max(np.abs(x)) or 1.0
    x = np.clip(x / peak * gain, -1, 1)
    fade = min(len(x), int(0.004 * SR))
    x[-fade:] *= np.linspace(1, 0, fade)
    os.makedirs(OUT, exist_ok=True)
    with wave.open(os.path.join(OUT, name + ".wav"), "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
        w.writeframes((x * 32767).astype("<i2").tobytes())


# --- Effects -----------------------------------------------------------------------------------
save("jump", sweep(260, 620, 0.16, square) * env(int(SR * 0.16), 0.003, 0.16, 3), 0.55)
save("land", lowpass(noise(0.12), 500) * env(int(SR * 0.12), 0.001, 0.06) + 0.6 * tone(70, 0.12) * env(int(SR * 0.12), 0.001, 0.05), 0.7)
whoosh = lambda sec, cut: lowpass(highpass(noise(sec), 300), cut) * np.sin(np.linspace(0, np.pi, int(SR * sec))) ** 2
save("punch1", mix(whoosh(0.14, 2500), 0.5 * metal(900, 0.12, 0.05)), 0.7)
save("punch2", mix(whoosh(0.2, 1800), 0.6 * sweep(500, 180, 0.2) * env(int(SR * 0.2), 0.01, 0.2)), 0.75)
save("punch3", mix(whoosh(0.32, 1400), 0.8 * sweep(300, 90, 0.32) * env(int(SR * 0.32), 0.02, 0.3), 0.4 * metal(400, 0.32, 0.2)), 0.85)
save("hit", mix(lowpass(noise(0.18), 1200) * env(int(SR * 0.18), 0.001, 0.05), metal(620, 0.3, 0.18), 0.8 * tone(90, 0.15) * env(int(SR * 0.15), 0.001, 0.06)), 0.85)
save("scrap", mix(lowpass(noise(0.7), 900) * env(int(SR * 0.7), 0.002, 0.35), metal(330, 0.7, 0.4), 0.7 * metal(870, 0.5, 0.25),
                  np.concatenate([np.zeros(int(SR * 0.12)), 0.6 * metal(1300, 0.4, 0.15)])), 0.9)
save("gear", mix(tone(1320, 0.09) * env(int(SR * 0.09), 0.002, 0.09), np.concatenate([np.zeros(int(SR * 0.06)), tone(1760, 0.25) * env(int(SR * 0.25), 0.002, 0.2)])), 0.5)
save("hurt", mix(sweep(520, 140, 0.35, square) * env(int(SR * 0.35), 0.002, 0.3), 0.3 * lowpass(noise(0.2), 2000) * env(int(SR * 0.2), 0.001, 0.08)), 0.7)
save("block", mix(metal(1100, 0.45, 0.25), 0.5 * highpass(noise(0.08), 3000) * env(int(SR * 0.08), 0.001, 0.03)), 0.8)
save("slam", mix(sweep(120, 40, 0.6) * env(int(SR * 0.6), 0.002, 0.5), lowpass(noise(0.6), 700) * env(int(SR * 0.6), 0.002, 0.3), 0.4 * metal(250, 0.6, 0.3)), 0.95)
arp = lambda notes, step, dur, shape=np.sin: mix(*[np.concatenate([np.zeros(int(SR * step * i)), tone(f, dur, shape) * env(int(SR * dur), 0.004, dur, 3)]) for i, f in enumerate(notes)])
save("checkpoint", arp([523, 659, 784, 1047], 0.08, 0.35), 0.6)
save("crate", mix(*[np.concatenate([np.zeros(int(SR * d)), lowpass(noise(0.07), 2500) * env(int(SR * 0.07), 0.001, 0.03)]) for d in (0, 0.03, 0.07, 0.12)],
                  0.5 * tone(140, 0.2) * env(int(SR * 0.2), 0.001, 0.08)), 0.8)
_shape = np.concatenate([np.linspace(0, 1, int(SR * 0.05)), np.ones(int(SR * 0.8)), np.linspace(1, 0, int(SR * 0.35))])
_hiss = highpass(noise(1.3), 1500)
vent = _hiss[:len(_shape)] * _shape
save("vent", vent, 0.45)
save("zap", mix(sweep(1800, 300, 0.22, square) * env(int(SR * 0.22), 0.002, 0.2), 0.3 * highpass(noise(0.1), 4000) * env(int(SR * 0.1), 0.001, 0.04)), 0.45)
save("grab", mix(metal(700, 0.25, 0.1), 0.6 * lowpass(noise(0.06), 1500) * env(int(SR * 0.06), 0.001, 0.02)), 0.7)
save("climb", mix(*[np.concatenate([np.zeros(int(SR * d)), lowpass(noise(0.06), 1200) * env(int(SR * 0.06), 0.002, 0.03)]) for d in (0, 0.12, 0.24)]), 0.5)
save("banana", mix(arp([660, 880, 1175], 0.06, 0.2, square), 0.4 * sweep(400, 1200, 0.25) * env(int(SR * 0.25), 0.01, 0.25)), 0.5)
save("talk", tone(880, 0.035, square) * env(int(SR * 0.035), 0.001, 0.035), 0.3)
save("door", mix(sweep(60, 90, 1.4, square) * 0.4 * env(int(SR * 1.4), 0.2, 1.4, 1.5), lowpass(noise(1.4), 400) * env(int(SR * 1.4), 0.3, 1.4, 1.2), metal(200, 1.4, 0.8)), 0.8)
save("win", arp([523, 659, 784, 1047, 784, 1047, 1319], 0.11, 0.5), 0.6)
save("drone_down", mix(sweep(900, 120, 0.5, square) * env(int(SR * 0.5), 0.002, 0.45), lowpass(noise(0.4), 1500) * env(int(SR * 0.4), 0.002, 0.2)), 0.7)


print("wrote", len(os.listdir(OUT)), "files to", os.path.normpath(OUT))
