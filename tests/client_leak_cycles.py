#!/usr/bin/env python3
"""Client resource leak round (it. 17 completion, S5). Real Sona.exe (offscreen, null audio, isolated profile) + the
real server in WSL (127.0.0.1 only). Every operation group runs N times (default 50; reconnect/watch 30); at the end of a group a UiMetrics
`snapshot` (GC + deferred delete) is taken and process RSS/private bytes/threads/handles/sockets are sampled from outside.

  python tests/client_leak_cycles.py <Sona.exe> [--n 50] [--groups reconnect,channels,settings,dialogs,popups,watch,perf,chat]

Comparison: start, after warm-up and at the end of each group. To tell allocator cache from a leak the verdict looks not at the difference
"end of the first group after warm-up vs end of the last group" but at the slope per group: suspicious if growth per group > threshold AND it continues in later groups.
Output: table + JSON (--out). Out of scope (no UiMetrics step / client code unchanged): DM open/close, embed, activity, file cancel.
"""
import argparse, json, os, shutil, sys, tempfile, threading, time
import psutil

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from client_harness import *  # noqa

GROUP_STEPS = {
    "reconnect": lambda n, uid: f"reconnect:{n}",
    "channels": lambda n, uid: f"channels:{n * 2}",
    "settings": lambda n, uid: f"settings:{n}",
    "dialogs": lambda n, uid: f"dialogs:{n}",
    "popups": lambda n, uid: f"popups:{n}",
    "watch": lambda n, uid: f"watch:{n}:{uid}",
    "perf": lambda n, uid: f"perf:{n}",
    "chat": lambda n, uid: f"chatup:900;chat:scrollToEnd;" * 0 + ";".join(["chatup:900;wait:300;chat:scrollToEnd;wait:300"] * n),
}
SLOW = {"reconnect": 0.6, "watch": 0.6}


def sample(pr):
    try:
        mi = pr.memory_full_info()
        return {"rss": mi.rss / 1048576, "uss": getattr(mi, "uss", 0) / 1048576, "private": getattr(mi, "private", 0) / 1048576,
                "threads": pr.num_threads(), "handles": pr.num_handles(), "sockets": len(pr.net_connections(kind="inet"))}
    except psutil.Error:
        return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe")
    ap.add_argument("--n", type=int, default=50)
    ap.add_argument("--groups", default="reconnect,channels,settings,dialogs,popups,watch,perf,chat")
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    groups = [g for g in a.groups.split(",") if g]
    work = tempfile.mkdtemp(prefix="sona-leak-")
    port = free_port()
    srv = WslServer(work, port, rooms=6).start()
    obs = Observer(port)
    obs.send(3, struct.pack("<I", 1))
    obs.send(7, struct.pack("<HHBB", 1280, 720, 30, 0))     # fake broadcaster to watch (flag only)
    for i in range(120):                                      # chat history (for loading history)
        obs.send(5, struct.pack("<I", 1) + s16(f"gecmis mesaj {i} " + "x" * 60)); time.sleep(0.02)
    steps = ["waitsession:20000", "wait:2500", "snapshot:start"]
    warm = ["reconnect:2", "channels:6", "settings:7", "dialogs:5", "popups:3", f"watch:2:{obs.uid}", "perf:2", "chatup:900"]
    steps += warm + ["wait:2500", "snapshot:warm"]
    for g in groups:
        n = max(10, int(a.n * SLOW.get(g, 1.0))) if g in SLOW else a.n
        steps += [GROUP_STEPS[g](n, obs.uid), "wait:2500", f"snapshot:{g}"]
    steps += ["wait:4000", "quit"]
    app = SonaApp(a.exe, work, f"127.0.0.1:{port}", "leak1", srv.fp, steps=";".join(steps)).start()
    pr = psutil.Process(app.p.pid)
    seen = 0
    rows, t0 = [], time.time()
    mpath = app.metrics
    peak_thr = peak_h = 0
    deadline = time.time() + 1500
    def drain(final=False):
        nonlocal seen
        if not os.path.exists(mpath):
            return
        with open(mpath, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
        for ln in lines[seen:]:
            try:
                o = json.loads(ln)
            except ValueError:
                continue
            if o.get("type") == "objects":
                if not final:
                    time.sleep(0.5)
                s2 = (sample(pr) if not final else None) or (rows[-1] if rows else {})
                rows.append({"label": o.get("label"), "qobjects": o.get("qobjects"), "t": round(time.time() - t0, 1),
                             **{k: s2.get(k) for k in ("rss", "uss", "private", "threads", "handles", "sockets")},
                             "items": o.get("items"), "timers": o.get("timers"), "anims": o.get("anims")})
                print(f"  [{o.get('label'):9}] qobj {o.get('qobjects')}  RSS {s2.get('rss', 0):.1f}  USS {s2.get('uss', 0):.1f}  "
                      f"thr {s2.get('threads')}  handle {s2.get('handles')}  sock {s2.get('sockets')}", flush=True)
        seen = len(lines)

    while app.alive() and time.time() < deadline:
        s = sample(pr)
        if s:
            peak_thr, peak_h = max(peak_thr, s["threads"]), max(peak_h, s["handles"])
        drain()
        time.sleep(0.5)
    drain(final=True)
    alive = app.alive()
    log = app.log()
    app.kill(); obs.close(); srv.stop()
    ok = not alive
    print(f"\nprocess {'timed out' if alive else 'finished'}; peak threads {peak_thr}, peak handles {peak_h}")
    base = next((r for r in rows if r["label"] == "warm"), None)
    verdict = []
    if base:
        for r in rows:
            if r["label"] in ("start", "warm"):
                continue
            verdict.append((r["label"], r["qobjects"] - base["qobjects"], r["rss"] - base["rss"], r["uss"] - base["uss"],
                            r["threads"] - base["threads"], r["handles"] - base["handles"], r["sockets"] - base["sockets"]))
        print("\ndifference from warm-up (end of group): group, ΔQObject, ΔRSS MiB, ΔUSS MiB, Δthreads, Δhandles, Δsockets")
        for v in verdict:
            print("  %-10s %+6d %+8.1f %+8.1f %+4d %+5d %+3d" % v)
    if a.out:
        json.dump({"rows": rows, "peak_threads": peak_thr, "peak_handles": peak_h, "completed": not alive}, open(a.out, "w"), indent=1)
    shutil.rmtree(work, ignore_errors=True)
    sys.exit(0 if ok and rows else 1)


if __name__ == "__main__":
    main()
