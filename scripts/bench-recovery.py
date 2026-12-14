#!/usr/bin/env python3
"""Client recovery (FEC/NACK/jitter buffer/Opus FEC-PLC) network profile matrix.

Runs the real client code (StreamReceiver, JitterBuffer + Opus) in an in-process network simulator:
loss × one way delay (RTT = 2×) × jitter × duplicate. Needs no netem (no root).

Use:
  python scripts/bench-recovery.py <test_binary_dir> [output.jsonl] [--quick] [--seeds N] [--video-only]
  (Windows: C:\\telsiz-build\\client ; Linux: client build directory)
  --seeds N : runs every video profile with N different loss sequences (seed 1234, 1..N-1), reports the mean.
Exit code: 1 on threshold violation (voice continuity < 95% at loss ≤ 10%; permanent video frame loss > 5% or
not shown frames (permanent loss + full frames dropped while waiting for a keyframe) > 5%, at loss ≤ 5%).
"""
import json
import os
import re
import subprocess
import sys
import time

bindir = sys.argv[1]
out = sys.argv[2] if len(sys.argv) > 2 and not sys.argv[2].startswith("--") else f"recovery-{time.strftime('%Y%m%d-%H%M%S')}.jsonl"
quick = "--quick" in sys.argv
video_only = "--video-only" in sys.argv
seeds = int(sys.argv[sys.argv.index("--seeds") + 1]) if "--seeds" in sys.argv else 1
seed_list = [1234] + list(range(1, seeds))
ext = ".exe" if os.name == "nt" else ""
video = os.path.join(bindir, "test_video_recovery" + ext)
audio = os.path.join(bindir, "test_audio_pipeline" + ext)
env = dict(os.environ, QT_QPA_PLATFORM="offscreen")


def metric(line):
    return {k: float(v) for k, v in re.findall(r"(\w+)=([-\d.]+)", line)}


def fec_k(loss):   # StreamSender::adaptTick policy (raw loss ‰): ≥60→4, ≥25→6, ≥6→10, else 0
    pm = loss * 10
    return 4 if pm >= 60 else 6 if pm >= 25 else 10 if pm >= 6 else 0


losses = [0, 1, 3, 5, 10, 20]
owds = [10, 25, 50, 100, 150] if not quick else [25, 100]
rows, fails = [], []
with open(out, "w", encoding="utf-8") as f:
    for loss in losses:
        for owd in owds:
            runs = []
            for seed in seed_list:
                r = subprocess.run([video, str(loss), str(fec_k(loss)), str(owd), "8", "0", str(seed)],
                                   capture_output=True, text=True, encoding="utf-8", errors="replace", env=env,
                                   timeout=120)
                m = next((metric(l) for l in r.stdout.splitlines() if l.startswith("METRIK video")), None)
                t = next((metric(l) for l in r.stdout.splitlines() if l.startswith("TANI video")), {})
                if m:
                    m.update(t)
                    m.update(kind="video_run", rtt_ms=2 * owd, seed=seed)
                    f.write(json.dumps(m) + "\n")
                    runs.append(m)
                else:
                    fails.append(f"video loss %{loss} owd {owd} seed {seed}: no METRIK line (rc {r.returncode})")
            if runs:
                keys = [k for k in runs[0] if isinstance(runs[0][k], (int, float)) and all(k in x for x in runs)]
                m = {k: sum(x[k] for x in runs) / len(runs) for k in keys}
                m.update(kind="video", rtt_ms=2 * owd, n=len(runs))
                m.setdefault("gosterilmeyen", m["kare_kaybi"])
                rows.append(m); f.write(json.dumps(m) + "\n")
                lost_pct = 100.0 * m["kare_kaybi"] / max(1, m["kare"])
                hidden_pct = 100.0 * m["gosterilmeyen"] / max(1, m["kare"])
                if loss <= 5 and lost_pct > 5:
                    fails.append(f"video loss %{loss} RTT {2*owd}: permanent frame loss %{lost_pct:.1f}")
                if loss <= 5 and hidden_pct > 5:
                    fails.append(f"video loss %{loss} RTT {2*owd}: frames not shown %{hidden_pct:.1f}")
    for loss in (losses if not video_only else []):
        for jit, base in ([(5, 10), (12, 40), (30, 100), (50, 150)] if not quick else [(12, 40), (50, 150)]):
            for dup in ([0, 5] if not quick else [0]):
                r = subprocess.run([audio, str(loss), str(jit), str(base), str(dup)], capture_output=True, text=True,
                                   encoding="utf-8", errors="replace", env=env, timeout=120)
                m = next((metric(l) for l in r.stdout.splitlines() if l.startswith("METRIK ses")), None)
                if m:
                    m.update(kind="audio")
                    rows.append(m); f.write(json.dumps(m) + "\n")
                    if loss <= 10 and m["sureklilik"] < 95.0:
                        fails.append(f"audio loss %{loss} jitter {jit} base {base} dup {dup}: continuity %{m['sureklilik']:.1f}")
                else:
                    fails.append(f"audio loss %{loss}: no METRIK line (rc {r.returncode})")

print(f"\nVIDEO (300 frames, 30 fps, 640x360 ~2 Mbps x264; same FEC K policy as StreamSender;"
      f"average of {len(seed_list)} seeds)")
print(f"{'loss%':>7}{'RTT ms':>8}{'fecK':>6}{'frame loss':>12}{'not shown':>15}{'keyfr.':>9}{'FEC':>6}"
      f"{'NACK':>6}{'RTX':>6}{'late RTX':>9}{'perm.‰':>9}")
for m in rows:
    if m["kind"] == "video":
        print(f"{m['kayip']:>7.0f}{m['rtt_ms']:>8.0f}{m['fecK']:>6.0f}{m['kare_kaybi']:>12.1f}{m['gosterilmeyen']:>15.1f}"
              f"{m['anahtar_istek']:>9.1f}{m['fec']:>6.0f}{m['nack']:>6.0f}{m['rtx']:>6.0f}"
              f"{m.get('gec_rtx', float('nan')):>9.0f}{m['kalici_kayip_permil']:>9.0f}")
print(f"\nAUDIO (500 × 20 ms Opus 64 kbps, FEC on)")
print(f"{'loss%':>7}{'jitterσ':>8}{'base':>7}{'dup%':>7}{'continuity%':>12}{'real%':>8}{'FEC':>6}{'PLC':>6}{'gaps':>7}{'first ms':>9}{'target':>7}")
for m in rows:
    if m["kind"] == "audio":
        print(f"{m['kayip']:>7.0f}{m['jitter']:>8.0f}{m['taban']:>7.0f}{m['kopya']:>7.0f}{m['sureklilik']:>12.2f}{m.get('gercek_oran', float('nan')):>8.2f}"
              f"{m['fec']:>6.0f}{m['plc']:>6.0f}{m['bosluk']:>7.0f}{m['ilk_calma_ms']:>7.0f}{m['hedef_cerceve']:>6.0f}")
print(f"\nResult file: {out}")
print("RESULT:", ("FAILED\n" + "\n  ".join(fails)) if fails else "ALL RECOVERY THRESHOLDS MET")
sys.exit(1 if fails else 0)
