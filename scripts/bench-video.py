#!/usr/bin/env python3
"""Video path benchmark profiles (Windows, REAL GPU) - wrapper of bench_video.

Use:
  python scripts/bench-video.py <dir of bench_video.exe> [--src synthetic|screen] [--mon N] [--enc nvenc]
                                [--tag name] [--reps 1] [--quick] [--out result.jsonl]
bench_video run is executed for every profile; METRIK lines go to JSONL, a summary table at the end.
Default --src synthetic: the screen is NOT used (synthetic source inside the GPU, 3840x2160, production GPU path).
--src screen: the chosen monitor is covered with a content window (~15 s per profile), real DXGI capture.
Profile coverage: 720p30, 1080p30/60, 1440p60, 2160p30/60; static / scrolling / high motion; several viewers.
A target higher than the source monitor's native resolution is not upscaled (computeTargetSize).
"""
import json
import os
import re
import subprocess
import sys
import time

bindir = sys.argv[1]
args = sys.argv[2:]


def opt(name, default):
    return args[args.index(name) + 1] if name in args else default


mon = opt("--mon", "0")
src = opt("--src", "synthetic")
enc = opt("--enc", "nvenc")
tag = opt("--tag", "olcum")
reps = int(opt("--reps", "1"))
out = opt("--out", f"bench-video-{time.strftime('%Y%m%d-%H%M%S')}.jsonl")
quick = "--quick" in args
exe = os.path.join(bindir, "bench_video.exe")

# (name, height, fps, kbps, content, viewers)
profiles = [
    ("720p30-kaydirma", 720, 30, 4000, "scroll", 1),
    ("1080p30-kaydirma", 1080, 30, 6000, "scroll", 1),
    ("1080p60-statik", 1080, 60, 8000, "static", 1),
    ("1080p60-kaydirma", 1080, 60, 8000, "scroll", 1),
    ("1080p60-hareket", 1080, 60, 12000, "motion", 1),
    ("1440p60-kaydirma", 1440, 60, 16000, "scroll", 1),
    ("2160p30-kaydirma", 2160, 30, 20000, "scroll", 1),
    ("2160p60-kaydirma", 2160, 60, 40000, "scroll", 1),
    ("2160p60-hareket", 2160, 60, 40000, "motion", 1),
    ("1080p60-kaydirma-4izleyici", 1080, 60, 8000, "scroll", 4),
]
if quick:
    profiles = [p for p in profiles if p[0] in ("1080p60-kaydirma", "2160p60-kaydirma", "1080p60-hareket")]


def metric(line):
    d = {}
    for k, v in re.findall(r"(\w+)=(\S+)", line):
        try:
            d[k] = float(v)
        except ValueError:
            d[k] = v
    return d


rows = []
with open(out, "a", encoding="utf-8") as f:
    for name, h, fps, kbps, content, viewers in profiles:
        for rep in range(reps):
            cmd = [exe, "run", "--src", src, "--mon", mon, "--h", str(h), "--fps", str(fps), "--kbps", str(kbps), "--content",
                   content, "--enc", enc, "--viewers", str(viewers), "--secs", "10", "--warm", "3",
                   "--tag", f"{tag}:{name}"]
            r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
            m = next((metric(l) for l in r.stdout.splitlines() if l.startswith("METRIK video_bench")), None)
            if not m:
                print(f"{name}: no METRIK line (rc {r.returncode})\n{r.stdout[-800:]}")
                continue
            m.update(profile=name, rep=rep, enc=enc, src=src)
            f.write(json.dumps(m, ensure_ascii=False) + "\n")
            rows.append(m)
            print(f"{name} [{rep}] fps {m['fps_kod']:.1f}/{m['fps_sunum']:.1f} c2s p50 {m['c2s_p50']:.2f} p99 "
                  f"{m['c2s_p99']:.2f} ms | cpu {m['cpu_hat']:.1f}% | page faults/frame {m['sayfa_hatasi_kare']:.0f}"
                  f"| new/kare {m['new_kare']:.1f}", flush=True)

cols = [("fps_kod", "fpsK", 6, 1), ("fps_sunum", "fpsS", 6, 1), ("yakalama_p50", "yak50", 7, 2), ("map_p50", "map50", 7, 2),
        ("convert_p50", "cnv50", 7, 2), ("kodlama_p50", "kod50", 7, 2), ("c2s_p50", "c2s50", 7, 2),
        ("c2s_p99", "c2s99", 7, 2), ("aralik_p99", "ara99", 7, 1), ("cozme_p50", "coz50", 7, 2),
        ("aktarim_p50", "akt50", 7, 2), ("qvf_p50", "qvf50", 7, 2), ("s2p_p50", "s2p50", 7, 1), ("cpu_hat", "cpu%", 6, 1),
        ("sayfa_hatasi_kare", "sh/k", 6, 0), ("new_kare", "new/k", 6, 1), ("kbps", "kbps", 7, 0),
        ("gpu_nv_VideoEncode", "enc%", 6, 1), ("gpu_nv_VideoDecode", "dec%", 6, 1), ("gpu_nv_3D", "3D%", 6, 1),
        ("vram_mb", "vram", 6, 0)]
print(f"\n{'profil':<28}" + "".join(f"{c[1]:>{c[2]}}" for c in cols))
for m in rows:
    print(f"{m['profile']:<28}" + "".join(f"{m.get(c[0], float('nan')):>{c[2]}.{c[3]}f}" for c in cols))
print(f"\nResult file: {out}")
