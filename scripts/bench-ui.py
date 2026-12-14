#!/usr/bin/env python3
"""
Interface (QML) performance benchmark — iteration 7.

  python scripts/bench-ui.py [--exe C:/telsiz-build/client/Sona.exe] [--mode offscreen] [--only startup,idle] [--repeat 3]

For every scenario:
- isolated profile folder (TELSIZ_PROFILE_DIR; the user's settings / Start menu are not touched),
- no real audio device is opened (TELSIZ_NULL_AUDIO=1), single instance check skipped (TELSIZ_MULTI=1),
- if needed tools/ui_synth_server.py (protocol v4 subset, TCP only) is started with synthetic data,
- in-app measurement TELSIZ_UI_METRICS (client/src/app/UiMetrics.cpp) + scenario TELSIZ_UI_BENCH,
- process CPU / working set / private memory / GPU engine + VRAM are sampled FROM OUTSIDE (psutil + PDH): the cost of the measuring tool
  does not enter the application's CPU (the cost of in-app measurement is measured separately with the 'overhead' scenario).

Modes:
  offscreen  QT_QPA_PLATFORM=offscreen + software scene graph. No window is opened; frame/render times are NOT real GPU
             rendering (CPU rasterisation). For object counts, binding/signal load, main thread and
             comparative (before/after) measurement.
Result: one JSON per scenario into the --out folder + summary on screen.
"""
import argparse, ctypes, json, os, shutil, socket, statistics, subprocess, sys, tempfile, time
from ctypes import wintypes

try:
    import psutil
except ImportError:
    print("psutil gerekli: pip install psutil"); sys.exit(2)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# ------------------------------------------------------------------ PDH (GPU engine + VRAM, by process id)
class Pdh:
    def __init__(self):
        self.ok = False
        try:
            self.p = ctypes.WinDLL("pdh")
        except OSError:
            return
        self.q = wintypes.HANDLE()
        if self.p.PdhOpenQueryW(None, None, ctypes.byref(self.q)) != 0: return
        self.eng = wintypes.HANDLE(); self.ded = wintypes.HANDLE()
        self.p.PdhAddEnglishCounterW(self.q, "\\GPU Engine(*)\\Utilization Percentage", None, ctypes.byref(self.eng))
        self.p.PdhAddEnglishCounterW(self.q, "\\GPU Process Memory(*)\\Dedicated Usage", None, ctypes.byref(self.ded))
        self.p.PdhCollectQueryData(self.q)
        self.ok = True

    def _array(self, c):
        class FMT(ctypes.Structure):
            _fields_ = [("CStatus", wintypes.DWORD), ("pad", wintypes.DWORD), ("doubleValue", ctypes.c_double)]
        class ITEM(ctypes.Structure):
            _fields_ = [("szName", wintypes.LPWSTR), ("FmtValue", FMT)]
        size = wintypes.DWORD(0); count = wintypes.DWORD(0)
        PDH_FMT_DOUBLE, NOCAP = 0x200, 0x8000
        r = self.p.PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | NOCAP, ctypes.byref(size), ctypes.byref(count), None)
        if size.value == 0: return []
        buf = (ctypes.c_byte * size.value)()
        if self.p.PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | NOCAP, ctypes.byref(size), ctypes.byref(count), buf) != 0:
            return []
        items = ctypes.cast(buf, ctypes.POINTER(ITEM))
        return [(items[i].szName, items[i].FmtValue.doubleValue) for i in range(count.value) if items[i].FmtValue.CStatus in (0, 1)]

    def sample(self, pid):
        if not self.ok or self.p.PdhCollectQueryData(self.q) != 0: return None, None
        tag = f"pid_{pid}_"
        eng = {}
        for n, v in self._array(self.eng):
            if tag in n and "engtype_" in n:
                t = n.split("engtype_")[1]
                eng[t] = eng.get(t, 0) + v
        ded = sum(v for n, v in self._array(self.ded) if tag in n)
        return eng, ded / 1048576.0


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def write_ini(profile, settings):
    d = os.path.join(profile, "Telsiz"); os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "Telsiz.ini"), "w", encoding="utf-8") as f:
        f.write("[ui]\n")
        for k, v in settings.items(): f.write(f"{k}={v}\n")


def pctl(v, p):
    if not v: return 0
    v = sorted(v); i = max(0, min(len(v) - 1, int(-(-p * len(v) // 100)) - 1)); return v[i]


def run(args, name, bench, server=None, env_extra=None, settings=None, timeout=180, profile=None, keep_profile=False,
        fixed=None):
    port = free_port()
    own_profile = profile is None
    profile = profile or tempfile.mkdtemp(prefix="sona-ui-")
    st = {"graphicsApi": "software" if args.mode == "offscreen" else "auto", "closeToTray": "false",
          "startMenuShortcut": "false"}
    st.update(settings or {})
    write_ini(profile, st)
    metrics = os.path.join(args.out, f"{name}.jsonl")
    env = dict(os.environ)
    env.update({"TELSIZ_PROFILE_DIR": profile, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1"})
    if bench is not None:
        env.update({"TELSIZ_UI_METRICS": metrics, "TELSIZ_UI_BENCH": bench})
    elif os.path.exists(metrics):
        os.remove(metrics)
    if fixed: timeout = fixed[1] / 1000.0 + 2
    if args.mode == "offscreen":
        env["QT_QPA_PLATFORM"] = "offscreen"
        # the offscreen font database is empty (boxes): use Windows fonts, realistic text layout cost
        env["QT_QPA_FONTDIR"] = os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts")
    srv = None
    if server is not None:
        srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port)] + server,
                               stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        time.sleep(0.6)
        env["TELSIZ_AUTOCONNECT"] = f"127.0.0.1:{port}|bench|test|legacy"
    env.update(env_extra or {})
    log = open(os.path.join(args.out, f"{name}.log"), "w", encoding="utf-8", errors="replace")
    t_launch = time.time()
    proc = subprocess.Popen([args.exe], env=env, stdout=log, stderr=subprocess.STDOUT)
    ext = []
    pdh = Pdh() if args.gpu else None
    try:
        ps = psutil.Process(proc.pid)
        create = ps.create_time()
        last_cpu = None
        deadline = time.time() + timeout
        while proc.poll() is None and time.time() < deadline:
            try:
                ct = ps.cpu_times(); mi = ps.memory_info(); now = time.time()
                cpu = ct.user + ct.system
                row = {"t": (now - create) * 1000.0, "rss": mi.rss / 1048576.0, "priv": getattr(mi, "private", 0) / 1048576.0,
                       "threads": ps.num_threads(), "handles": ps.num_handles() if hasattr(ps, "num_handles") else 0}
                if last_cpu is not None: row["cpu"] = (cpu - last_cpu[0]) / (now - last_cpu[1]) * 100.0
                last_cpu = (cpu, now)
                if pdh:
                    eng, ded = pdh.sample(proc.pid)
                    if eng is not None: row["gpu"] = round(sum(eng.values()), 2); row["vram"] = round(ded, 1); row["gpu_eng"] = eng
                ext.append(row)
            except psutil.Error:
                break
            time.sleep(args.interval)
        if proc.poll() is None:
            proc.kill(); rc = "timeout"
        else:
            rc = proc.returncode
    finally:
        if srv: srv.kill()
        log.close()
    internal = []
    if os.path.exists(metrics):
        for line in open(metrics, encoding="utf-8"):
            try: internal.append(json.loads(line))
            except ValueError: pass
    if own_profile and not keep_profile: shutil.rmtree(profile, ignore_errors=True)
    res = summarize(name, internal, ext, rc)
    if fixed:   # run without measurement: fixed window [t0, t1] ms
        win = [e for e in ext if fixed[0] <= e["t"] <= fixed[1] and "cpu" in e]
        if win:
            res["phases"]["fixed"] = {"cpu_avg": round(statistics.mean(e["cpu"] for e in win), 2),
                                      "rss_max": round(max(e["rss"] for e in win), 1), "priv_max": round(max(e["priv"] for e in win), 1),
                                      "n": len(win)}
    res["launch_wall"] = t_launch
    json.dump({"summary": res, "internal": internal, "external": ext}, open(os.path.join(args.out, f"{name}.json"), "w"), indent=1)
    return res


def summarize(name, internal, ext, rc):
    marks = {r["name"]: r["t"] for r in internal if r.get("type") == "mark"}
    out = {"name": name, "rc": rc, "marks": marks, "phases": {}, "objects": {}}
    for r in internal:
        if r.get("type") == "objects": out["objects"][r.get("label") or str(len(out["objects"]))] = r
        if r.get("type") == "error": out.setdefault("errors", []).append(r["msg"])
    for r in internal:
        if r.get("type") != "phase": continue
        t1 = r["t"]; t0 = t1 - r["dur"]
        win = [e for e in ext if t0 + 1000 <= e["t"] <= t1 and "cpu" in e]   # first second is transition
        samp = [s for s in internal if s.get("type") == "sample" and t0 < s["t"] <= t1]
        ph = dict(r)
        if win:
            ph["cpu_avg"] = round(statistics.mean(e["cpu"] for e in win), 2)
            ph["cpu_p95"] = round(pctl([e["cpu"] for e in win], 95), 2)
            ph["rss_max"] = round(max(e["rss"] for e in win), 1)
            ph["priv_max"] = round(max(e["priv"] for e in win), 1)
            g = [e["gpu"] for e in win if "gpu" in e]
            if g: ph["gpu_avg"] = round(statistics.mean(g), 2); ph["vram_max"] = round(max(e["vram"] for e in win if "vram" in e), 1)
        if samp:
            ph["main_cpu_avg"] = round(statistics.mean(s["main_cpu"] for s in samp), 2)
            ph["busy_ms_per_s"] = round(statistics.mean(s["busy_ms"] for s in samp), 2)
            sig = {}
            for s in samp:
                for k, v in s.get("sig", {}).items(): sig[k] = sig.get(k, 0) + v
            secs = max(1.0, r["dur"] / 1000.0)
            ph["sig_per_s"] = {k: round(v / secs, 2) for k, v in sorted(sig.items(), key=lambda x: -x[1]) if v}
            obj = [s for s in samp if "items" in s]
            if obj:
                last = obj[-1]
                for k in ("items", "visible_items", "detached_items", "timers_running", "anims_running", "obj_ms"):
                    ph[k] = last[k]
        out["phases"][r["name"]] = ph
    if ext:
        out["rss_max"] = round(max(e["rss"] for e in ext), 1); out["priv_max"] = round(max(e["priv"] for e in ext), 1)
    return out


# ------------------------------------------------------------------------------------------- senaryolar
def scenarios(args):
    S = {}
    small = ["--channels", "3", "--users", "10", "--history", "100"]
    S["startup"] = lambda i: run(args, f"startup_{i}", "idle:2500:startup;quit")
    S["idle"] = lambda i: run(args, f"idle_noconn_{i}", "wait:3000;idle:20000:idle_noconn;snapshot:end;quit")
    S["idle_conn"] = lambda i: run(args, f"idle_conn_{i}", "waitsession:15000;wait:3000;idle:20000:idle_conn;snapshot:end;quit",
                                   server=small)
    S["idle_voice"] = lambda i: run(args, f"idle_voice_{i}", "waitsession:15000;wait:3000;idle:20000:idle_voice;quit",
                                    server=small, env_extra={"TELSIZ_AUTOJOIN": "1"})
    # measurement off (no TELSIZ_UI_METRICS): external sampling only, connected idle; compare with 'idle_conn'
    S["overhead_off"] = lambda i: run(args, f"overhead_off_{i}", None, server=small, fixed=(8000, 28000))
    S["overhead"] = lambda i: run(args, f"overhead_{i}", "wait:3000;idle:20000:idle_noconn_obj0;quit",
                                  env_extra={"TELSIZ_UI_METRICS_OBJ": "0", "TELSIZ_UI_METRICS_MS": "5000"})
    for n in (100, 1000, 10000):
        srv = ["--channels", "3", "--users", "50", "--history", str(n), "--file-every", "25"]
        S[f"chat{n}"] = (lambda n, srv: lambda i: run(
            args, f"chat{n}_{i}",
            "waitsession:30000;wait:2000;snapshot:loaded;idle:5000:chat_idle;scroll:2;channels:12;select:0;idle:10000:flood;snapshot:end;quit",
            server=srv + ["--flood", "20", "--at", "28", "--dur", "14"]))(n, srv)
    big = ["--channels", "100", "--users", "1000", "--history", "1000", "--img-avatars", "--file-every", "40",
           "--churn", "20", "--typing", "2", "--avatar-change", "5", "--at", "12", "--dur", "15"]
    S["scale"] = lambda i: run(args, f"scale_{i}", "waitsession:30000;wait:2000;snapshot:loaded;idle:8000:scale_idle;idle:15000:churn;snapshot:end;quit",
                               server=big)
    S["dialogs"] = lambda i: run(args, f"dialogs_{i}", "waitsession:15000;wait:2000;snapshot:before;dialogs:30;snapshot:after;settings:20;snapshot:after2;quit",
                                 server=small)
    S["reconnect"] = lambda i: run(args, f"reconnect_{i}", "waitsession:15000;wait:2000;snapshot:before;reconnect:10;wait:2000;snapshot:after;quit",
                                   server=small)
    S["watch"] = lambda i: run(args, f"watch_{i}", "waitsession:15000;wait:2000;snapshot:before;watch:15:1000;snapshot:after;quit",
                               server=small + ["--stream-user"])
    # 7F: connected + flowing chat and user changes, window visible / hidden (tray) / minimized
    bg = small[:4] + ["--users", "60", "--flood", "4", "--churn", "4", "--typing", "1", "--at", "6", "--dur", "60"]
    S["background"] = lambda i: run(args, f"background_{i}",
                                    "waitsession:15000;wait:3000;idle:12000:bg_visible;hide;idle:12000:bg_hidden;show;minimize;"
                                    "idle:12000:bg_minimized;show;wait:1500;snapshot:end;quit", server=bg)
    return S


def fmt(res):
    m = res["marks"]
    lines = [f"== {res['name']} (rc={res['rc']}, RSS max {res.get('rss_max')} MB, private max {res.get('priv_max')} MB)"]
    if m:
        lines.append("   marks ms:" + ", ".join(f"{k}={v:.0f}" for k, v in sorted(m.items(), key=lambda x: x[1])))
    for k, p in res["phases"].items():
        if k == "fixed":
            lines.append(f"   [fixed window] cpu {p['cpu_avg']}%, RSS max {p['rss_max']} MB, private max {p['priv_max']} MB ({p['n']} samples)")
            continue
        s = (f"   [{k}] cpu {p.get('cpu_avg', '-')}% (main {p.get('main_cpu_avg', '-')}%), busy {p.get('busy_ms_per_s', '-')} ms/s"
             f"max {p.get('busy_max')} ms, frames {p['frames']} ({p['fps']}/s) interval p50/95/99 {p['int_p50']}/{p['int_p95']}/{p['int_p99']}"
             f"render p50/95/99 {p['render_p50']}/{p['render_p95']}/{p['render_p99']} dropped {p['dropped']}")
        if p.get("actions"):
            s += f", action {p['actions']} calls p50/95/max {p.get('call_p50')}/{p.get('call_p95')}/{p.get('call_max')} to frame p50/95 {p.get('toframe_p50')}/{p.get('toframe_p95')}"
        if "items" in p:
            s += f", items {p['items']} (visible {p['visible_items']}, off scene {p['detached_items']}), timers {p['timers_running']}, anim {p['anims_running']}"
        if p.get("gpu_avg") is not None: s += f", GPU {p['gpu_avg']}% VRAM {p.get('vram_max')} MB"
        lines.append(s)
        if p.get("sig_per_s"):
            lines.append("      sinyal/sn: " + ", ".join(f"{a}={b}" for a, b in list(p["sig_per_s"].items())[:8]))
    for k, o in res["objects"].items():
        lines.append(f"   objects[{k}]: QObject {o['qobjects']}, items {o['items']}, off scene {o['detached_items']},"
                     f"timers {o['timers_running']}/{o['timers_total']}, anim {o['anims_running']}/{o['anims_total']}")
    if res.get("errors"): lines.append("   ERROR:" + "; ".join(res["errors"]))
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.environ.get("SONA_EXE", "C:/telsiz-build/client/Sona.exe"))
    ap.add_argument("--mode", default="offscreen", choices=["offscreen"])
    ap.add_argument("--only", default="startup,idle,idle_conn,overhead,chat100,chat1000,chat10000,scale,dialogs,reconnect,watch")
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--interval", type=float, default=0.5)
    ap.add_argument("--gpu", action="store_true", help="Sample PDH GPU engine/VRAM (the sampler itself runs in this script)")
    ap.add_argument("--out", default=os.path.join(tempfile.gettempdir(), "sona-bench-ui"))
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    S = scenarios(args)
    allres = []
    for name in args.only.split(","):
        if name not in S: print("bilinmeyen senaryo:", name); continue
        for i in range(args.repeat):
            r = S[name](i)
            allres.append(r)
            print(fmt(r), flush=True)
    json.dump(allres, open(os.path.join(args.out, "summary.json"), "w"), indent=1)
    print("Results:", args.out)


if __name__ == "__main__":
    main()
