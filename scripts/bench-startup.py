#!/usr/bin/env python3
"""
Startup measurement (iteration 15.2.2): short, local, no real network.

  python scripts/bench-startup.py --exe C:/telsiz-build/client/Sona.exe [--runs 3] [--mode none|auto|both] [--label x]

Modes:
  none : startup without connection (login screen)
  auto : automatic connection with TELSIZ_AUTOCONNECT to tools/ui_synth_server.py (local, plain TCP old mode); 300 messages
  saved: the user's real automatic sign-in: a saved server marked "connect automatically" in the profile (password with Windows DPAPI,
         in the application's own format; only in a temporary profile and with the "test" password) → tryAutoConnect path
  offline: same as saved, but no server (closed local port; it. 16.1)
It. 16.1 additions: idle CPU in two windows (early: 5–10 s, late: last 5 s; 100% = one core), fps/main thread
busy time in the same windows (UiMetrics samples), idle_stable (first moment after session/first frame where busy time is
< 5 ms/s in 2 consecutive samples), --render software|d3d11 (d3d11: opens a real window, uses the desktop; only with user approval).
Measures (TELSIZ_UI_METRICS marks): app/single/controller/services (if present; 15.2.2+), main, engine, shown,
first_frame, usable, session, chat_filled; longest uninterrupted main thread busy time in the first 4 s; RSS in the first 3 s;
RSS and mean CPU after 30 s idle (time with --idle). The first run is "cold" (new profile; the operating system file
cache may be warm from the previous run; a real cold disk start is not measured), later ones are "warm" with the same profile.
"""
import argparse, json, os, shutil, socket, statistics, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARKS = ("app", "single", "controller", "services", "main", "engine", "shown", "first_frame", "usable", "session", "chat_filled", "main_ready")


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def protect(pw):
    """Equivalent of SecureStore::protect (dp1:): CryptProtectData + the application's fixed extra entropy."""
    import base64, ctypes
    from ctypes import wintypes
    class BLOB(ctypes.Structure):
        _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]
    def blob(b):
        buf = ctypes.create_string_buffer(b, len(b)); return BLOB(len(b), ctypes.cast(buf, ctypes.POINTER(ctypes.c_char))), buf
    data, d1 = blob(pw.encode()); ent, d2 = blob(b"Telsiz/v1/server-password"); out = BLOB()
    if not ctypes.windll.crypt32.CryptProtectData(ctypes.byref(data), "Telsiz", ctypes.byref(ent), None, None, 1, ctypes.byref(out)):
        raise OSError("CryptProtectData")
    enc = ctypes.string_at(out.pbData, out.cbData); ctypes.windll.kernel32.LocalFree(out.pbData)
    return "dp1:" + base64.b64encode(enc).decode()


def write_profile(work, saved_port=None, render="software"):
    ini = f"[ui]\ngraphicsApi={render}\ncloseToTray=false\nstartMenuShortcut=false\n"
    if saved_port:
        lst = [{"name": "yerel", "host": "127.0.0.1", "port": saved_port, "username": "startbench", "password": protect("test"),
                "autoConnect": True, "pin": "", "legacyInsecure": True}]
        js = json.dumps(lst, separators=(",", ":")).replace("\\", "\\\\").replace('"', '\\"')
        ini += '\n[servers]\nlist="@ByteArray(' + js + ')"\n'
    with open(os.path.join(work, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f: f.write(ini)


def run(exe, work, mode, idle_s, render="software"):
    import psutil
    metrics = os.path.join(work, "metrics.jsonl")
    if os.path.exists(metrics): os.remove(metrics)
    env = dict(os.environ)
    env.update({"TELSIZ_PROFILE_DIR": work, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1",
                "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
                "TELSIZ_UI_METRICS": metrics, "TELSIZ_UI_METRICS_OBJ": "0", "TELSIZ_LINKPREVIEW_OFFLINE": "1",
                "TELSIZ_UI_BENCH": f"idle:4000:boot;idle:{idle_s * 1000}:steady;quit"})
    if render == "software": env["QT_QPA_PLATFORM"] = "offscreen"
    srv = None
    if mode == "offline":
        write_profile(work, free_port(), render)   # nobody listening: connection refused/times out
    if mode in ("auto", "saved"):
        port = free_port()
        srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                                "--channels", "8", "--users", "60", "--history", "300", "--links", "6",
                                "--base-time", "1765000000000"], stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        time.sleep(0.5)
        if mode == "auto": env["TELSIZ_AUTOCONNECT"] = f"127.0.0.1:{port}|startbench|test|legacy"
        else: write_profile(work, port, render)
    p = subprocess.Popen([exe], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ps = psutil.Process(p.pid)
    t_start = time.time()
    time.sleep(3.0)
    try: rss_start = ps.memory_info().rss
    except psutil.Error: rss_start = None
    time.sleep(max(0.0, 5.0 - (time.time() - t_start)))
    try:
        c0 = ps.cpu_times(); e0 = time.time(); time.sleep(5); c1 = ps.cpu_times(); e1 = time.time()
        early_cpu = ((c1.user + c1.system) - (c0.user + c0.system)) / (e1 - e0) * 100
    except psutil.Error:
        early_cpu = None
    time.sleep(max(0.0, idle_s - 1.5 - (time.time() - t_start)))
    try:
        cpu0 = ps.cpu_times(); t0 = time.time()
        time.sleep(5)
        cpu1 = ps.cpu_times(); t1 = time.time()
        idle_cpu = ((cpu1.user + cpu1.system) - (cpu0.user + cpu0.system)) / (t1 - t0) * 100
        rss_idle = ps.memory_info().rss
    except psutil.Error:
        idle_cpu = rss_idle = None
    try: p.wait(timeout=60)
    except subprocess.TimeoutExpired: p.kill()
    if srv: srv.kill()
    rec = []
    if os.path.exists(metrics):
        for line in open(metrics, encoding="utf-8"):
            try: rec.append(json.loads(line))
            except ValueError: pass
    marks = {r["name"]: r["t"] for r in rec if r.get("type") == "mark"}
    boot = next((r for r in rec if r.get("type") == "phase" and r.get("name") == "boot"), {})
    first_samples = [r for r in rec if r.get("type") == "sample" and r.get("t", 1e9) < 4500]
    out = {k: marks.get(k) for k in MARKS}
    out["busy_max_first4s"] = max([boot.get("busy_max", 0)] + [s.get("busy_max", 0) for s in first_samples])
    out["rss_3s_mb"] = round(rss_start / 1048576, 1) if rss_start else None
    out["rss_idle_mb"] = round(rss_idle / 1048576, 1) if rss_idle else None
    out["idle_cpu_pct"] = round(idle_cpu, 2) if idle_cpu is not None else None
    out["early_cpu_pct"] = round(early_cpu, 2) if early_cpu is not None else None
    samples = [r for r in rec if r.get("type") == "sample"]
    def win(a, b, key):
        v = [s.get(key, 0) for s in samples if a <= s.get("t", -1) < b]
        return round(statistics.mean(v), 2) if v else None
    out["early_fps"] = win(5000, 10000, "fps"); out["early_busy_ms"] = win(5000, 10000, "busy_ms")
    out["late_fps"] = win((idle_s - 1.5) * 1000, 1e12, "fps"); out["late_busy_ms"] = win((idle_s - 1.5) * 1000, 1e12, "busy_ms")
    start_at = out.get("session") or out.get("first_frame") or 0
    stable = None
    for a, b in zip(samples, samples[1:]):
        if a.get("t", 0) > start_at and a.get("busy_ms", 99) < 5 and b.get("busy_ms", 99) < 5:
            stable = a["t"]; break
    out["idle_stable"] = stable
    out["blocks"] = [[r["t0"], r["ms"]] for r in rec if r.get("type") == "block" and r.get("t0", 1e9) < 6000][:6]
    out["rc"] = p.returncode
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--mode", default="both", choices=("none", "auto", "saved", "offline", "both", "all"))
    ap.add_argument("--render", default="software", choices=("software", "d3d11"))
    ap.add_argument("--idle", type=int, default=30, help="total duration for the idle measurement (s)")
    ap.add_argument("--label", default="")
    a = ap.parse_args()
    modes = ("none", "auto") if a.mode == "both" else ("none", "auto", "saved") if a.mode == "all" else (a.mode,)
    for mode in modes:
        work = tempfile.mkdtemp(prefix="sona-start-")
        os.makedirs(os.path.join(work, "Telsiz"))
        write_profile(work, None, a.render)
        runs = [run(a.exe, work, mode, a.idle, a.render) for _ in range(a.runs)]
        shutil.rmtree(work, ignore_errors=True)
        for i, r in enumerate(runs):
            print(f"  {mode} {'cold' if i == 0 else 'warm'} {i + 1}:" + json.dumps(r, ensure_ascii=False))
        warm = runs[1:] or runs
        med = {}
        for k in runs[0]:
            if k == "blocks": continue
            v = [r[k] for r in warm if isinstance(r.get(k), (int, float))]
            med[k] = round(statistics.median(v), 2) if v else None
        print(f"ORTANCA-ILIK {a.label} {mode}: " + json.dumps(med, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
