#!/usr/bin/env python3
"""Idle process + thread CPU breakdown (iteration 16.1/16.2). SYNTHETIC: offscreen, software rendering,
null audio backend (no real microphone/speaker opened), synthetic server on 127.0.0.1 only, temporary profile.

Modes:
  login      login screen (no server)
  connected  connected to a server, outside a voice channel
  voice      in a voice channel (TELSIZ_AUTOJOIN=1), silent wait
  muted      in a voice channel, muted (app:toggleMute)
CPU: 100% = one core. Measurement window: --window s after the settle time.

    python scripts/bench-threads.py --exe C:/telsiz-build/client/Sona.exe --mode login,connected,voice,muted --runs 3
"""
import argparse, ctypes, os, shutil, socket, statistics, subprocess, sys, tempfile, time
from ctypes import wintypes

import psutil

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
k32 = ctypes.windll.kernel32
k32.OpenThread.restype = wintypes.HANDLE


def tname(tid):
    h = k32.OpenThread(0x0800, False, tid)   # THREAD_QUERY_LIMITED_INFORMATION
    if not h: return "?"
    buf = ctypes.c_wchar_p()
    try:
        if k32.GetThreadDescription(h, ctypes.byref(buf)) >= 0 and buf.value: return buf.value
    finally:
        k32.CloseHandle(h)
    return ""


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def run_once(exe, mode, settle, window):
    work = tempfile.mkdtemp(prefix="sona-thr-")
    os.makedirs(os.path.join(work, "Telsiz"))
    with open(os.path.join(work, "Telsiz", "Telsiz.ini"), "w") as f:
        f.write("[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\n")
    total = int((settle + window + 5) * 1000)
    steps = f"idle:{total};quit"
    env = dict(os.environ, TELSIZ_PROFILE_DIR=work, TELSIZ_MULTI="1", QT_QPA_PLATFORM="offscreen",
               QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
               TELSIZ_NULL_AUDIO="1", TELSIZ_LINKPREVIEW_OFFLINE="1")
    srv = None
    if mode != "login":
        port = free_port()
        srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                                "--channels", "3", "--users", "10", "--history", "50"],
                               stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        time.sleep(0.5)
        env["TELSIZ_AUTOCONNECT"] = f"127.0.0.1:{port}|olcum|test|legacy"
        env["TELSIZ_AUTONAME"] = "olcum"
        if mode in ("voice", "muted"): env["TELSIZ_AUTOJOIN"] = "1"
        if mode == "muted": steps = f"waitsession:15000;wait:1500;app:toggleMute;idle:{total};quit"
    env["TELSIZ_UI_BENCH"] = steps
    env["TELSIZ_UI_METRICS"] = os.path.join(work, "m.jsonl")
    p = subprocess.Popen([exe], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ps = psutil.Process(p.pid)
        time.sleep(settle)
        a = {t.id: t.user_time + t.system_time for t in ps.threads()}
        c0 = ps.cpu_times(); t0 = time.time()
        time.sleep(window)
        b = {t.id: t.user_time + t.system_time for t in ps.threads()}
        c1 = ps.cpu_times(); dt = time.time() - t0
        names = {i: tname(i) for i in b}
        tot = ((c1.user + c1.system) - (c0.user + c0.system)) / dt * 100
        per = {}
        for i in b:
            n = names[i] or f"tid{i}"
            per[n] = per.get(n, 0.0) + (b[i] - a.get(i, 0)) / dt * 100
        return {"cpu": tot, "threads": len(b), "per": per, "rss": ps.memory_info().rss / 2**20}
    finally:
        try: p.kill(); p.wait(15)
        except Exception: pass
        if srv: srv.kill()
        shutil.rmtree(work, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--mode", default="login,connected")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--settle", type=float, default=25.0, help="wait before measuring (s); the sign-in highlight ends at 20 s")
    ap.add_argument("--window", type=float, default=10.0)
    ap.add_argument("--label", default="")
    a = ap.parse_args()
    for mode in a.mode.split(","):
        rs = [run_once(a.exe, mode, a.settle, a.window) for _ in range(a.runs)]
        med = lambda xs: statistics.median(xs)
        dsp = [r["per"].get("telsiz-audio-dsp", 0.0) for r in rs]
        main_t = [max((v for k, v in r["per"].items() if not k.startswith("telsiz") and not k.startswith("Qt")), default=0)
                  for r in rs]
        print(f"{a.label} {mode:9s} process CPU median %{med([r['cpu'] for r in rs]):.2f}"
              f"(runs {', '.join(f'{r['cpu']:.2f}' for r in rs)}) · telsiz-audio-dsp %{med(dsp):.2f} ·"
              f"threads {med([r['threads'] for r in rs]):.0f} · RSS {med([r['rss'] for r in rs]):.0f} MB")
        top = sorted(rs[len(rs) // 2]["per"].items(), key=lambda kv: -kv[1])[:5]
        print("    top:", ", ".join(f"{k} %{v:.2f}" for k, v in top))
        sys.stdout.flush()


if __name__ == "__main__":
    main()
