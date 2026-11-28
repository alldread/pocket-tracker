#!/usr/bin/env python3
"""pack_kit.py: pack a folder of WAVs into one kit.bin for the SAMPLE engine (snd/snd_kit.h).

    python3 -I pack_kit.py <folder of WAVs> <kit.bin> [--name "My Kit"]
    python3 -I pack_kit.py --make-test-kit <folder>      # writes three small WAVs the tests pack

The Pocket loads at most three data files with the app, so a whole kit is one file: a 32-byte header,
a 48-byte directory entry per sample, then every sample as 16-bit signed mono PCM at its own rate
(the hardware mixer resamples). Files are taken in name order, so number them: 01_kick.wav, 02_snare.wav.

What the file name says (tags after the name, any order, case does not matter):
    01_kick_r36.wav          root note 36 (MIDI): the note that plays the file at its own rate; default 60
    02_snare_C3.wav          the same as a note name (C3 = 60 here, A4 = 69); sharps as # or s, flats as b
    03_pad_loop.wav          loop the whole file (unless the WAV has a 'smpl' loop, which is used anyway)
    04_hat_choke1.wav        choke group 1..8: a new hit stops anything else playing in the group
    05_vox_gate.wav          a one shot that stops at note off
Formats read: PCM 8/16/24/32-bit and 32-bit float, mono or stereo (stereo is averaged), any rate.
Stdlib only, no numpy. Also writes <kit>.json next to the .bin with what it packed.
"""
import argparse
import json
import math
import os
import re
import struct
import sys

MAGIC = b"PTKIT1\0\0"
HEADER_BYTES = 32
ENTRY_BYTES = 48
MAX_SAMPLES = 64
NOTE_NAMES = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}


# ------------------------------------------------------------------------------------------- WAV in

def read_wav(path):
    """Returns (mono int16 list, rate, loop or None) from a RIFF WAVE file. Handles PCM and float."""
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 12 or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("%s: not a RIFF WAVE file" % path)
    pos = 12
    fmt = None
    pcm = None
    loop = None
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        csz = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + csz]
        if cid == b"fmt ":
            tag, ch, rate, _br, _ba, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE and len(body) >= 26:          # WAVE_FORMAT_EXTENSIBLE: the real tag is in the GUID
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            pcm = body
        elif cid == b"smpl" and len(body) >= 36 + 24:
            nloops = struct.unpack("<I", body[28:32])[0]
            if nloops >= 1:
                _cue, _typ, start, end = struct.unpack("<IIII", body[36:52])
                if end > start:
                    loop = (start, end + 1)                 # smpl 'end' is the last sample played
        pos += 8 + csz + (csz & 1)
    if fmt is None or pcm is None:
        raise ValueError("%s: missing fmt or data chunk" % path)
    tag, ch, rate, bits = fmt
    frame = ch * bits // 8
    n = len(pcm) // frame
    out = []
    if tag == 3 and bits == 32:
        vals = struct.unpack("<%df" % (n * ch), pcm[:n * frame])
        conv = lambda v: int(max(-1.0, min(1.0, v)) * 32767)
    elif tag == 1 and bits == 16:
        vals = struct.unpack("<%dh" % (n * ch), pcm[:n * frame])
        conv = lambda v: v
    elif tag == 1 and bits == 8:
        vals = struct.unpack("<%dB" % (n * ch), pcm[:n * frame])
        conv = lambda v: (v - 128) << 8
    elif tag == 1 and bits == 24:
        vals = [int.from_bytes(pcm[i:i + 3], "little", signed=True) for i in range(0, n * frame, 3)]
        conv = lambda v: v >> 8
    elif tag == 1 and bits == 32:
        vals = struct.unpack("<%di" % (n * ch), pcm[:n * frame])
        conv = lambda v: v >> 16
    else:
        raise ValueError("%s: unsupported format tag %d / %d bits" % (path, tag, bits))
    for i in range(n):
        s = 0
        for c in range(ch):
            s += conv(vals[i * ch + c])
        out.append(max(-32768, min(32767, s // ch)))
    return out, rate, loop


# ------------------------------------------------------------------------------------------- names

def parse_name(filename):
    """'01_kick_r36_choke1_loop.wav' -> ('kick', {'root': 36, 'choke': 1, 'loop': True})"""
    base = os.path.splitext(os.path.basename(filename))[0]
    base = re.sub(r"^\d+[_\- ]*", "", base)
    parts = re.split(r"[_\- ]+", base)
    name_parts, info = [], {"root": 60, "choke": 0, "loop": False, "gate": False}
    for p in parts:
        pl = p.lower()
        m = re.fullmatch(r"r(\d{1,3})", pl)
        n = re.fullmatch(r"([a-g])([#sb]?)(-?\d)", pl)
        if m and 0 <= int(m.group(1)) <= 127:
            info["root"] = int(m.group(1))
        elif n and name_parts:                           # a note name only counts after the name
            semi = NOTE_NAMES[n.group(1)] + (1 if n.group(2) in ("#", "s") else -1 if n.group(2) == "b" else 0)
            info["root"] = (int(n.group(3)) + 2) * 12 + semi    # C3 = 60
        elif re.fullmatch(r"choke([1-8])", pl):
            info["choke"] = int(pl[5:])
        elif pl == "loop":
            info["loop"] = True
        elif pl == "gate":
            info["gate"] = True
        else:
            name_parts.append(p)
    name = "_".join(name_parts) or "sample"
    return name[:15], info


# ------------------------------------------------------------------------------------------- pack

def pack(folder, out_path, kit_name):
    files = sorted(f for f in os.listdir(folder) if f.lower().endswith(".wav"))
    if not files:
        raise SystemExit("no WAVs in %s" % folder)
    if len(files) > MAX_SAMPLES:
        print("only the first %d of %d files fit the directory" % (MAX_SAMPLES, len(files)))
        files = files[:MAX_SAMPLES]
    entries, blobs = [], []
    offset = HEADER_BYTES + ENTRY_BYTES * len(files)
    for fn in files:
        pcm, rate, smpl_loop = read_wav(os.path.join(folder, fn))
        name, info = parse_name(fn)
        flags = 0
        ls, le = 0, 0
        if smpl_loop:
            ls, le = smpl_loop
            le = min(le, len(pcm))
            flags |= 1
        elif info["loop"]:
            ls, le = 0, len(pcm)
            flags |= 1
        if info["gate"]:
            flags |= 2
        blob = struct.pack("<%dh" % len(pcm), *pcm)
        pad = (-len(blob)) % 4
        entries.append(dict(name=name, offset=offset, samples=len(pcm), rate=rate, root=info["root"],
                            loop_start=ls, loop_end=le, choke=info["choke"], flags=flags, file=fn))
        blobs.append(blob + b"\0" * pad)
        offset += len(blob) + pad
    with open(out_path, "wb") as f:
        f.write(MAGIC + struct.pack("<I", len(entries)) + kit_name.encode("utf-8")[:20].ljust(20, b"\0"))
        for e in entries:
            f.write(struct.pack("<16sIIIiiiBBxxI", e["name"].encode("utf-8")[:15].ljust(16, b"\0"), e["offset"],
                                e["samples"], e["rate"], e["root"], e["loop_start"], e["loop_end"],
                                e["choke"], e["flags"], 0))
        for b in blobs:
            f.write(b)
    meta = dict(file=os.path.basename(out_path), name=kit_name, bytes=offset, count=len(entries), samples=entries)
    with open(os.path.splitext(out_path)[0] + ".json", "w") as f:
        json.dump(meta, f, indent=2)
    print("wrote %s: %d samples, %d bytes" % (out_path, len(entries), offset))
    for e in entries:
        print("  %-15s %7d samples @ %6d Hz root %3d loop %s choke %d flags %d  (%s)" % (
            e["name"], e["samples"], e["rate"], e["root"],
            "%d..%d" % (e["loop_start"], e["loop_end"]) if e["flags"] & 1 else "-", e["choke"], e["flags"], e["file"]))
    return meta


# ------------------------------------------------------------------------------------------- test kit

def write_wav(path, frames, rate, channels=1, bits=16, smpl_loop=None):
    """frames: list of ints (mono) or list of tuples (stereo), 16-bit."""
    if channels == 1:
        body = struct.pack("<%dh" % len(frames), *frames)
    else:
        flat = [v for fr in frames for v in fr]
        body = struct.pack("<%dh" % len(flat), *flat)
    fmt = struct.pack("<HHIIHH", 1, channels, rate, rate * channels * bits // 8, channels * bits // 8, bits)
    chunks = b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(body)) + body
    if len(body) & 1:
        chunks += b"\0"
    if smpl_loop:
        s, e = smpl_loop
        smpl = struct.pack("<IIIIIIIII", 0, 0, 1000000000 // rate, 60, 0, 0, 0, 1, 0)
        smpl += struct.pack("<IIIIII", 0, 0, s, e - 1, 0, 0)
        chunks += b"smpl" + struct.pack("<I", len(smpl)) + smpl
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 4 + len(chunks)) + b"WAVE" + chunks)


def make_test_kit(folder):
    os.makedirs(folder, exist_ok=True)
    for old in os.listdir(folder):                       # a stale WAV would change the count the tests expect
        if old.lower().endswith(".wav"):
            os.remove(os.path.join(folder, old))
    # 1. a kick: a sine sweeping 150 -> 45 Hz over 300 ms with a decay, 44.1 kHz mono
    rate, n = 44100, int(0.3 * 44100)
    ph, kick = 0.0, []
    for i in range(n):
        t = i / rate
        f = 45.0 + 105.0 * math.exp(-t * 18.0)
        ph += 2 * math.pi * f / rate
        kick.append(int(28000 * math.exp(-t * 9.0) * math.sin(ph)))
    write_wav(os.path.join(folder, "01_kick_r36_choke1.wav"), kick, rate)
    # 2. a snare: a 200 ms noise burst, 48 kHz STEREO (tests the fold to mono), root as a note name
    rate, n = 48000, int(0.2 * 48000)
    seed, snare = 12345, []
    for i in range(n):
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        v = int(20000 * math.exp(-i / rate * 22.0) * ((seed / 0x7FFFFFFF) * 2 - 1))
        seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF
        w = int(20000 * math.exp(-i / rate * 22.0) * ((seed / 0x7FFFFFFF) * 2 - 1))
        snare.append((v, w))
    write_wav(os.path.join(folder, "02_snare_D3_choke1.wav"), snare, rate, channels=2)
    # 3. a loop: 100 ms of a 261.63 Hz sine at 22.05 kHz with a 'smpl' loop 200..2200 (no name tag)
    rate, n = 22050, 2205
    loop = [int(16000 * math.sin(2 * math.pi * 261.63 * i / rate)) for i in range(n)]
    write_wav(os.path.join(folder, "03_pad_r60.wav"), loop, rate, smpl_loop=(200, 2200))
    print("wrote the test kit WAVs into %s" % folder)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("src", nargs="?", help="folder of WAVs")
    ap.add_argument("out", nargs="?", help="kit.bin to write")
    ap.add_argument("--name", default="kit", help="kit name (20 chars)")
    ap.add_argument("--make-test-kit", metavar="DIR", help="write three small test WAVs into DIR and exit")
    a = ap.parse_args()
    if a.make_test_kit:
        make_test_kit(a.make_test_kit)
        return 0
    if not a.src or not a.out:
        ap.error("need <folder> <kit.bin>")
    pack(a.src, a.out, a.name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
