#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Sona contributors
# SPDX-License-Identifier: MIT
"""Generator of Sona's original notification sounds (Python standard library only).

No third party sample is used: every sound is produced mathematically from sine/FM sums and exponential
envelopes. No noise or randomness; on the same Python/libm the output is byte identical
(on a different libm the last digit rounding may move by 1 LSB; so SHA-256 is informational only).

Use:
    python tools/generate_sona_sounds.py                   # writes into sounds-candidates/
    python tools/generate_sona_sounds.py --out DIR
    python tools/generate_sona_sounds.py --check-only DIR  # verifies without generating

Output: 48 kHz, 16 bit, stereo WAV (compatible with SoundLibrary::decodeBytes; converted to 48 kHz stereo float
at run time and normalised to a peak of ≈0.4).
File names keep the existing `sounds/` aliases (wav:<file>): Message.wav,
Stream.wav, User joined.wav. The others are new aliases.
"""
import argparse
import hashlib
import json
import math
import os
import struct
import sys
import wave

SR = 48000
TARGET_RMS_DBFS = -23.0      # target RMS in the active region (perceived loudness matching)
PEAK_LIMIT = 0.89            # ≈ -1 dBFS; above it is scaled down (no clipping)
EDGE_MAX = 1e-3              # absolute upper bound of the first/last sample (click/pop check)


# ---------------------------------------------------------------- basic building blocks
def _n(sec):
    return int(round(sec * SR))


def env_exp(i, n, attack, tau):
    """Linear rise (attack s) + exponentially decaying envelope."""
    t = i / SR
    a = min(1.0, t / attack) if attack > 0 else 1.0
    return a * math.exp(-t / tau)


def tone(freq, dur, amp=1.0, partials=((1.0, 1.0),), attack=0.004, tau=0.08,
         sweep_to=None, tail=0.0):
    """Single note. partials: (multiplier, amplitude). sweep_to: final frequency (exponential sweep)."""
    n = _n(dur + tail)
    out = [0.0] * n
    phase = 0.0
    for i in range(n):
        t = i / SR
        if sweep_to is not None and dur > 0:
            k = min(1.0, t / dur)
            f = freq * (sweep_to / freq) ** k
        else:
            f = freq
        phase += 2.0 * math.pi * f / SR
        s = 0.0
        for mult, a in partials:
            s += a * math.sin(phase * mult)
        out[i] = amp * s * env_exp(i, n, attack, tau)
    return out


def mix(parts, total):
    """parts: [(offset_s, sample_list)] → one list."""
    n = _n(total)
    out = [0.0] * n
    for off, buf in parts:
        o = _n(off)
        for i, v in enumerate(buf):
            if o + i < n:
                out[o + i] += v
    return out


def fade_edges(x, fin=0.004, fout=0.030):
    """Cosine fade at start/end (prevents clicks/pops)."""
    n = len(x)
    a, b = _n(fin), _n(fout)
    for i in range(min(a, n)):
        x[i] *= 0.5 - 0.5 * math.cos(math.pi * i / a)
    for i in range(min(b, n)):
        x[n - 1 - i] *= 0.5 - 0.5 * math.cos(math.pi * i / b)
    return x


def finish(x):
    """RMS matching (active region), peak limit, no clipping."""
    fade_edges(x)
    gate = 10 ** (-50 / 20)
    act = [v for v in x if abs(v) > gate]
    rms = math.sqrt(sum(v * v for v in act) / max(1, len(act)))
    g = (10 ** (TARGET_RMS_DBFS / 20)) / rms if rms > 0 else 1.0
    peak = max(abs(v) for v in x) * g
    if peak > PEAK_LIMIT:
        g *= PEAK_LIMIT / peak
    return [v * g for v in x]


# ---------------------------------------------------------------- sound definitions
# Note frequencies (Hz): A major pentatonic family → all sounds from the same "family".
E5, A5, B5, CS6, E6, A4, E4, FS5, D6, A6 = 659.25, 880.00, 987.77, 1108.73, 1318.51, 440.0, 329.63, 739.99, 1174.66, 1760.0
SOFT = ((1.0, 1.0), (2.0, 0.18))                 # soft: fundamental + light 2nd harmonic
BELL = ((1.0, 1.0), (2.76, 0.12), (5.4, 0.05))   # light bell (inharmonic partial, short)


def s_join():       # soft rising two tones
    return mix([(0.00, tone(E5, 0.11, 0.9, SOFT, 0.006, 0.07, tail=0.10)),
                (0.12, tone(A5, 0.13, 1.0, SOFT, 0.006, 0.09, tail=0.16))], 0.52)


def s_leave():      # soft falling two tones
    return mix([(0.00, tone(A5, 0.11, 0.9, SOFT, 0.006, 0.07, tail=0.10)),
                (0.12, tone(E5, 0.13, 1.0, SOFT, 0.006, 0.09, tail=0.16))], 0.52)


def s_mute():       # short, falling click
    return mix([(0.0, tone(1100.0, 0.035, 1.0, ((1.0, 1.0),), 0.002, 0.018, sweep_to=620.0, tail=0.02))], 0.09)


def s_unmute():     # short, rising click (distinct from mute)
    return mix([(0.0, tone(620.0, 0.035, 1.0, ((1.0, 1.0),), 0.002, 0.018, sweep_to=1100.0, tail=0.02))], 0.09)


def s_message():    # single soft bell note
    return mix([(0.0, tone(D6, 0.20, 1.0, BELL, 0.004, 0.10, tail=0.20))], 0.45)


def s_dm():         # different from message: two fast low-high notes
    return mix([(0.00, tone(FS5, 0.07, 0.9, SOFT, 0.004, 0.05, tail=0.04)),
                (0.09, tone(CS6, 0.08, 1.0, SOFT, 0.004, 0.06, tail=0.14))], 0.40)


def s_stream_start():  # short electronic rising sweep + final hit
    return mix([(0.00, tone(330.0, 0.16, 0.8, ((1.0, 1.0), (3.0, 0.20)), 0.010, 0.20, sweep_to=880.0, tail=0.04)),
                (0.17, tone(A5, 0.06, 0.8, SOFT, 0.003, 0.05, tail=0.10))], 0.42)


def s_stream_end():    # short electronic falling sweep
    return mix([(0.00, tone(A5, 0.06, 0.8, SOFT, 0.003, 0.05, tail=0.03)),
                (0.07, tone(880.0, 0.16, 0.8, ((1.0, 1.0), (3.0, 0.20)), 0.010, 0.20, sweep_to=330.0, tail=0.08))], 0.40)


def s_reconnect():     # short positive confirmation
    return mix([(0.00, tone(A5, 0.06, 0.9, SOFT, 0.004, 0.05, tail=0.03)),
                (0.07, tone(E6, 0.08, 1.0, SOFT, 0.004, 0.07, tail=0.14))], 0.34)


def s_error():         # low, soft double hit (not harsh)
    return mix([(0.00, tone(220.0, 0.10, 1.0, ((1.0, 1.0), (2.0, 0.10)), 0.008, 0.08, tail=0.05)),
                (0.14, tone(174.61, 0.12, 1.0, ((1.0, 1.0), (2.0, 0.10)), 0.008, 0.10, tail=0.10))], 0.46)


D6 = 1174.66  # used inside s_message (matches the E6 family)

# file name → (generator, event, description, use in the current code)
SOUNDS = {
    "User joined.wav":   (s_join,         "Kanala katılma", "E5→A5 yükselen yumuşak iki ton", "VARSAYILAN 'join' yuvası (AppController.cpp:1457) — takma ad korunur"),
    "User left.wav":     (s_leave,        "Kanaldan ayrılma", "A5→E5 alçalan yumuşak iki ton", "YENİ takma ad; şu an kodda olay yok (Leave sentez temasındadır)"),
    "Mute.wav":          (s_mute,         "Mikrofon kapat", "1100→620 Hz süpürmeli 35 ms klik", "YENİ takma ad; kodda Mute sentez temasındadır"),
    "Unmute.wav":        (s_unmute,       "Mikrofon aç", "620→1100 Hz süpürmeli 35 ms klik", "YENİ takma ad; kodda Unmute sentez temasındadır"),
    "Message.wav":       (s_message,      "Kanal mesajı / bahsetme", "D6 tek yumuşak çan (hafif uyumsuz harmonikler)", "VARSAYILAN 'message' yuvası (CueMessage, CueMention) — takma ad korunur"),
    "Direct Message.wav": (s_dm,          "Özel mesaj (DM)", "F#5→C#6 hızlı iki nota", "YENİ takma ad; kodda DM için ayrı yuva yok"),
    "Stream.wav":        (s_stream_start, "Yayın başlangıcı", "330→880 Hz süpürme + A5 vuruşu", "VARSAYILAN 'stream' yuvası (AppController.cpp:1457) — takma ad korunur"),
    "Stream Ended.wav":  (s_stream_end,   "Yayın bitişi", "A5 vuruşu + 880→330 Hz süpürme", "YENİ takma ad; kodda yayın bitişi sesi yok"),
    "Reconnected.wav":   (s_reconnect,    "Yeniden bağlanma", "A5→E6 kısa olumlu onay", "YENİ takma ad; kodda Connect sentez temasındadır"),
    "Error.wav":         (s_error,        "Hata", "A3→F3 alçak yumuşak çift vuruş", "YENİ takma ad; kodda Disconnect sentez temasındadır"),
}


# ---------------------------------------------------------------- writing and verification
def write_wav(path, mono):
    frames = bytearray()
    for v in mono:
        s = int(round(max(-1.0, min(1.0, v)) * 32767))
        frames += struct.pack("<hh", s, s)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(bytes(frames))


def analyze(path):
    with wave.open(path, "rb") as w:
        ch, sw, sr, nf = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(nf)
    vals = struct.unpack("<%dh" % (len(raw) // 2), raw)
    left = [v / 32768.0 for v in vals[0::2]]
    peak = max(abs(v) for v in left)
    gate = 10 ** (-50 / 20)
    act = [v for v in left if abs(v) > gate]
    rms = math.sqrt(sum(v * v for v in act) / max(1, len(act)))
    edge = max(abs(left[0]), abs(left[-1]))
    clipped = sum(1 for v in vals if v >= 32767 or v <= -32768)
    return dict(ch=ch, bits=sw * 8, sr=sr, dur=nf / sr, peak_db=20 * math.log10(peak), rms_db=20 * math.log10(rms),
                edge=edge, clipped=clipped, size=os.path.getsize(path))


def check(path):
    a = analyze(path)
    errs = []
    if (a["ch"], a["bits"], a["sr"]) != (2, 16, SR):
        errs.append("format is not 2ch/16bit/48k")
    if not 0.05 <= a["dur"] <= 1.5:
        errs.append("duration outside 0.05–1.5 s")
    if a["clipped"]:
        errs.append("clipping")
    if a["peak_db"] > -0.9:
        errs.append("tepe > -0.9 dBFS")
    if abs(a["rms_db"] - TARGET_RMS_DBFS) > 3.0:
        errs.append("RMS differs from the target by >3 dB")
    if a["edge"] > EDGE_MAX:
        errs.append("discontinuity at the ends (click risk)")
    if a["size"] > 120_000:
        errs.append("file >120 KB")
    return a, errs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "sounds-candidates"))
    ap.add_argument("--check-only", metavar="DIR")
    args = ap.parse_args()
    out = os.path.abspath(args.check_only or args.out)
    manifest, bad = [], 0
    if not args.check_only:
        os.makedirs(out, exist_ok=True)
        for name, (fn, *_rest) in SOUNDS.items():
            write_wav(os.path.join(out, name), finish(fn()))
    for name, (_fn, event, algo, usage) in SOUNDS.items():
        p = os.path.join(out, name)
        a, errs = check(p)
        h = hashlib.sha256(open(p, "rb").read()).hexdigest()
        manifest.append(dict(file=name, event=event, algorithm=algo, usage=usage, sha256=h,
                             duration_s=round(a["dur"], 3), peak_dbfs=round(a["peak_db"], 1),
                             rms_dbfs=round(a["rms_db"], 1), bytes=a["size"], errors=errs))
        bad += bool(errs)
        print(("OK  " if not errs else "FAIL"), name, f"{a['dur']:.2f}s peak {a['peak_db']:.1f} rms {a['rms_db']:.1f} dBFS {a['size']}B", errs or "")
    if not args.check_only:
        with open(os.path.join(out, "MANIFEST.json"), "w", encoding="utf-8") as f:
            json.dump(manifest, f, ensure_ascii=False, indent=2)
            f.write("\n")
    print("total", len(SOUNDS), "files,", bad, "faulty")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
