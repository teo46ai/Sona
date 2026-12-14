#!/usr/bin/env python3
"""
Chat + link preview measurement (iteration 15.2.1): 1000 synthetic messages, a YouTube link in every 4th message.

  python scripts/bench-embed.py --exe C:/telsiz-build/client/Sona.exe [--seed-cache] [--runs 3] [--label new]

The network is NOT used: TELSIZ_LINKPREVIEW_OFFLINE=1 refuses every HTTP request and writes "linkpreview-offline <host>";
these lines are the number of "preview requests started" (measures the difference of the one request per link rule). --seed-cache seeds
the profile's L2 disk cache (15.2.1+ only): warm start. Only bench steps present in old versions too are used
(for comparison with an old binary).

Output (every run and median): chat_filled (ms), main thread busy time in the startup idle phase, frame interval p95/p99
and longest busy slice in the scroll phase, idle busy time after a room change, number of requests started.
"""
import argparse, json, os, shutil, socket, statistics, subprocess, sys, tempfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
from chat_embed_regression import seed_cache   # noqa: E402  (same disk record format)

SCENARIO = "waitsession:20000;idle:4000:open;scroll:2;wait:500;select:1;wait:1500;select:0;idle:3000:switch;quit"


def free_port():
    s = socket.socket(); s.bind(("127.0.0.1", 0)); p = s.getsockname()[1]; s.close(); return p


def run_once(exe, history, links, seed):
    work = tempfile.mkdtemp(prefix="sona-bench-embed-")
    os.makedirs(os.path.join(work, "Telsiz"))
    with open(os.path.join(work, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f:
        f.write("[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\nlinkPreviews=true\n")
    if seed: seed_cache(os.path.join(work, "cache", "linkpreviews"), history + 400, links)
    metrics = os.path.join(work, "metrics.jsonl")
    port = free_port()
    srv = subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "ui_synth_server.py"), "--port", str(port),
                            "--channels", "4", "--users", "20", "--history", str(history), "--links", str(links),
                            "--base-time", "1765000000000"], stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    time.sleep(0.6)
    env = dict(os.environ)
    env.update({"TELSIZ_PROFILE_DIR": work, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "QT_QPA_PLATFORM": "offscreen",
                "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
                "QT_FORCE_STDERR_LOGGING": "1", "TELSIZ_UI_METRICS": metrics, "TELSIZ_UI_METRICS_OBJ": "0",
                "TELSIZ_LINKPREVIEW_OFFLINE": "1", "TELSIZ_UI_BENCH": SCENARIO,
                "TELSIZ_AUTOCONNECT": f"127.0.0.1:{port}|benchembed|test|legacy"})
    try:
        p = subprocess.run([exe], env=env, capture_output=True, timeout=180)
        log = (p.stdout + p.stderr).decode("utf-8", "replace")
    finally:
        srv.kill()
    rec = []
    if os.path.exists(metrics):
        for line in open(metrics, encoding="utf-8"):
            try: rec.append(json.loads(line))
            except ValueError: pass
    shutil.rmtree(work, ignore_errors=True)
    marks = {r["name"]: r["t"] for r in rec if r.get("type") == "mark"}
    ph = {r["name"]: r for r in rec if r.get("type") == "phase"}
    def g(name, key): return ph.get(name, {}).get(key)
    def busy(name):   # from per second samples: main thread busy time (ms) and mean CPU over the phase
        ss = [r for r in rec if r.get("type") == "sample" and r.get("phase") == name]
        return (round(sum(r.get("busy_ms", 0) for r in ss), 1) if ss else None,
                round(statistics.mean(r.get("main_cpu", 0) for r in ss), 1) if ss else None)
    ob, oc = busy("open"); sb, sc = busy("switch")
    return {
        "chat_filled_ms": marks.get("chat_filled"),
        "session_ms": marks.get("session"),
        "open_busy_ms": ob, "open_cpu": oc, "open_busy_max": g("open", "busy_max"),
        "scroll_int_p95": g("scroll", "int_p95"), "scroll_int_p99": g("scroll", "int_p99"),
        "scroll_busy_max": g("scroll", "busy_max"), "scroll_dropped": g("scroll", "dropped"),
        "switch_busy_ms": sb, "switch_cpu": sc,
        "requests": sum(1 for l in log.splitlines() if "linkpreview-offline" in l),
        "rc": p.returncode,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--history", type=int, default=1000)
    ap.add_argument("--links", type=int, default=4)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--seed-cache", action="store_true")
    ap.add_argument("--label", default="")
    a = ap.parse_args()
    runs = [run_once(a.exe, a.history, a.links, a.seed_cache) for _ in range(a.runs)]
    for i, r in enumerate(runs): print(f"  run {i + 1}:" + json.dumps(r, ensure_ascii=False))
    med = {}
    for k in runs[0]:
        vals = [r[k] for r in runs if isinstance(r.get(k), (int, float))]
        med[k] = round(statistics.median(vals), 2) if vals else None
    print(f"ORTANCA {a.label}: " + json.dumps(med, ensure_ascii=False))
    return 0 if all(r["rc"] == 0 for r in runs) else 1


if __name__ == "__main__":
    sys.exit(main())
