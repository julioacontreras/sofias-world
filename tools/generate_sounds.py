#!/usr/bin/env python3
"""Synthesizes the game's sound effects and music as WAV files (Python standard library only).

Every sound is generated here from sine waves and filtered noise: nothing is downloaded or sampled,
so there are no licensing questions (CC0, like the other generated assets). The output is
deterministic (fixed random seeds). Like the other generated test assets, the files go into the
gitignored assets/ folder of the game:

    game/assets/sounds/  stand-ins for the sounds that game/SOUNDS.md lists

The stand-ins never replace a file that is there: the real ones cannot be made again.

    python3 -I tools/generate_sounds.py

wind_loop: filtered noise with slow gusts, stereo, loops seamlessly (8 s). music_loop: a calm
four-chord progression (pad, bass, plucked arpeggio), stereo, loops seamlessly (10 s at 96 BPM).
"""
import array
import math
import pathlib
import random
import wave

ROOT = pathlib.Path(__file__).resolve().parent.parent
RATE = 44100


def write_wav(path, channels, samples):
    """samples: floats in [-1, 1], interleaved."""
    path.parent.mkdir(parents=True, exist_ok=True)
    pcm = array.array("h", (int(max(-1.0, min(1.0, s)) * 32767.0) for s in samples))
    with wave.open(str(path), "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.tobytes())


def normalize(samples, peak=0.9):
    m = max(1e-9, max(abs(s) for s in samples))
    return [s * peak / m for s in samples]


def one_pole_lowpass(samples, cutoff):
    a = math.exp(-2.0 * math.pi * cutoff / RATE)
    out, y = [], 0.0
    for x in samples:
        y = (1.0 - a) * x + a * y
        out.append(y)
    return out


def bandpass(samples, freq, q):
    """RBJ biquad band-pass (constant peak gain)."""
    w0 = 2.0 * math.pi * freq / RATE
    alpha = math.sin(w0) / (2.0 * q)
    b0, b1, b2 = alpha, 0.0, -alpha
    a0, a1, a2 = 1.0 + alpha, -2.0 * math.cos(w0), 1.0 - alpha
    b0, b1, b2, a1, a2 = b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0
    out, x1, x2, y1, y2 = [], 0.0, 0.0, 0.0, 0.0
    for x in samples:
        y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1, y2, y1 = x1, x, y1, y
        out.append(y)
    return out


def crossfade_loop(samples, channels, fade_frames):
    """The last fade_frames frames fade into the first ones, so the result loops without a click."""
    frames = len(samples) // channels - fade_frames
    out = samples[: frames * channels]
    for i in range(fade_frames):
        t = i / fade_frames
        g_in, g_out = math.sin(t * math.pi / 2.0), math.cos(t * math.pi / 2.0)
        for c in range(channels):
            out[i * channels + c] = samples[i * channels + c] * g_in + samples[(frames + i) * channels + c] * g_out
    return out


def wind_loop():
    seconds, fade = 8.0, 1.0
    n = int((seconds + fade) * RATE)
    channels = []
    for seed in (3, 4):  # decorrelated left and right
        rng = random.Random(seed)
        noise = [rng.uniform(-1.0, 1.0) for _ in range(n)]
        low = one_pole_lowpass(one_pole_lowpass(noise, 500.0), 900.0)
        whistle = bandpass(noise, 700.0, 6.0)
        ch = []
        for i in range(n):
            t = i / RATE
            gust = 0.55 + 0.3 * math.sin(2 * math.pi * t / 4.0 + seed) + 0.15 * math.sin(2 * math.pi * t / 1.7)
            ch.append(gust * (low[i] * 3.0 + 0.25 * whistle[i] * gust))
        channels.append(ch)
    inter = [channels[i % 2][i // 2] for i in range(2 * n)]
    return normalize(crossfade_loop(inter, 2, int(fade * RATE)), 0.6)


def music_loop():
    bpm = 96.0
    beat = 60.0 / bpm
    bars = 4
    seconds = bars * 4 * beat  # 10 s
    n = int(seconds * RATE)
    # I - vi - IV - V in C major, one chord per bar
    chords = [(261.63, 329.63, 392.00), (220.00, 261.63, 329.63), (174.61, 220.00, 261.63), (196.00, 246.94, 293.66)]
    left = [0.0] * n
    right = [0.0] * n
    for bar, chord in enumerate(chords):
        bar_start = bar * 4 * beat
        # Pad: the chord held for the bar, soft attack and release.
        for f in chord:
            for i in range(int(bar_start * RATE), int((bar_start + 4 * beat) * RATE)):
                u = i / RATE - bar_start
                env = min(1.0, u / 0.4) * min(1.0, (4 * beat - u) / 0.4)
                s = 0.12 * env * (math.sin(2 * math.pi * f * u) + 0.2 * math.sin(2 * math.pi * 2.0 * f * u + 0.5))
                left[i] += s
                right[i] += s * 0.9
        # Bass: the root an octave down on beats 1 and 3.
        for b in (0, 2):
            start = bar_start + b * beat
            f = chord[0] / 2.0
            for i in range(int(start * RATE), min(n, int((start + 1.5 * beat) * RATE))):
                u = i / RATE - start
                s = 0.3 * min(1.0, u / 0.01) * math.exp(-u * 2.0) * math.sin(2 * math.pi * f * u)
                left[i] += s
                right[i] += s
        # Arpeggio: eighth notes up and down the chord, panned left and right.
        pattern = [0, 1, 2, 1, 0, 1, 2, 1]
        for k, idx in enumerate(pattern):
            start = bar_start + k * beat / 2.0
            f = chord[idx] * 2.0
            pan = 0.3 if k % 2 == 0 else 0.7
            for i in range(int(start * RATE), min(n, int((start + beat) * RATE))):
                u = i / RATE - start
                s = 0.16 * min(1.0, u / 0.003) * math.exp(-u * 6.0) * (
                    math.sin(2 * math.pi * f * u) + 0.15 * math.sin(2 * math.pi * 3.0 * f * u))
                left[i] += s * (1.0 - pan)
                right[i] += s * pan
    # The loop restarts on the first chord: the release of the last bar is short, no crossfade needed.
    inter = [0.0] * (2 * n)
    inter[0::2] = left
    inter[1::2] = right
    return normalize(inter, 0.7)


def notes(freqs, step, decay, peak=0.7, glide=0.0):
    """Bell-like notes, `step` seconds apart; glide bends each one, in octaves per second."""
    n = int((step * (len(freqs) - 1) + 5.0 / decay) * RATE)
    out = [0.0] * n
    for k, f in enumerate(freqs):
        first = int(k * step * RATE)
        for i in range(first, n):
            u = (i - first) / RATE
            angle = 2 * math.pi * f * (u + 0.5 * glide * u * u)
            out[i] += min(1.0, u / 0.005) * math.exp(-u * decay) * (math.sin(angle) + 0.2 * math.sin(2 * angle))
    return normalize(out, peak)


def soft_thud(seed, freq, decay, noise):
    """Cloth and wood: a low tone that drops, with a puff of noise."""
    rng = random.Random(seed)
    n = int(5.0 / decay * RATE)
    puff = one_pole_lowpass([rng.uniform(-1.0, 1.0) for _ in range(n)], 1200.0)
    out, phase = [], 0.0
    for i in range(n):
        u = i / RATE
        phase += 2 * math.pi * freq * (0.6 + 0.4 * math.exp(-u * 20.0)) / RATE
        out.append(min(1.0, u / 0.003) * math.exp(-u * decay) * (math.sin(phase) + noise * 4.0 * puff[i]))
    return normalize(out, 0.7)


def whoosh(seed, seconds, low, high):
    """Noise that rises from one frequency to another and fades."""
    rng = random.Random(seed)
    n = int(seconds * RATE)
    out, a, b = [], 0.0, 0.0
    for i in range(n):
        t = i / n
        k = 1.0 - math.exp(-2 * math.pi * (low + (high - low) * t) / RATE)
        x = rng.uniform(-1.0, 1.0)
        a += k * (x - a)
        b += k * 0.3 * (a - b)
        out.append((a - b) * math.sin(math.pi * t))
    return normalize(out, 0.6)


def shake_loop():
    rng = random.Random(77)
    n = int(2.5 * RATE)
    low = one_pole_lowpass(one_pole_lowpass([rng.uniform(-1.0, 1.0) for _ in range(n)], 160.0), 300.0)
    return normalize(crossfade_loop(low, 1, int(0.5 * RATE)), 0.7)


def waltz(bars, grow):
    """A slow music-box waltz (3/4, 90 BPM, stereo); grow: it starts hushed and is loudest after 15 s."""
    beat = 60.0 / 90.0
    n = int(bars * 3 * beat * RATE)
    chords = [(220.0, 261.63, 329.63), (174.61, 220.0, 261.63), (196.0, 246.94, 293.66), (164.81, 196.0, 246.94)]
    tune = [659.25, 0, 523.25, 698.46, 659.25, 587.33, 587.33, 0, 493.88, 493.88, 523.25, 587.33]
    mix = [0.0] * n

    def ring(start, f, gain, decay):
        first = int(start * RATE)
        for i in range(first, first + int(4.0 / decay * RATE)):   # the tail goes round to the start of the loop
            u = (i - first) / RATE
            mix[i % n] += gain * min(1.0, u / 0.004) * math.exp(-u * decay) * (
                math.sin(2 * math.pi * f * u) + 0.2 * math.sin(6 * math.pi * f * u))

    for bar in range(bars):
        chord = chords[bar % 4]
        for b in range(3):
            at = (bar * 3 + b) * beat
            ring(at, chord[0] / 2 if b == 0 else chord[b], 0.25 if b == 0 else 0.12, 2.5)
            f = tune[(bar * 3 + b) % len(tune)]
            if f:
                ring(at, f * 2, 0.2, 3.0)
    if grow:
        mix = [s * (0.15 + 0.85 * min(1.0, i / RATE / 15.0) ** 2) * min(1.0, (n - i) / RATE / 3.0) for i, s in enumerate(mix)]
    out = [0.0] * (2 * n)
    delay = int(0.012 * RATE)
    out[0::2] = mix
    out[1::2] = mix[-delay:] + mix[:-delay]
    return normalize(out, 0.7)


def dream_sounds():
    """Stand-ins, by the names of game/scripts/sound.lua."""
    sounds = {
        "menu_move": lambda: notes([1318.5], 0.0, 18.0), "menu_choose": lambda: notes([1046.5, 1568.0], 0.07, 9.0),
        "fall": lambda: notes([784.0, 587.3, 440.0], 0.12, 7.0),
        "bounce": lambda: notes([180.0], 0.0, 7.0, glide=3.0), "bear_up": lambda: whoosh(5, 0.5, 300.0, 1800.0),
        "bear_jump": lambda: whoosh(6, 0.4, 200.0, 900.0), "bear_land": lambda: soft_thud(7, 70.0, 9.0, 0.5),
        "bear_happy": lambda: notes([196.0, 246.9], 0.18, 7.0), "bear_scared": lambda: notes([246.9, 185.0], 0.12, 7.0),
        "box_lift": lambda: whoosh(8, 0.3, 400.0, 1500.0), "box_drop": lambda: soft_thud(9, 150.0, 16.0, 0.6),
        "lever": lambda: soft_thud(10, 320.0, 22.0, 0.8), "right": lambda: notes([784.0, 987.8, 1174.7, 1568.0], 0.11, 4.0),
        "wrong": lambda: notes([311.1, 277.2], 0.16, 7.0), "gate": lambda: notes([392.0, 523.3], 0.25, 4.0, glide=0.3),
        "lift": lambda: whoosh(11, 2.0, 200.0, 900.0), "bridge_rebuild": lambda: notes([523.3, 659.3, 784.0, 1046.5, 1318.5], 0.2, 6.0),
        "bouquet": lambda: soft_thud(12, 60.0, 2.5, 1.2), "bridge_shake": shake_loop,
    }
    for i in range(1, 5):
        sounds[f"brick_{i}"] = lambda i=i: soft_thud(20 + i, 260.0 + 60.0 * i, 24.0, 0.5)
    for i in range(1, 4):
        sounds[f"jump_{i}"] = lambda i=i: whoosh(30 + i, 0.22, 500.0, 2000.0 + 200.0 * i)
        sounds[f"land_{i}"] = lambda i=i: soft_thud(40 + i, 110.0 + 10.0 * i, 20.0, 0.8)
        sounds[f"firework_{i}"] = lambda i=i: soft_thud(50 + i, 70.0 + 12.0 * i, 4.0, 1.2)
    for i in range(1, 3):
        sounds[f"rocket_{i}"] = lambda i=i: whoosh(60 + i, 1.3, 600.0, 3500.0)
    made = {f"{name}.wav": (1, fn) for name, fn in sounds.items()}
    made.update({"wind.wav": (2, wind_loop), "menu_theme.wav": (2, lambda: waltz(8, False)),
                 "dream_loop.wav": (2, music_loop), "finale.wav": (2, lambda: waltz(20, True))})
    return made


def main():
    dest = ROOT / "game" / "assets" / "sounds"
    made = []
    for name, (channels, fn) in dream_sounds().items():
        if (dest / name).exists() or (dest / name).with_suffix(".flac").exists():
            continue
        write_wav(dest / name, channels, fn())
        made.append(name)
    print(f"game/assets/sounds/: {len(made)} stand-ins made")


if __name__ == "__main__":
    main()
