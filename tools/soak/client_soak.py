#!/usr/bin/env python3
"""Windows CLIENT soak runner (it. 17 completion, 17.8). The client profile of the server soak runner (soak.py).

Real Sona.exe (offscreen, TELSIZ_NULL_AUDIO fake audio device, isolated profile, TELSIZ_MULTI=1 — does not touch a running Sona) +
a separate local test server (real telsiz-server in WSL, 127.0.0.1 only) + synthetic observer/broadcaster. The client loops through
a UiMetrics step sequence: connect/leave, change room, open/close settings/dialog/profile card/performance panel, watch/unwatch a stream,
scroll chat history. Telemetry: RSS/USS/private bytes/threads/handles/sockets/CPU (from outside, psutil) + UiMetrics QObject.

Same run directory layout and report format: state.json (atomic), telemetry.jsonl (fsync), STOP file, segments, INTERRUPTED is never
PASS, report.md/report.html (helpers of tools/soak/report.py). This is NOT a WSL synthetic test: the client runs on Windows.

  python tools/soak/client_soak.py run --mode smoke|quick|extended|soak|long [--duration S] [--exe Sona.exe]
  python tools/soak/client_soak.py stop|report [latest|<id>]     list
LIMITS (honestly): audio/video RECEPTION is not driven (no real Opus/H.264 from the server); no real microphone/screen/GPU; DM, embed, activity and
file cancel are not in the loop as they have no UiMetrics step (reconnect_app_scenarios.py covers them). The client process is restarted cleanly
about every 55 min (env variable size limit + lifecycle); the slope verdict is within a generation.
"""
import argparse, json, os, shutil, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tests"))
import common as C            # noqa: E402
import report as R            # noqa: E402
import psutil                 # noqa: E402

MODES = {"smoke": 120, "quick": 600, "extended": 3600, "soak": 86400, "long": 259200}
INTERVAL = {"smoke": 5, "quick": 10}
TERMINAL = {"PASS", "FAIL", "FAILED", "DEADLOCK_SUSPECT", "ABORTED_LIMIT", "ABORTED_USER", "INTERRUPTED"}
ROUND_S = 34                      # approximate duration of one step round
MAX_ROUNDS_PER_GEN = 100          # ≈ 57 min; env variable under ~20 KB
HANG_S = 120


_JOB = []


def kill_on_close_job():
    """So child processes (Sona.exe, wsl.exe) are not orphaned if the runner is killed hard (taskkill /F, crash): Windows Job object."""
    import ctypes
    from ctypes import wintypes
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateJobObjectW.restype = wintypes.HANDLE
    k.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
    k.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    k.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    k.GetCurrentProcess.restype = wintypes.HANDLE

    class BASIC(ctypes.Structure):
        _fields_ = [("a", ctypes.c_int64), ("b", ctypes.c_int64), ("LimitFlags", wintypes.DWORD), ("c", ctypes.c_size_t),
                    ("d", ctypes.c_size_t), ("e", wintypes.DWORD), ("f", ctypes.c_size_t), ("g", wintypes.DWORD), ("h", wintypes.DWORD)]

    class EXT(ctypes.Structure):
        _fields_ = [("Basic", BASIC), ("io", ctypes.c_uint64 * 6), ("i", ctypes.c_size_t), ("j", ctypes.c_size_t),
                    ("k", ctypes.c_size_t), ("l", ctypes.c_size_t)]
    job = k.CreateJobObjectW(None, None)
    ext = EXT()
    ext.Basic.LimitFlags = 0x2000                       # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    ok = bool(job) and bool(k.SetInformationJobObject(job, 9, ctypes.byref(ext), ctypes.sizeof(ext))) and bool(k.AssignProcessToJobObject(job, k.GetCurrentProcess()))
    if ok:
        _JOB.append(job)
    else:
        print('WARNING: could not set up the Job object (error %d); orphan processes may remain on a hard kill' % ctypes.get_last_error())
    return ok


def now_iso():
    return time.strftime("%Y-%m-%dT%H:%M:%S%z")


def runs_root(a):
    return os.path.abspath(a.runs or os.environ.get("SONA_SOAK_CLIENT_RUNS") or
                           os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), "sona-soak", "client-runs"))


def load_state(d):
    try:
        return json.load(open(os.path.join(d, "state.json"), encoding="utf-8"))
    except (OSError, ValueError):
        return None


def save_state(d, st):
    C.atomic_write(os.path.join(d, "state.json"), json.dumps(st, ensure_ascii=False, indent=1))


def resolve(root, rid):
    if rid in ("latest", "son"):
        runs = sorted((x for x in os.listdir(root) if os.path.isdir(os.path.join(root, x))), reverse=True) if os.path.isdir(root) else []
        if not runs:
            sys.exit("no run:" + root)
        rid = runs[0]
    d = os.path.join(root, rid)
    if not os.path.isdir(d):
        sys.exit("run not found:" + d)
    return d


def mark_interrupted(root):
    if not os.path.isdir(root):
        return
    for rid in os.listdir(root):
        d = os.path.join(root, rid)
        st = load_state(d)
        if not st or st.get("status") in TERMINAL:
            continue
        if st.get("runner_pid") and psutil.pid_exists(st["runner_pid"]) and st.get("boot") == psutil.boot_time():
            continue
        for sg in st.get("segments", []):
            if not sg.get("end"):
                sg["end"], sg["status"] = st.get("heartbeat") or sg["start"], "INTERRUPTED"
        spid = (st.get("segments") or [{}])[-1].get("server_pid")
        if spid:                                          # orphan test server (only the pid this runner recorded)
            from client_harness import wsl
            wsl(f"grep -q telsiz-server /proc/{spid}/cmdline 2>/dev/null && kill {spid}")
        st["status"], st["status_reason"] = "INTERRUPTED", "the runner ended unexpectedly (last heartbeat %s)" % st.get("heartbeat_iso", "?")
        save_state(d, st)
        print("the previous run was marked INTERRUPTED:", rid)
        try:
            build_report(d)
        except Exception as e:
            print("WARNING: could not produce the report:", e)


def server_sample(srv):
    """The server in WSL: /proc/<pid> (a single wsl call)."""
    from client_harness import wsl
    try:
        r = wsl(f"[ -d /proc/{srv.pid} ] && {{ grep -E '^(VmRSS|VmHWM|Threads):' /proc/{srv.pid}/status; echo fds $(ls /proc/{srv.pid}/fd | wc -l); }}", timeout=20)
    except Exception:
        return {"alive": False}
    d = {}
    for ln in r.stdout.splitlines():
        parts = ln.replace(":", " ").split()
        if len(parts) >= 2 and parts[1].isdigit():
            d[parts[0]] = int(parts[1])
    return {"alive": "VmRSS" in d, "rss_kb": d.get("VmRSS"), "hwm_kb": d.get("VmHWM"), "threads": d.get("Threads"), "fds": d.get("fds")}


def round_steps(uid):
    return [f"reconnect:2", "channels:6", "settings:7", "dialogs:5", "popups:3", f"watch:2:{uid}", "perf:2",
            "chatup:900;wait:300;chat:scrollToEnd", "idle:4000"]


def run_segment(run_dir, st, seg, p, seg_dur):
    from client_harness import WslServer, Observer, SonaApp, free_port, s16
    import struct
    n = seg["n"]
    work = tempfile.mkdtemp(prefix="sona-csoak-")
    port = p["port"] or free_port()
    srv = WslServer(work, port, rooms=6).start()
    seg["server_pid"] = srv.pid
    save_state(run_dir, st)
    obs = Observer(port)
    obs.send(3, struct.pack("<I", 1))
    obs.send(7, struct.pack("<HHBB", 1280, 720, 30, 0))     # synthetic broadcaster to watch (flag)
    for i in range(80):
        obs.send(5, struct.pack("<I", 1) + s16(f"gecmis {i} " + "x" * 60)); time.sleep(0.02)
    tele = open(os.path.join(run_dir, "telemetry.jsonl"), "a")
    stop_file = os.path.join(run_dir, "STOP")
    t_end = seg["start"] + seg_dur
    status, reason = None, ""
    interval = p["interval"]
    gen = 0
    seg["generations"] = []
    while status is None and time.time() < t_end - 5:
        gen += 1
        remain = t_end - time.time()
        rounds = max(1, min(MAX_ROUNDS_PER_GEN, int(remain // ROUND_S)))
        steps = ["waitsession:25000", "wait:2000"]
        for k in range(rounds):
            steps += round_steps(obs.uid) + [f"snapshot:g{gen}r{k}"]
        steps += ["wait:3000", "quit"]
        app = SonaApp(p["exe"], work, f"127.0.0.1:{port}", f"csoak{gen}", srv.fp, steps=";".join(steps),
                      extra_env={"TELSIZ_UI_METRICS_MS": "5000"}).start()
        pr = psutil.Process(app.p.pid)
        pr.cpu_percent(None)
        g0 = time.time()
        seg["generations"].append({"gen": gen, "start": g0, "rounds": rounds, "pid": app.p.pid})
        mpath, seen, last_ui, qobj, busy, blocks = app.metrics, 0, time.time(), None, None, 0
        while True:
            time.sleep(interval)
            now = time.time()
            if os.path.exists(mpath):
                try:
                    lines = open(mpath, encoding="utf-8", errors="replace").read().splitlines()
                except OSError:
                    lines = []
                for ln in lines[seen:]:
                    try:
                        o = json.loads(ln)
                    except ValueError:
                        continue
                    last_ui = now
                    if o.get("type") in ("sample", "objects"):
                        qobj = o.get("qobjects", qobj)
                    if o.get("type") == "sample":
                        busy = o.get("busy_max", busy)
                    if o.get("type") == "block":
                        blocks += 1
                seen = len(lines)
            cl = None
            try:
                mi = pr.memory_full_info()
                cl = {"alive": True, "rss_mb": round(mi.rss / 1048576, 1), "uss_mb": round(getattr(mi, "uss", 0) / 1048576, 1),
                      "private_mb": round(getattr(mi, "private", 0) / 1048576, 1), "threads": pr.num_threads(), "handles": pr.num_handles(),
                      "sockets": len(pr.net_connections(kind="inet")), "cpu_pct": pr.cpu_percent(None)}
            except psutil.Error:
                cl = {"alive": False}
            ss = server_sample(srv)
            row = {"t": round(now, 3), "seg": n, "gen": gen, "elapsed_s": round(now - seg["start"], 1), "client": cl,
                   "ui": {"qobjects": qobj, "busy_max_ms": busy, "blocks_gt50ms": blocks},
                   "server": ss, "mem_avail_mb": int(psutil.virtual_memory().available / 1048576),
                   "disk_mb": round(C.dir_size_mb(run_dir), 1) if hasattr(C, "dir_size_mb") else 0, "obs_alive": obs.alive}
            C.append_jsonl(tele, row)
            st["heartbeat"], st["heartbeat_iso"] = now, now_iso()
            seg["last_elapsed_s"] = round(now - seg["start"], 1)
            save_state(run_dir, st)
            code = app.p.poll()
            if code is not None:
                if code == 0:
                    break                                   # nesil sonu (temiz quit)
                status, reason = "FAILED", f"the client exited unexpectedly (code {code})"
                break
            if not ss.get("alive"):
                status, reason = "FAILED", "test server ended"
                break
            if not obs.alive:
                status, reason = "FAILED", "synthetic observer connection dropped"
                break
            if now - last_ui > HANG_S:
                status, reason = "DEADLOCK_SUSPECT", f"no UiMetrics output for {HANG_S} s (the client may be frozen)"
                break
            if os.path.exists(stop_file):
                status, reason = "ABORTED_USER", "STOP file"
                break
            if cl.get("alive") and cl["rss_mb"] > p["max_client_rss_mb"]:
                status, reason = "ABORTED_LIMIT", f"client RSS {cl['rss_mb']:.0f} MB > {p['max_client_rss_mb']} MB"
                break
            if row["mem_avail_mb"] < p["min_free_ram_mb"]:
                status, reason = "ABORTED_LIMIT", f"free RAM {row['mem_avail_mb']} MB < {p['min_free_ram_mb']} MB"
                break
            if now > t_end + 600:
                status, reason = "FAILED", "the client still had not exited 10 min after the duration ended"
                break
        seg["generations"][-1]["end"] = time.time()
        if status:
            fd = os.path.join(run_dir, "failure")
            os.makedirs(fd, exist_ok=True)
            for src in (app.logf, app.metrics, srv.log):
                try:
                    shutil.copy(src, os.path.join(fd, f"s{n}g{gen}-" + os.path.basename(src)))
                except OSError:
                    pass
            if status == "DEADLOCK_SUSPECT":
                try:
                    subprocess.run(["powershell", "-NoProfile", "-Command", f"Get-Process -Id {app.p.pid} | Select-Object Id,Responding,Threads | Format-List"],
                                   capture_output=True, timeout=20)
                except Exception:
                    pass
        app.kill()
        if not status and os.path.exists(stop_file):
            status, reason = "ABORTED_USER", "STOP file"
    obs.close()
    srv.stop()
    orphans = [q.pid for q in psutil.process_iter(["name"]) if q.info["name"] == "Sona.exe" and q.pid in
               [g["pid"] for g in seg["generations"]]]
    seg["orphans"] = orphans
    shutil.rmtree(work, ignore_errors=True)
    if status:
        return status, reason
    why = verdict(run_dir, st, seg, p)
    return ("PASS", "") if not why else ("FAIL", "; ".join(why))


def gen_trends(rows, seg_n):
    out = []
    gens = sorted({r["gen"] for r in rows if r.get("seg") == seg_n})
    for g in gens:
        pts = [(r["elapsed_s"], r["client"]) for r in rows if r.get("seg") == seg_n and r.get("gen") == g and r["client"].get("alive")]
        if len(pts) < 5:
            continue
        t0 = pts[0][0]
        span = pts[-1][0] - t0
        post = [(t - t0, c) for t, c in pts if t - t0 >= span * R.WARMUP]
        res = {"gen": g, "span_s": span, "judged": span >= R.MIN_JUDGE_S}
        for key, field in (("rss", "rss_mb"), ("uss", "uss_mb"), ("threads", "threads"), ("handles", "handles")):
            fit = R.linfit([t / 3600 for t, _ in post], [c[field] for _, c in post])
            if fit:
                floor = R.SLOPE_FLOOR_MB_H if key in ("rss", "uss") else 2.0
                res[key] = {"slope_h": fit[0], "limit_h": max(floor, 3 * fit[1]), "first": post[0][1][field], "last": post[-1][1][field]}
        out.append(res)
    return out


def verdict(run_dir, st, seg, p):
    rows = R.load_rows(run_dir)
    why = []
    if seg.get("orphans"):
        why.append(f"yetim Sona.exe: {seg['orphans']}")
    for t in gen_trends(rows, seg["n"]):
        seg.setdefault("trends", []).append(t)
        if not t["judged"]:
            continue
        for key in ("rss", "uss", "threads", "handles"):
            v = t.get(key)
            if v and v["slope_h"] > v["limit_h"]:
                why.append(f"generation {t['gen']}: {key} slope {v['slope_h']:+.2f}/h > {v['limit_h']:.2f}")
    return why


def build_report(run_dir):
    st = json.load(open(os.path.join(run_dir, "state.json"), encoding="utf-8"))
    rows = R.load_rows(run_dir)
    p, segs = st.get("params", {}), st.get("segments", [])
    durs = [(s.get("end", s["start"] + s.get("last_elapsed_s", 0)) - s["start"]) for s in segs]
    status = st.get("status", "?")
    st_txt = "RUNNING (in progress; interim report)" if status == "RUNNING" else status
    md = [f"# Client soak report — {st.get('run_id')}", "",
          f"- **Durum:** {st_txt}" + (f" — {st.get('status_reason')}" if st.get("status_reason") else ""),
          f"- Kip: {p.get('mode')} · planlanan {R.fmt_dur(p.get('duration', 0))} · en uzun kesintisiz segment {R.fmt_dur(max(durs, default=0))} · segment {len(segs)}",
          f"- Client: {p.get('exe')} (Windows, offscreen, fake audio device) · server: WSL telsiz-server, 127.0.0.1 · git {st.get('git_head')}",
          "- Scope: connect/leave, room, settings, contacts, profile card, watch/unwatch stream, performance panel, chat history. NO media RECEPTION/GPU/microphone.",
          "", "## Generations (the client process restarts cleanly every ≈57 min)", "",
          "| seg | generation | duration | last RSS (MB) | RSS slope MB/h | thread slope | handle slope | verdict |", "|---|---|---|---|---|---|---|---|"]
    for s in segs:
        for t in gen_trends(rows, s["n"]):
            def f(k, fmt):
                v = t.get(k)
                return "—" if not v else fmt % v["slope_h"]
            md.append(f"| {s['n']} | {t['gen']} | {R.fmt_dur(t['span_s'])} | {(t.get('rss') or {}).get('last', 0):.0f} | {f('rss', '%+.2f')} | {f('threads', '%+.2f')} | {f('handles', '%+.2f')} | "
                      + ("judged" if t["judged"] else "window < 20 min: information only") + " |")
    md += ["", "## Criteria", "", "Crashes 0 · hangs (DEADLOCK_SUSPECT) 0 · orphan Sona.exe 0 · RSS/USS slope within a generation ≤ max(2 MB/h, 3σ), thread/handle slope ≤ max(2/h, 3σ)"
           "(information only if the window is shorter than 20 min). INTERRUPTED is never PASS.", "",
           f"_Report: {time.strftime('%Y-%m-%d %H:%M:%S')} · telemetry rows {len(rows)}_", ""]
    figs = []
    for s in segs:
        n = s["n"]
        figs.append(R.svg_chart(f"Segment {n}: client memory", "MB", [("RSS", R.series(rows, n, lambda r: r["client"]["rss_mb"]), "#3b6fd4"),
                                                                   ("USS", R.series(rows, n, lambda r: r["client"]["uss_mb"]), "#4b9a5a"),
                                                                   ("private", R.series(rows, n, lambda r: r["client"]["private_mb"]), "#9aa7bd")]))
        figs.append(R.svg_chart(f"Segment {n}: threads / handles / sockets", "count", [("threads", R.series(rows, n, lambda r: r["client"]["threads"]), "#d4793b"),
                                                                                  ("handles/10", R.series(rows, n, lambda r: r["client"]["handles"] / 10), "#3b6fd4"),
                                                                                  ("soket", R.series(rows, n, lambda r: r["client"]["sockets"]), "#4b9a5a")]))
        figs.append(R.svg_chart(f"Segment {n}: QObject count", "count", [("QObject", R.series(rows, n, lambda r: r["ui"]["qobjects"]), "#3b6fd4")]))
        figs.append(R.svg_chart(f"Segment {n}: client CPU", "%", [("CPU", R.series(rows, n, lambda r: r["client"]["cpu_pct"]), "#d4793b")]))
        figs.append(R.svg_chart(f"Segment {n}: test sunucusu RSS", "MB", [("RSS", R.series(rows, n, lambda r: r["server"]["rss_kb"] / 1024), "#9aa7bd")]))
    md_text = "\n".join(md)
    css = ("body{font:14px system-ui,sans-serif;max-width:980px;margin:24px auto;padding:0 16px;color:#1d2330}table{border-collapse:collapse}"
           "td,th{border:1px solid #cfd6e3;padding:3px 8px;text-align:left}figure{margin:14px 0}figcaption{font-weight:600;margin-bottom:4px}"
           "svg text{font-size:10px;fill:#5a6478}.grid{stroke:#e3e8f0}.lg{margin-right:12px}.lg i{display:inline-block;width:10px;height:10px;margin-right:4px}.empty{color:#8a93a6}")
    html_text = (f"<!DOCTYPE html><html lang=en><head><meta charset=utf-8><title>Client soak</title><style>{css}</style></head><body>"
                 f"{R.md_to_html(md_text)}{''.join(figs)}</body></html>")
    C.atomic_write(os.path.join(run_dir, "report.md"), md_text)
    C.atomic_write(os.path.join(run_dir, "report.html"), html_text)
    return os.path.join(run_dir, "report.md"), os.path.join(run_dir, "report.html")


def cmd_run(a):
    root = runs_root(a)
    os.makedirs(root, exist_ok=True)
    mark_interrupted(root)
    kill_on_close_job()
    if not os.path.exists(a.exe):
        sys.exit("Sona.exe not found:" + a.exe)
    for fn in os.listdir(root):          # single run
        st = load_state(os.path.join(root, fn))
        if st and st.get("status") == "RUNNING" and psutil.pid_exists(st.get("runner_pid", 0)):
            sys.exit("another client soak run is in progress:" + fn)
    dur = a.duration or MODES[a.mode]
    rid = time.strftime("%Y%m%d-%H%M%S") + f"-client-{a.mode}"
    run_dir = os.path.join(root, rid)
    os.makedirs(run_dir)
    p = {"mode": a.mode, "duration": dur, "exe": os.path.abspath(a.exe), "port": a.port, "interval": a.interval or INTERVAL.get(a.mode, 30),
         "max_client_rss_mb": a.max_client_rss_mb, "min_free_ram_mb": a.min_free_ram_mb}
    st = {"run_id": rid, "created": now_iso(), "params": p, "kind": "client", "segments": [], "synthetic": True,
          "git_head": subprocess.run(["git", "-C", ROOT, "rev-parse", "--short", "HEAD"], capture_output=True, text=True).stdout.strip()}
    st.update(status="RUNNING", runner_pid=os.getpid(), boot=psutil.boot_time(), status_reason="")
    seg = {"n": 1, "start": time.time(), "start_iso": now_iso(), "planned_s": dur}
    st["segments"].append(seg)
    save_state(run_dir, st)
    print(f"run: {run_dir}\n  to stop: python {os.path.abspath(__file__)} stop {rid}")
    status, reason = run_segment(run_dir, st, seg, p, dur)
    seg["end"], seg["status"] = time.time(), status
    st.update(status=status, status_reason=reason, finished=now_iso())
    save_state(run_dir, st)
    try:
        build_report(run_dir)
    except Exception as e:
        print("WARNING: could not produce the report:", e)
    print(f"RESULT: {status}{' — ' + reason if reason else ''}\n  report: {os.path.join(run_dir, 'report.html')}")
    return 0 if status == "PASS" else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--runs", default="")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--mode", choices=list(MODES), default="smoke")
    r.add_argument("--duration", type=int, default=0)
    r.add_argument("--exe", default=r"C:\sona-it16.3-test\Sona\Sona.exe")
    r.add_argument("--port", type=int, default=0)
    r.add_argument("--interval", type=int, default=0)
    r.add_argument("--max-client-rss-mb", type=int, default=1500)
    r.add_argument("--min-free-ram-mb", type=int, default=1500)
    for name in ("stop", "report"):
        q = sub.add_parser(name); q.add_argument("run", nargs="?", default="latest")
    sub.add_parser("list")
    a = ap.parse_args()
    if a.cmd == "run":
        sys.exit(cmd_run(a))
    root = runs_root(a)
    if a.cmd == "stop":
        d = resolve(root, a.run)
        open(os.path.join(d, "STOP"), "w").write(now_iso() + "\n")
        print("STOP request written:", d)
    elif a.cmd == "report":
        print("\n".join(build_report(resolve(root, a.run))))
    else:
        for rid in sorted(os.listdir(root)) if os.path.isdir(root) else []:
            st = load_state(os.path.join(root, rid))
            if st:
                status = st.get("status")
                if status == "RUNNING" and not psutil.pid_exists(st.get("runner_pid", 0)):
                    status = "RUNNING? (no runner — the next run marks it INTERRUPTED)"
                print(f"{rid:34} {status:20} {st.get('status_reason', '')[:70]}")


if __name__ == "__main__":
    main()
