#!/usr/bin/env python3
"""Resource management benchmarks (iteration 11). SYNTHETIC: synthetic GPU source, local loop, offscreen; no real screen/microphone/game.

  python scripts/bench-resource.py hidden <client_dir> [--reps 3] [--secs 15] [--only 1080|2160]
      visible / presentation paused / + GPU->CPU transfer thinned (bench_video --hidden), audio in the same process (10 speakers)
  python scripts/bench-resource.py game <client_dir> [--reps 3] [--secs 15]
      4K60 stream + audio with a SYNTHETIC game-like CPU load (game_sim; NORMAL class): Sona process class ABOVE_NORMAL (today) vs NORMAL (G1)
      Measure: game frame time p95/p99 (ms) + Sona fps/c2s p99/audio p99/overrun. The result is NOT a real game FPS gain.

Manages only the processes it started; does not touch a running Sona. Do not run other heavy work during measurement.
"""
import argparse, ctypes, os, re, statistics, subprocess, sys, time

QT_BIN = os.environ.get("SONA_QT_BIN", r"C:\Qt\6.8.3\msvc2022_64\bin")   # Qt bin directory; set SONA_QT_BIN on another machine
KV = re.compile(r"(\w+)=([^\s]+)")
NORMAL_PRIORITY_CLASS = 0x00000020
ABOVE_NORMAL_PRIORITY_CLASS = 0x00008000
PROCESS_SET_INFORMATION = 0x0200


def env():
    e = dict(os.environ)
    e["PATH"] = QT_BIN + os.pathsep + e.get("PATH", "")
    return e


def parse(out):
    d = {}
    for ln in out.splitlines():
        if ln.startswith("METRIK ") or ln.startswith("GAME "):
            for k, v in KV.findall(ln):
                try: d[k] = float(v)
                except ValueError: pass
    return d


def set_class(pid, cls):
    h = ctypes.windll.kernel32.OpenProcess(PROCESS_SET_INFORMATION, False, pid)
    if not h: return False
    ok = ctypes.windll.kernel32.SetPriorityClass(h, cls)
    ctypes.windll.kernel32.CloseHandle(h)
    return bool(ok)


def video_cmd(cd, h, hidden, secs, tag):
    kbps = 40000 if h == 2160 else 12000
    c = [os.path.join(cd, "bench_video.exe"), "run", "--src", "synthetic", "--sw", "3840", "--sh", "2160", "--h", str(h), "--fps", "60",
         "--kbps", str(kbps), "--content", "motion", "--enc", "nvenc", "--secs", str(secs), "--warm", "3", "--audio", "10", "--tag", tag]
    if hidden: c += ["--hidden", hidden]
    return c


def med(xs): return statistics.median(xs) if xs else float("nan")


def cmd_hidden(a):
    keys = ["fps_sunum", "cpu_hat", "ozel_mb", "vram_mb", "gpu_nv_Copy", "gpu_nv_3D", "aktarim_p99", "cozme_p99", "kodlama_p99", "c2s_p99",
            "dsp_p99", "play_p99", "play_over", "cap_over", "overflow", "underrun", "atlanan_aktarim"]
    for h in ([1080, 2160] if not a.only else [int(a.only)]):
        res = {m: [] for m in ("visible", "pause", "throttle")}
        for r in range(a.reps):
            for m in ("visible", "pause", "throttle"):   # interleaved in order
                p = subprocess.run(video_cmd(a.client, h, "" if m == "visible" else m, a.secs, f"{m}{h}"), env=env(), capture_output=True, text=True, errors="replace")
                d = parse(p.stdout)
                if "cpu_hat" not in d:
                    print(f"  WARNING: {m} {h}p measurement not obtained:\n{p.stdout[-400:]}\n{p.stderr[-300:]}")
                    continue
                res[m].append(d)
                time.sleep(2)
        print(f"\n### {h}p60 visible / paused (E1) / paused + thinned transport (E2) — median ({a.reps} runs)")
        print("| metric | visible | pause | pause+throttle |\n|---|---|---|---|")
        for k in keys:
            row = [med([d.get(k, float("nan")) for d in res[m]]) for m in ("visible", "pause", "throttle")]
            print(f"| {k} | " + " | ".join(f"{v:.2f}" for v in row) + " |")


def cmd_game(a):
    keys = ["fps_sunum", "c2s_p99", "kodlama_p99", "dsp_p99", "play_p99", "play_over", "cap_over", "underrun", "cpu_hat"]
    res = {c: [] for c in ("oyun_tek", "sona_above", "sona_normal")}
    gm = {c: [] for c in res}
    games = os.path.join(a.client, "game_sim.exe")
    for r in range(a.reps):
        for cond in ("oyun_tek", "sona_above", "sona_normal"):
            vp = None
            if cond != "oyun_tek":
                vp = subprocess.Popen(video_cmd(a.client, 2160, "", a.secs + 8, cond), env=env(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
                time.sleep(4.5)   # let initialize (ABOVE_NORMAL) + warm-up finish
                if cond == "sona_normal" and not set_class(vp.pid, NORMAL_PRIORITY_CLASS):
                    print("WARNING: could not change the process priority class")
            g = subprocess.run([games, str(os.cpu_count()), str(a.secs), "10", "60"], capture_output=True, text=True)
            gm[cond].append(parse(g.stdout))
            if vp:
                out, _ = vp.communicate(timeout=120)
                res[cond].append(parse(out))
            time.sleep(3)
    print(f"\n### Synthetic game load (game_sim, {os.cpu_count()} threads, 10 ms/frame @60) + Sona 4K60 stream + 10 speakers — median ({a.reps} runs)")
    print("| metric | game alone | Sona ABOVE_NORMAL (today) | Sona NORMAL (G1) |\n|---|---|---|---|")
    for k in ("ft_p50", "ft_p95", "ft_p99", "ft_max", "late", "frames"):
        row = [med([d.get(k, float("nan")) for d in gm[c]]) for c in ("oyun_tek", "sona_above", "sona_normal")]
        print(f"| oyun {k} | " + " | ".join(f"{v:.2f}" for v in row) + " |")
    for k in keys:
        row = [med([d.get(k, float("nan")) for d in res[c]]) for c in ("oyun_tek", "sona_above", "sona_normal")]
        print(f"| Sona {k} | " + " | ".join(f"{v:.2f}" for v in row) + " |")


class FT(ctypes.Structure):
    _fields_ = [("lo", ctypes.c_uint32), ("hi", ctypes.c_uint32)]


def cpu_s(pid):
    """Total CPU time of the process (s). Only the process we started ourselves."""
    h = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
    if not h: return None
    c, e, k, u = FT(), FT(), FT(), FT()
    ctypes.windll.kernel32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(k), ctypes.byref(u))
    ctypes.windll.kernel32.CloseHandle(h)
    t = lambda f: ((f.hi << 32) | f.lo) / 1e7
    return t(k) + t(u)


def free_port():
    import socket
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def cmd_app(a):
    """Application level: real Sona.exe offscreen + mock server, connected and idle. off/visible vs active/hidden (E3). Needs a TELSIZ_FAULT_INJECTION build (TELSIZ_HIDE)."""
    import tempfile, shutil
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    exe = os.path.join(a.client, "Sona.exe")
    conds = {"kapali_gorunur": ("off", ""), "aktif_gizli": ("active", "1"), "aktif_gorunur": ("active", "")}
    res = {c: [] for c in conds}
    for r in range(a.reps):
        for c, (mode, hide) in conds.items():
            port = free_port()
            work = tempfile.mkdtemp(prefix="sona-res-")
            srv = subprocess.Popen([sys.executable, os.path.join(root, "tools", "mock_server.py"), "--port", str(port)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(1.0)
            e = env()
            e.update({"TELSIZ_PROFILE_DIR": work, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "QT_QPA_PLATFORM": "offscreen",
                      "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"), "TELSIZ_RESOURCE": mode,
                      "TELSIZ_ADAPTIVE": "off", "TELSIZ_HEALING": "off", "TELSIZ_AUTOCONNECT": f"127.0.0.1:{port}|restest|test|legacy"})
            if hide: e["TELSIZ_HIDE"] = hide
            p = subprocess.Popen([exe], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(12)
            c0 = cpu_s(p.pid); t0 = time.time()
            time.sleep(a.secs)
            c1 = cpu_s(p.pid); t1 = time.time()
            p.kill(); p.wait(timeout=10); srv.kill(); srv.wait(timeout=10)
            shutil.rmtree(work, ignore_errors=True)
            if c0 is not None and c1 is not None: res[c].append(100.0 * (c1 - c0) / (t1 - t0))
    print(f"\n### App connected and idle, process CPU % (one core=100), {a.secs} s x {a.reps} runs, median [min-max]")
    for c, v in res.items():
        print(f"| {c} | {med(v):.2f} [{min(v):.2f}-{max(v):.2f}] |" if v else f"| {c} | not measured |")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=["hidden", "game", "app"])
    ap.add_argument("client")
    ap.add_argument("--reps", type=int, default=3)
    ap.add_argument("--secs", type=int, default=15)
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    {"hidden": cmd_hidden, "game": cmd_game, "app": cmd_app}[a.mode](a)


if __name__ == "__main__":
    sys.exit(main())
