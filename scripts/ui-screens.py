#!/usr/bin/env python3
"""
Interface visual regression comparison (iteration 7): compares window images of two binaries in the same state
pixel by pixel. To verify that performance changes did not change the appearance.

  python scripts/ui-screens.py --a C:/telsiz-build/client/Sona_base.exe --b C:/telsiz-build/client/Sona.exe

- QT_QPA_PLATFORM=offscreen + software scene graph (no window opened; not GPU rendering), isolated profile,
  null audio, synthetic data with fixed timestamps from tools/ui_synth_server.py.
- For every state the related dialog is opened with TELSIZ_UI, TELSIZ_SCREENSHOT is taken after the entry transition ends.
Baseline mode (UI modernisation: when the design changes on purpose, pixel equality is sought not between two binaries
but against a saved baseline):
  python scripts/ui-screens.py --b Sona.exe --save-baseline C:/sona-ui-base        # save the baseline
  python scripts/ui-screens.py --b Sona.exe --baseline C:/sona-ui-base             # compare with the baseline
  --scale 1.5 / 2 : high DPI run with QT_SCALE_FACTOR (keep the baseline folder separate per scale)
Exit code: 0 = all images equal (or within --tol), 1 = differences (difference image in the --out folder).
Needed: Pillow, numpy.
"""
import argparse, os, shutil, socket, subprocess, sys, tempfile, time

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def shot(exe, ui, out_png, base_time, connect=True, delay=3200, ui_delay=1800, extra_env=None, port=0):
    profile = tempfile.mkdtemp(prefix="sona-shot-")
    os.makedirs(os.path.join(profile, "Telsiz"))
    with open(os.path.join(profile, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f:
        f.write("[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\n")
    env = dict(os.environ)
    env.update({"TELSIZ_PROFILE_DIR": profile, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "QT_QPA_PLATFORM": "offscreen",
                "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
                "TELSIZ_SCREENSHOT": out_png, "TELSIZ_SCREENSHOT_DELAY": str(delay)})
    if ui: env.update({"TELSIZ_UI": ui, "TELSIZ_UI_DELAY": str(ui_delay)})
    env.update(extra_env or {})
    srv = None
    if connect:
        port = port or free_port()
        srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                                "--channels", "6", "--users", "24", "--history", "60", "--file-every", "7",
                                "--base-time", str(base_time)], stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        time.sleep(0.6)
        env["TELSIZ_AUTOCONNECT"] = f"127.0.0.1:{port}|bench|test|legacy"
    try:
        subprocess.run([exe], env=env, timeout=60, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    finally:
        if srv: srv.kill()
        shutil.rmtree(profile, ignore_errors=True)
    return os.path.exists(out_png)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--a", default="")
    ap.add_argument("--b", required=True)
    ap.add_argument("--save-baseline", default="", help="save the --b images into this folder as the baseline")
    ap.add_argument("--baseline", default="", help="compare against the saved baseline in this folder instead of --a")
    ap.add_argument("--scale", default="", help="QT_SCALE_FACTOR (high DPI run)")
    ap.add_argument("--out", default=os.path.join(tempfile.gettempdir(), "sona-ui-screens"))
    ap.add_argument("--tol", type=int, default=0, help="number of differing pixels allowed")
    # Noise floor: comparing the same binary with itself, time dependent items differ by at most 2 levels
    ap.add_argument("--level", type=int, default=2, help="channel differences up to this level (inclusive) count as noise")
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    if not (a.a or a.save_baseline or a.baseline):
        ap.error("--a, --save-baseline ya da --baseline gerekli")
    os.makedirs(a.out, exist_ok=True)
    extra = {"QT_SCALE_FACTOR": a.scale} if a.scale else None
    if a.save_baseline: os.makedirs(a.save_baseline, exist_ok=True)
    # today 12:00 local time: "Bugün"/"Dün" labels and clock times equal in both runs
    lt = time.localtime()
    base_time = int(time.mktime((lt.tm_year, lt.tm_mon, lt.tm_mday, 12, 0, 0, 0, 0, -1)) * 1000)
    img = os.path.join(ROOT, "client", "assets", "sona.png")
    states = [("connect", None, False), ("main", None, True)]
    states += [(f"settings{p}", f"settings:{p}", True) for p in range(7)]
    # no "stream" (start streaming) state: live screen/window thumbnails capture the real desktop and differ every run
    states += [("switcher", "switcher", True), ("roomedit", "roomedit:1", True),
               ("sounds", "sounds:message", True), ("activities", "activities", True), ("image", f"image:{img}", True)]
    if a.only: states = [s for s in states if s[0] in a.only.split(",")]
    bad = 0
    for name, ui, conn in states:
        pa, pb = os.path.join(a.out, f"{name}_a.png"), os.path.join(a.out, f"{name}_b.png")
        # the server address shows in settings: same port in both runs (fixed port in baseline modes)
        port = 17991 if (a.save_baseline or a.baseline) else free_port()
        if a.save_baseline:
            dst = os.path.join(a.save_baseline, f"{name}.png")
            ok = shot(a.b, ui, dst, base_time, conn, port=port, extra_env=extra)
            print(f"{name:12s} {'saved' if ok else 'NO SCREENSHOT'}"); bad += 0 if ok else 1
            continue
        if a.baseline:
            pa = os.path.join(a.baseline, f"{name}.png")
            oka = os.path.exists(pa)
        else:
            oka = shot(a.a, ui, pa, base_time, conn, port=port, extra_env=extra)
        okb = shot(a.b, ui, pb, base_time, conn, port=port, extra_env=extra)
        if not (oka and okb):
            print(f"{name:12s} NO SCREENSHOT (a={oka}, b={okb})"); bad += 1; continue
        ia = np.asarray(Image.open(pa).convert("RGBA"), dtype=np.int16)
        ib = np.asarray(Image.open(pb).convert("RGBA"), dtype=np.int16)
        if ia.shape != ib.shape:
            print(f"{name:12s} BOYUT FARKLI {ia.shape} / {ib.shape}"); bad += 1; continue
        d = np.abs(ia - ib).max(axis=2)
        n = int((d > a.level).sum())
        if n > a.tol:
            bad += 1
            ys, xs = np.nonzero(d > a.level)
            Image.fromarray(((d > a.level) * 255).astype(np.uint8)).save(os.path.join(a.out, f"{name}_diff.png"))
            print(f"{name:12s} DIFF {n} pixels, box x {xs.min()}..{xs.max()} y {ys.min()}..{ys.max()}, largest {int(d.max())}")
        else:
            print(f"{name:12s} same ({ia.shape[1]}x{ia.shape[0]}, differing pixels {n})")
    if a.save_baseline:
        print("TABAN:", a.save_baseline, "—", "tamam" if bad == 0 else f"{bad} states not captured")
        sys.exit(1 if bad else 0)
    print("RESULT:", "ALL IMAGES IDENTICAL" if bad == 0 else f"{bad} durumda fark", "—", a.out)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
