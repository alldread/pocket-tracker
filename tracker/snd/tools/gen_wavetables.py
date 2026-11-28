#!/usr/bin/env python3
"""Build the wavetable block the Phase 5 engine reads, and its C header.

    .venv/bin/python -I tools/gen_wavetables.py            # -> build/wavetables/wavetables.bin + .json,
                                                           #    dsp/wavetable/wt_tables.h
    .venv/bin/python -I tools/gen_wavetables.py --mini     # -> build/wavetables/wt_mini.bin (tiny, for the simulator)

The engine (dsp/wavetable/wavetable.c) plays frames of 256 samples with linear interpolation, morphs
between neighbouring frames, and picks a band-limited copy of the table ("mip level") from the note's
pitch so high notes do not alias. dsp/ is fixed-point only, so the floating-point
work happens here once: every frame is defined by its harmonic spectrum (or computed in the time domain
and transformed), each mip level keeps the harmonics that stay under WT_FMAX at the lowest note that
uses it, and the result is written as int16 with one mirror sample after each frame (sample 256 = sample
0) so the interpolation's second read never wraps.

Block format (little-endian; dsp/wavetable/wavetable.h mirrors it as C structs):
  header, 32 bytes:  magic "OP1WT001", u32 n_tables, u32 frames, u32 levels, u32 frame_len (257),
                     u32 data_bytes (whole block), u32 fs (the render rate the levels were cut for)
  directory, 16 x 32 bytes: char name[16], u32 offset (from the block start to the table's level 0
                     frame 0), u32 reserved[3]
  data:              table t, level L, frame f at offset(t) + (L * frames + f) * frame_len * 2, int16

Tables: the built-ins below, then every WAV in wavetables/ (Serum-style: one file holding N frames of
2048 samples, or any mono 16/24/32-bit PCM whose length divides into 2048-sample frames), resampled to
256 samples by keeping harmonics 1..127 and reduced to WT_FRAMES frames spread evenly. At most 16
tables (the directory size); extra files are skipped with a message.

The header dsp/wavetable/wt_tables.h gets the constants the engine needs: frames, levels, the mip
thresholds as Q32 increments at the render rate, the tone filter table (orange knob) and the detune
scale (white knob). It is committed so the PC build never needs this script; rerun it after changing
anything below.
"""

import argparse
import json
import math
import os
import struct
import sys
import wave

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "data")
HEADER = os.path.join(ROOT, "wt_tables.h")
USER_DIR = os.path.join(ROOT, "data", "wavetables")

FS = 48000.0          # Pocket Tracker renders the keys at 48 kHz with no oversampling (the original used 88.2 kHz and a 2:1 decimator)
N = 256               # samples per frame (level 0 holds harmonics 1..127)
FRAME_LEN = N + 1     # plus the mirror sample
FRAMES = 32           # frames per table
HARMONICS = N // 2 - 1  # 127
FMAX = 22000.0        # highest partial a level may put out: just under the 24 kHz Nyquist at 48 kHz
LEVELS = 7            # level L keeps harmonics 1 .. HARMONICS >> L (at least 1); level 6 is a sine
MAX_TABLES = 16
PEAK = 0.9            # normalise every table so its loudest sample is 0.9 of full scale
MAGIC = b"OP1WT001"  # kept: the engine (wavetable.c) checks it; the fs field says 48000

# Knob helpers written into the header
TONE_N = 32
TONE_LO, TONE_HI = 150.0, 18000.0   # orange knob: one-pole lowpass cutoff, 32 log steps; the top step is a bypass
DETUNE_CENTS = 40.0                 # white knob at the top: the two oscillators sit this far apart


def q15(x):
    return max(-32768, min(32767, int(round(x * 32768))))


# ----------------------------------------------------------------------------------------------
# Built-in tables. Each returns an array (FRAMES, N) of float frames, any scale (normalised later).

def _t():
    return (np.arange(N) + 0.5) / N  # phase 0..1 at sample centres


def spectrum_frame(amps, phases=None):
    """A frame from harmonic amplitudes amps[k-1] for k = 1..HARMONICS (cosine phases unless given)."""
    spec = np.zeros(N // 2 + 1, dtype=complex)
    k = np.arange(1, HARMONICS + 1)
    ph = np.zeros(HARMONICS) if phases is None else phases
    spec[1:HARMONICS + 1] = amps * np.exp(1j * ph)
    return np.fft.irfft(spec, N) * N


def blend(a, b, f):
    return a * (1.0 - f) + b * f


def table_basic():
    """sine -> triangle -> saw -> square -> narrow pulse: the classic set, crossfaded in 4 segments."""
    t = _t()
    k = np.arange(1, HARMONICS + 1)
    sine = np.sin(2 * np.pi * t)
    tri = spectrum_frame(np.where(k % 2 == 1, 8 / (np.pi ** 2 * k ** 2) * np.where((k // 2) % 2 == 0, 1, -1), 0.0),
                         np.full(HARMONICS, -np.pi / 2))
    saw = spectrum_frame(2 / (np.pi * k) * np.where(k % 2 == 1, 1, -1), np.full(HARMONICS, -np.pi / 2))
    sq = spectrum_frame(np.where(k % 2 == 1, 4 / (np.pi * k), 0.0), np.full(HARMONICS, -np.pi / 2))
    duty = 0.1
    pulse = spectrum_frame(2 / (np.pi * k) * np.sin(np.pi * k * duty) * 2, np.full(HARMONICS, -np.pi / 2) - np.pi * k * duty)
    shapes = [sine / np.abs(sine).max(), tri / np.abs(tri).max(), saw / np.abs(saw).max(), sq / np.abs(sq).max(),
              pulse / np.abs(pulse).max()]
    frames = []
    for f in range(FRAMES):
        x = f / (FRAMES - 1) * (len(shapes) - 1)
        i = min(int(x), len(shapes) - 2)
        frames.append(blend(shapes[i], shapes[i + 1], x - i))
    return np.array(frames)


def table_pwm():
    """A pulse whose width goes from 50% to 3% (DC removed by the transform)."""
    k = np.arange(1, HARMONICS + 1)
    frames = []
    for f in range(FRAMES):
        duty = 0.5 - 0.47 * f / (FRAMES - 1)
        amps = 4 / (np.pi * k) * np.sin(np.pi * k * duty)
        frames.append(spectrum_frame(amps, -np.pi / 2 - np.pi * k * duty))
    return np.array(frames)


def table_vocal():
    """A saw spectrum shaped by three formants that glide through a, e, i, o, u."""
    vowels = [(800, 1150, 2900), (400, 1600, 2700), (350, 1700, 2700), (450, 800, 2830), (325, 700, 2700)]
    bws = (80.0, 90.0, 120.0)
    k = np.arange(1, HARMONICS + 1)
    f0 = 110.0  # the formants are laid out for a low note; higher notes shift them up, which is the wavetable way
    frames = []
    for f in range(FRAMES):
        x = f / (FRAMES - 1) * (len(vowels) - 1)
        i = min(int(x), len(vowels) - 2)
        fm = [blend(vowels[i][j], vowels[i + 1][j], x - i) for j in range(3)]
        freq = k * f0
        gain = np.zeros(HARMONICS)
        for j, fc in enumerate(fm):
            gain += (1.0 / (1.0 + ((freq - fc) / bws[j]) ** 2)) * (1.0, 0.6, 0.3)[j]
        amps = (1.0 / k) * (0.05 + gain)
        frames.append(spectrum_frame(amps, np.full(HARMONICS, -np.pi / 2)))
    return np.array(frames)


def fold(x):
    """Triangle wavefolder: reflect anything beyond +-1 back inside."""
    y = (x + 1.0) % 4.0
    return np.where(y < 2.0, y - 1.0, 3.0 - y)


def table_fold():
    """A sine driven into a wavefolder, gain 1 .. 7."""
    t = _t()
    frames = []
    for f in range(FRAMES):
        g = 1.0 + 6.0 * (f / (FRAMES - 1)) ** 1.5
        frames.append(fold(g * np.sin(2 * np.pi * t)))
    return np.array(frames)


def table_pd():
    """Phase distortion (Casio CZ style): a cosine read through a bent phase, the knee from the middle to the start."""
    t = _t()
    frames = []
    for f in range(FRAMES):
        knee = 0.5 - 0.48 * (f / (FRAMES - 1)) ** 0.7
        ph = np.where(t < knee, t / knee * 0.5, 0.5 + (t - knee) / (1.0 - knee) * 0.5)
        frames.append(np.cos(2 * np.pi * ph))
    return np.array(frames)


def table_fm():
    """Two-operator FM, modulator at twice the carrier, index 0 .. 6."""
    t = _t()
    frames = []
    for f in range(FRAMES):
        idx = 6.0 * (f / (FRAMES - 1)) ** 1.3
        frames.append(np.sin(2 * np.pi * t + idx * np.sin(2 * np.pi * 2 * t)))
    return np.array(frames)


BUILTINS = [("basic", table_basic), ("pwm", table_pwm), ("vocal", table_vocal), ("fold", table_fold),
            ("pd", table_pd), ("fm", table_fm)]


# ----------------------------------------------------------------------------------------------
# User WAV import

def read_wav_frames(path):
    """All samples of a WAV as float in -1..1 (channel 0), and the file's frame length guess."""
    with wave.open(path, "rb") as w:
        ch, sw, n = w.getnchannels(), w.getsampwidth(), w.getnframes()
        raw = w.readframes(n)
    if sw == 2:
        x = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
    elif sw == 3:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
        x = ((b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16)) ^ 0x800000) - 0x800000
        x = x.astype(np.float64) / 8388608.0
    elif sw == 4:
        x = np.frombuffer(raw, dtype="<i4").astype(np.float64) / 2147483648.0
    else:
        raise ValueError("%s: %d-byte samples not supported" % (path, sw))
    x = x.reshape(-1, ch)[:, 0]
    return x


def table_from_wav(path):
    x = read_wav_frames(path)
    flen = 2048 if len(x) % 2048 == 0 else next((n for n in (4096, 1024, 512, 256) if len(x) % n == 0), None)
    if not flen:
        raise ValueError("%s: %d samples is not a whole number of 2048-sample frames" % (path, len(x)))
    src = x.reshape(-1, flen)
    pick = np.linspace(0, len(src) - 1, FRAMES).round().astype(int)
    frames = []
    for i in pick:
        spec = np.fft.rfft(src[i])
        out = np.zeros(N // 2 + 1, dtype=complex)
        out[1:HARMONICS + 1] = spec[1:HARMONICS + 1] * (N / flen)
        frames.append(np.fft.irfft(out, N))
    return np.array(frames), len(src), flen


# ----------------------------------------------------------------------------------------------

def cut_levels(frames):
    """(LEVELS, FRAMES, N) float: level L keeps harmonics 1 .. max(1, HARMONICS >> L), DC and Nyquist dropped."""
    spec = np.fft.rfft(frames, axis=1)
    out = np.zeros((LEVELS, frames.shape[0], N))
    for L in range(LEVELS):
        keep = max(1, HARMONICS >> L)
        s = np.zeros_like(spec)
        s[:, 1:keep + 1] = spec[:, 1:keep + 1]
        out[L] = np.fft.irfft(s, N, axis=1)
    return out


def level_thresholds():
    """Q32 increments at FS above which level L is used: level L-1's top harmonic would exceed FMAX."""
    th = [0]
    for L in range(1, LEVELS):
        top = max(1, HARMONICS >> (L - 1))
        f = FMAX / top
        th.append(int(round(f / FS * 2 ** 32)))
    return th


def tone_table():
    """Q15 one-pole coefficients at FS for 32 log-spaced cutoffs; the last entry is 32767 = bypass."""
    out = []
    for i in range(TONE_N):
        f = TONE_LO * (TONE_HI / TONE_LO) ** (i / (TONE_N - 1))
        out.append(q15(1.0 - math.exp(-2 * math.pi * f / FS)))
    out[-1] = 32767
    return out


def pack_block(tables):
    """tables: list of (name, levels array (LEVELS, FRAMES, N)). Returns bytes."""
    data = bytearray()
    dir_entries = []
    base = 32 + MAX_TABLES * 32
    for name, lv in tables:
        scale = PEAK * 32767.0 / max(1e-9, np.abs(lv).max())
        off = base + len(data)
        dir_entries.append((name, off))
        for L in range(LEVELS):
            for f in range(lv.shape[1]):
                fr = np.clip(np.round(lv[L, f] * scale), -32768, 32767).astype(np.int16)
                data += fr.tobytes()
                data += fr[:1].tobytes()  # mirror sample
    total = base + len(data)
    hdr = MAGIC + struct.pack("<IIIIII", len(tables), FRAMES, LEVELS, FRAME_LEN, total, int(FS))
    d = bytearray()
    for i in range(MAX_TABLES):
        if i < len(dir_entries):
            name, off = dir_entries[i]
            d += name.encode("ascii")[:15].ljust(16, b"\0") + struct.pack("<IIII", off, 0, 0, 0)
        else:
            d += b"\0" * 32
    assert len(hdr) == 32 and len(d) == MAX_TABLES * 32
    return bytes(hdr + d + data)


def write_header(names, path=HEADER):
    th = level_thresholds()
    tone = tone_table()
    detune = 2.0 ** (DETUNE_CENTS / 1200.0) - 1.0
    lines = ["/* Generated by tools/gen_wavetables.py. Do not edit; change the generator and rerun. */",
             "#ifndef WT_TABLES_H", "#define WT_TABLES_H", "#include <stdint.h>", "",
             "/* The block tools/gen_wavetables.py writes (format in its docstring); the engine checks these against the header. */",
             "#define WT_MAGIC0 0x%08Xu /* \"%s\" little-endian */" % (struct.unpack("<I", MAGIC[:4])[0], MAGIC[:4].decode()),
             "#define WT_MAGIC1 0x%08Xu /* \"%s\" */" % (struct.unpack("<I", MAGIC[4:])[0], MAGIC[4:].decode()),
             "#define WT_FRAME_N %d" % N,
             "#define WT_FRAME_LEN %d /* samples per stored frame: %d + 1 mirror */" % (FRAME_LEN, N),
             "#define WT_FRAMES %d" % FRAMES,
             "#define WT_LEVELS %d" % LEVELS,
             "#define WT_MAX_TABLES %d" % MAX_TABLES,
             "#define WT_FS %d /* the render rate, Hz */" % int(FS),
             "",
             "/* Mip thresholds: level L is used when the phase increment (Q32 cycles per sample at %d Hz) is at least" % int(FS),
             "   wt_level_inc[L]; level L keeps harmonics 1 .. %d >> L, so its top partial stays under %d Hz. */" % (HARMONICS, int(FMAX)),
             "static const uint32_t wt_level_inc[WT_LEVELS] = {" + ", ".join("%du" % v for v in th) + "};",
             "",
             "/* Orange knob: one-pole lowpass coefficient (Q15, s += c (x - s)) for orange >> 10, cutoff %.0f .. %.0f Hz" % (TONE_LO, TONE_HI),
             "   spaced logarithmically at %d Hz; the top entry is a bypass. */" % int(FS),
             "#define WT_TONE_N %d" % TONE_N,
             "static const int16_t wt_tone_table[WT_TONE_N] = {" + ", ".join(str(v) for v in tone) + "};",
             "",
             "/* White knob: detune between the two oscillators, 0 .. %.0f cents at the top, as (ratio - 1) in Q20 at the top" % DETUNE_CENTS,
             "   (%.5f); the engine scales it linearly with the knob (2^(c/1200) - 1 is linear within 1%% over this range). */" % detune,
             "#define WT_DETUNE_Q20 %d" % int(round(detune * 2 ** 20)),
             "",
             "/* Built-in table order (then user WAVs from wavetables/): %s */" % ", ".join(names),
             "#endif", ""]
    with open(path, "w") as f:
        f.write("\n".join(lines))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mini", action="store_true", help="write a tiny block (2 tables, 4 frames) for the Blackfin simulator")
    ap.add_argument("--no-user", action="store_true", help="skip wavetables/*.wav")
    a = ap.parse_args()
    os.makedirs(OUT_DIR, exist_ok=True)
    global FRAMES
    if a.mini:
        FRAMES = 4
    tables = []
    info = []
    for name, fn in BUILTINS:
        fr = fn()
        lv = cut_levels(fr)
        tables.append((name, lv))
        info.append({"name": name, "source": "built-in", "frames": FRAMES})
        if a.mini and len(tables) == 2:
            break
    if not a.mini and not a.no_user and os.path.isdir(USER_DIR):
        for fn in sorted(os.listdir(USER_DIR)):
            if not fn.lower().endswith(".wav"):
                continue
            if len(tables) >= MAX_TABLES:
                print("skipping %s: already %d tables (the directory holds %d)" % (fn, len(tables), MAX_TABLES))
                continue
            try:
                fr, nsrc, flen = table_from_wav(os.path.join(USER_DIR, fn))
            except Exception as e:  # noqa: BLE001
                print("skipping %s: %s" % (fn, e))
                continue
            name = os.path.splitext(fn)[0][:15].lower().replace(" ", "_")
            tables.append((name, cut_levels(fr)))
            info.append({"name": name, "source": "wavetables/" + fn, "frames": FRAMES, "source_frames": nsrc, "source_frame_len": flen})
    blk = pack_block(tables)
    out = os.path.join(OUT_DIR, "wt_mini.bin" if a.mini else "wavetables.bin")
    with open(out, "wb") as f:
        f.write(blk)
    meta = {"file": os.path.relpath(out, ROOT), "bytes": len(blk), "n_tables": len(tables), "frames": FRAMES,
            "levels": LEVELS, "frame_len": FRAME_LEN, "fs": int(FS), "fmax": FMAX, "tables": info,
            "level_thresholds_q32": level_thresholds()}
    with open(out[:-4] + ".json", "w") as f:
        json.dump(meta, f, indent=2)
    if not a.mini:
        write_header([n for n, _ in BUILTINS])
        print("wrote %s (%d bytes, %d tables x %d levels x %d frames) and %s" % (
            os.path.relpath(out, ROOT), len(blk), len(tables), LEVELS, FRAMES, os.path.relpath(HEADER, ROOT)))
    else:
        print("wrote %s (%d bytes, %d tables x %d levels x %d frames)" % (os.path.relpath(out, ROOT), len(blk), len(tables), LEVELS, FRAMES))
    for t in info:
        print("  %-8s %s" % (t["name"], t["source"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
