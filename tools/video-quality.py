#!/usr/bin/env python3
"""Compares bench_video --dump outputs (development/measurement tool only).

Use:
  python tools/video-quality.py A.raw [B.raw] [--color]

  A, B   : raw frame dumps with a "SONADUMP <nv12|yuv420p> <W> <H> <full|video>" header
  A and B : Y/U/V PSNR and Y SSIM (8x8 window, Wang 2004 constants)
  --color: largest difference between the mean YUV measured in the synthetic "color" pattern (8 bars + 16 grey steps)
           and the values expected for BT.709 limited/full range (catches colour matrix/range errors)
Needs: numpy
"""
import sys

import numpy as np


def load(path):
    with open(path, "rb") as f:
        head = f.readline().decode("ascii").split()
        assert head[0] == "SONADUMP", path
        fmt, w, h, rng = head[1], int(head[2]), int(head[3]), head[4]
        data = np.frombuffer(f.read(), dtype=np.uint8)
    y = data[: w * h].reshape(h, w).astype(np.float64)
    rest = data[w * h:]
    if fmt == "nv12":
        uv = rest[: w * (h // 2)].reshape(h // 2, w // 2, 2).astype(np.float64)
        u, v = uv[..., 0], uv[..., 1]
    else:
        n = (w // 2) * (h // 2)
        u = rest[:n].reshape(h // 2, w // 2).astype(np.float64)
        v = rest[n: 2 * n].reshape(h // 2, w // 2).astype(np.float64)
    return {"w": w, "h": h, "range": rng, "y": y, "u": u, "v": v}


def psnr(a, b):
    mse = np.mean((a - b) ** 2)
    return float("inf") if mse == 0 else 10 * np.log10(255.0 ** 2 / mse)


def ssim(a, b, win=8):
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    h, w = (a.shape[0] // win) * win, (a.shape[1] // win) * win
    a = a[:h, :w].reshape(h // win, win, w // win, win).swapaxes(1, 2)
    b = b[:h, :w].reshape(h // win, win, w // win, win).swapaxes(1, 2)
    ma, mb = a.mean(axis=(2, 3)), b.mean(axis=(2, 3))
    va, vb = a.var(axis=(2, 3)), b.var(axis=(2, 3))
    cov = ((a - ma[..., None, None]) * (b - mb[..., None, None])).mean(axis=(2, 3))
    s = ((2 * ma * mb + c1) * (2 * cov + c2)) / ((ma ** 2 + mb ** 2 + c1) * (va + vb + c2))
    return float(s.mean())


def expected(rgb, full):
    r, g, b = (c / 255.0 for c in rgb)
    y = 0.2126 * r + 0.7152 * g + 0.0722 * b
    cb, cr = (b - y) / 1.8556, (r - y) / 1.5748
    if full:
        return 255 * y, 128 + 255 * cb, 128 + 255 * cr
    return 16 + 219 * y, 128 + 224 * cb, 128 + 224 * cr


def color_check(d):
    w, h, full = d["w"], d["h"], d["range"] == "full"
    bars = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0), (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]
    worst = 0.0
    rows = []
    patches = [(bars[i], (i + 0.5) / 8, 0.25) for i in range(8)]
    patches += [((g * 17,) * 3, (g + 0.5) / 16, 0.75) for g in range(16)]
    for rgb, fx, fy in patches:
        cx, cy = int(fx * w), int(fy * h)
        r = max(2, min(w // 64, h // 16))
        ys = d["y"][cy - r: cy + r, cx - r: cx + r].mean()
        us = d["u"][(cy - r) // 2: (cy + r) // 2, (cx - r) // 2: (cx + r) // 2].mean()
        vs = d["v"][(cy - r) // 2: (cy + r) // 2, (cx - r) // 2: (cx + r) // 2].mean()
        ey, eu, ev = expected(rgb, full)
        diff = max(abs(ys - ey), abs(us - eu), abs(vs - ev))
        worst = max(worst, diff)
        rows.append(f"  RGB{rgb}: measured Y/U/V {ys:6.1f}/{us:6.1f}/{vs:6.1f}  expected {ey:6.1f}/{eu:6.1f}/{ev:6.1f}  difference {diff:4.1f}")
    return worst, rows


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    color = "--color" in sys.argv
    if not args:
        print(__doc__)
        return 2
    ds = [load(p) for p in args]
    for p, d in zip(args, ds):
        print(f"{p}: {d['w']}x{d['h']} range={d['range']}")
        if color:
            worst, rows = color_check(d)
            print("\n".join(rows))
            print(f"METRIK renk dosya={p} en_buyuk_fark={worst:.1f}")
    if len(ds) == 2:
        a, b = ds
        assert (a["w"], a["h"]) == (b["w"], b["h"]), "sizes differ"
        py, pu, pv = psnr(a["y"], b["y"]), psnr(a["u"], b["u"]), psnr(a["v"], b["v"])
        s = ssim(a["y"], b["y"])
        print(f"METRIK kalite psnr_y={py:.2f} psnr_u={pu:.2f} psnr_v={pv:.2f} ssim_y={s:.5f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
