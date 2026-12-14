#!/usr/bin/env python3
"""Sona long running endurance (soak) runner — iteration 17.3. Stdlib only, Linux (WSL included).

Runs without Claude. Everything is local and isolated: separate port, temporary data directory in the run directory, 127.0.0.1 only,
only process groups started by this runner. Does not connect to a production server.

Subcommands:
  run     --mode smoke|quick|extended|soak|long [--duration S] [load parameters]   new run (or --resume <id>)
  stop    <id|latest>         safe stop (STOP file; the runner stops server and loads, produces the report)
  report  <id|latest>         report.md + report.html (works while the run goes on too)
  list                        runs and their states

States: RUNNING, PASS, FAIL (criterion), FAILED (child process crashed), DEADLOCK_SUSPECT, ABORTED_LIMIT (safety limit),
ABORTED_USER (stop/Ctrl+C), INTERRUPTED (the runner died unexpectedly: computer shut down etc.). INTERRUPTED is never
counted as PASS. --resume opens a new SEGMENT; the report shows segments separately and "uninterrupted time" is the longest segment.
"""
import argparse
import fcntl
import json
import os
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import common as C  # noqa: E402

MODES = {"smoke": 120, "quick": 600, "extended": 3600, "soak": 86400, "long": 259200}
INTERVAL = {"smoke": 5, "quick": 10}          # telemetry interval (s); 30 for other modes
NET = {"normal": (0, 0, 0), "moderate": (3, 100, 20), "heavy": (10, 300, 60)}   # loss %, delay ms, jitter ms
VIDEO_PPS = {"none": 0, "1080p60": 1169, "4k60": 4677}                           # same as stress.py
TERMINAL = {"PASS", "FAIL", "FAILED", "DEADLOCK_SUSPECT", "ABORTED_LIMIT", "ABORTED_USER", "INTERRUPTED"}
DEADLOCK_S = 30
STOP_REQ = {"why": None}


def now_iso():
    return time.strftime("%Y-%m-%dT%H:%M:%S%z")


def runs_root(a):
    return os.path.abspath(os.path.expanduser(a.runs or os.environ.get("SONA_SOAK_RUNS", "~/.cache/sona-soak/runs")))


def load_state(run_dir):
    try:
        with open(os.path.join(run_dir, "state.json"), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, json.JSONDecodeError):
        return None


def save_state(run_dir, st):
    C.atomic_write(os.path.join(run_dir, "state.json"), json.dumps(st, ensure_ascii=False, indent=1))


def pid_alive(pid):
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def resolve(root, rid):
    if rid in ("latest", "son"):
        runs = sorted((d for d in os.listdir(root) if os.path.isdir(os.path.join(root, d))), reverse=True) if os.path.isdir(root) else []
        if not runs:
            sys.exit("no run:" + root)
        rid = runs[0]
    d = os.path.join(root, rid)
    if not os.path.isdir(d):
        sys.exit("run not found:" + d)
    return d


def mark_interrupted(root):
    """Old runs without a terminal state whose runner is not alive become INTERRUPTED (never PASS)."""
    if not os.path.isdir(root):
        return
    for rid in os.listdir(root):
        d = os.path.join(root, rid)
        st = load_state(d)
        if not st or st.get("status") in TERMINAL:
            continue
        if st.get("runner_pid") and pid_alive(st["runner_pid"]) and st.get("boot_id") == boot_id():
            continue
        for seg in st.get("segments", []):
            if not seg.get("end"):
                seg["end"] = st.get("heartbeat") or seg["start"]
                seg["status"] = "INTERRUPTED"
        st["status"] = "INTERRUPTED"
        st["status_reason"] = "the runner ended unexpectedly (last heartbeat %s)" % st.get("heartbeat_iso", "?")
        save_state(d, st)
        print(f"the previous run was marked INTERRUPTED: {rid}")
        try:
            import report as R
            R.build(d)
        except Exception as e:
            print(f"WARNING: could not produce the report of {rid} ({type(e).__name__}: {e})")


def boot_id():
    try:
        return open("/proc/sys/kernel/random/boot_id").read().strip()
    except OSError:
        return ""


def git_head():
    try:
        return subprocess.run(["git", "-C", os.path.dirname(os.path.dirname(HERE)), "rev-parse", "--short", "HEAD"],
                              capture_output=True, text=True, timeout=10).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ""


class JsonlTail:
    """Reads a child process' JSONL file incrementally (half line expected)."""

    def __init__(self, path):
        self.path, self.pos, self.partial = path, 0, ""

    def read(self):
        try:
            with open(self.path, encoding="utf-8", errors="replace") as f:
                f.seek(self.pos)
                data = f.read()
                self.pos = f.tell()
        except OSError:
            return []
        data = self.partial + data
        lines = data.split("\n")
        self.partial = lines.pop()
        out = []
        for ln in lines:
            try:
                out.append(json.loads(ln))
            except json.JSONDecodeError:
                pass
        return out


def dump_hang(run_dir, pid, tag):
    """Deadlock suspicion: without gdb, /proc stack, wchan and state (without root the stack may be unreadable)."""
    out = [f"# {tag} pid {pid} {now_iso()}"]
    for fn in ("status", "wchan", "stack", "syscall"):
        try:
            out.append(f"--- /proc/{pid}/{fn}\n" + open(f"/proc/{pid}/{fn}").read())
        except OSError as e:
            out.append(f"--- /proc/{pid}/{fn}: {e}")
    try:
        for tid in os.listdir(f"/proc/{pid}/task"):
            out.append(f"--- task {tid} wchan:" + open(f"/proc/{pid}/task/{tid}/wchan").read())
    except OSError:
        pass
    if shutil.which("gdb"):
        try:
            r = subprocess.run(["gdb", "-p", str(pid), "-batch", "-ex", "thread apply all bt"], capture_output=True,
                               text=True, timeout=60)
            out.append("--- gdb\n" + r.stdout[-20000:])
        except (OSError, subprocess.TimeoutExpired) as e:
            out.append(f"--- gdb: {e}")
    os.makedirs(os.path.join(run_dir, "failure"), exist_ok=True)
    with open(os.path.join(run_dir, "failure", f"hang-{tag}.txt"), "w") as f:
        f.write("\n".join(out))


def copy_failure_logs(run_dir):
    fd = os.path.join(run_dir, "failure")
    os.makedirs(fd, exist_ok=True)
    for fn in os.listdir(run_dir):
        if fn.endswith((".log", ".err", ".log.1")) or fn.startswith(("bench", "worker")):
            p = os.path.join(run_dir, fn)
            if os.path.isfile(p):
                shutil.copy(p, os.path.join(fd, fn))


def rotate(path, limit_mb, tail=None):
    """Copy-truncate rotation: the child writes with O_APPEND and continues from the start after truncation."""
    try:
        if os.path.getsize(path) > limit_mb * 1048576:
            shutil.copy(path, path + ".1")
            os.truncate(path, 0)
            if tail is not None:
                tail.pos = 0
            return True
    except OSError:
        pass
    return False


# -------------------------------------------------------------------------------------------- run
def cmd_run(a):
    root = runs_root(a)
    os.makedirs(root, exist_ok=True)
    lock = open(os.path.join(root, ".active.lock"), "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        sys.exit("another soak run is in progress (same runs folder). Stop it first: soak.py stop latest")
    mark_interrupted(root)
    for p in (a.bin, a.bench):
        if not (p and os.access(p, os.X_OK)):
            sys.exit(f"binary missing/not runnable: {p} (scripts/soak-test-linux.sh builds it)")

    if a.resume:
        run_dir = resolve(root, a.resume)
        st = load_state(run_dir)
        if not st:
            sys.exit("could not read state.json:" + run_dir)
        if st.get("status") == "PASS":
            sys.exit("this run already PASSED; it is not restarted")
        p = st["params"]
        done = sum(s.get("end", s["start"]) - s["start"] for s in st["segments"])
        seg_dur = max(60, p["duration"] - done)
        print(f"resumed: {os.path.basename(run_dir)} — new segment #{len(st['segments']) + 1}, {seg_dur:.0f} s "
              f"(segments are not added up; the uninterrupted duration is the longest segment)")
    else:
        dur = a.duration or MODES[a.mode]
        rid = time.strftime("%Y%m%d-%H%M%S") + f"-{a.mode}"
        run_dir = os.path.join(root, rid)
        os.makedirs(run_dir)
        p = {"mode": a.mode, "duration": dur, "users": a.users, "speakers": a.speakers, "rooms": a.rooms,
             "video": a.video, "viewers": a.viewers, "net": a.net, "churn_rate": a.churn_rate, "chat_rate": a.chat_rate,
             "files": a.files, "storage": a.storage, "port": a.port, "cpuset": a.cpuset, "bench_cpus": a.bench_cpus,
             "interval": a.interval or INTERVAL.get(a.mode, 30), "max_server_rss_mb": a.max_server_rss_mb,
             "min_free_ram_mb": a.min_free_ram_mb, "max_disk_mb": a.max_disk_mb, "max_log_mb": a.max_log_mb,
             "bin": os.path.abspath(a.bin), "bench": os.path.abspath(a.bench)}
        st = {"run_id": rid, "created": now_iso(), "params": p, "git_head": git_head(), "segments": [],
              "env": "WSL" if "microsoft" in open("/proc/version").read().lower() else "linux", "synthetic": True}
        seg_dur = dur
    st.update(status="RUNNING", runner_pid=os.getpid(), boot_id=boot_id(), status_reason="")
    seg = {"n": len(st["segments"]) + 1, "start": time.time(), "start_iso": now_iso(), "planned_s": seg_dur}
    st["segments"].append(seg)
    save_state(run_dir, st)
    print(f"run: {run_dir}\n  to stop: python3 {os.path.abspath(__file__)} stop {st['run_id']}")
    status, reason = run_segment(run_dir, st, seg, p, seg_dur)
    seg["end"] = time.time()
    seg["status"] = status
    st["status"] = status
    st["status_reason"] = reason
    st["finished"] = now_iso()
    save_state(run_dir, st)
    if status != "PASS":
        copy_failure_logs(run_dir)
    try:
        import report as R
        R.build(run_dir)
    except Exception as e:   # a report error must not hide the run result; `soak.py report` regenerates it later
        print(f"WARNING: could not produce the report ({type(e).__name__}: {e}); the result is in state.json")
    print(f"RESULT: {status}{' — ' + reason if reason else ''}\n  report: {os.path.join(run_dir, 'report.html')}")
    return 0 if status == "PASS" else 1


def run_segment(run_dir, st, seg, p, seg_dur):
    n = seg["n"]
    data = os.path.join(run_dir, f"data-s{n}")
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data)
    conf = os.path.join(run_dir, "server.conf")
    rooms = max(1, p["rooms"])
    C.write_conf(conf, p["port"], data, max_users=max(64, p["users"] * 2 + 40), rooms=max(rooms, 4), storage=p["storage"],
                 extra="stats_interval = 5\n")
    C.gen_cert(p["bin"], conf)
    log = os.path.join(run_dir, "server.log")
    with open(log, "a") as f:
        f.write(f"\n===== segment {n} {now_iso()} =====\n")
    if C.port_open(p["port"]):
        return "FAILED", f"port {p['port']} is in use (another test server?); change it with --port"
    srv = C.start_server(p["bin"], conf, log, cpuset=p["cpuset"] or None)
    tail = C.LogTail(log)
    tail.poll()
    time.sleep(1.0)
    idle0 = C.proc_sample(srv.pid)
    seg["idle_before"] = {k: idle0.get(k) for k in ("rss_kb", "fds", "threads", "sockets")}

    loss, delay, jit = NET[p["net"]]
    vpps = VIDEO_PPS[p["video"]]
    bench_rep = os.path.join(run_dir, f"bench-s{n}.jsonl")
    bargs = [p["bench"], "--secure", "1", "--port", str(p["port"]), "--duration", str(int(seg_dur)), "--server-pid", str(srv.pid),
             "--clients", str(p["users"]), "--rooms", str(rooms), "--speakers", str(p["speakers"]),
             "--report-file", bench_rep, "--report-interval", str(p["interval"]), "--ping-interval-ms", "1000"]
    if vpps:
        bargs += ["--video-subs", str(p["viewers"]), "--stream-audio", "1", "--video-fps", "60", "--video-pps", str(vpps),
                  "--per-publisher-pps", "1"]
    if p["chat_rate"]:
        bargs += ["--chat-rate", str(p["chat_rate"]), "--hist-rate", str(max(1, p["chat_rate"] // 2))]
    if loss or delay:
        bargs += ["--loss", str(loss), "--delay-ms", str(delay), "--jitter-ms", str(jit)]
    if p["bench_cpus"] and shutil.which("taskset"):
        bargs = ["taskset", "-c", p["bench_cpus"]] + bargs
    kids = {}
    kids["bench"] = subprocess.Popen(bargs, stdout=open(os.path.join(run_dir, f"bench-s{n}.json"), "w"),
                                     stderr=open(os.path.join(run_dir, f"bench-s{n}.err"), "w"), start_new_session=True)
    wtails = {}
    if p["churn_rate"] > 0:
        wrep = os.path.join(run_dir, f"worker-churn-s{n}.jsonl")
        wargs = [sys.executable, os.path.join(HERE, "load_worker.py"), "--port", str(p["port"]), "--mode", "churn",
                 "--duration", str(int(seg_dur)), "--rate", str(p["churn_rate"]), "--pool", "20", "--rooms", str(rooms),
                 "--report", wrep, "--interval", str(p["interval"])]
        if p["files"]:
            wargs += ["--upload-kb", "1024", "--upload-every", "5"]
        kids["churn"] = subprocess.Popen(wargs, stdout=open(os.path.join(run_dir, f"worker-churn-s{n}.json"), "w"),
                                         stderr=open(os.path.join(run_dir, f"worker-churn-s{n}.err"), "w"),
                                         start_new_session=True)
        wtails["churn"] = JsonlTail(wrep)
    btail = JsonlTail(bench_rep)
    tele = open(os.path.join(run_dir, "telemetry.jsonl"), "a")
    stop_file = os.path.join(run_dir, "STOP")

    def on_sig(sig, _):
        STOP_REQ["why"] = f"sinyal {sig}"
    signal.signal(signal.SIGINT, on_sig)
    signal.signal(signal.SIGTERM, on_sig)

    t_end = seg["start"] + seg_dur
    status, reason = None, ""
    prev, prev_t = idle0, time.time()
    sys0 = C.sys_cpu_times()
    last_loop_t = last_pong_t = time.time()
    last_bench = {}
    loop_seen = len(tail.loop)
    acc = {"rate_limited0": None, "rejected0": None, "worker_err": 0, "bench_tcp_dead": 0}
    grace = 60   # no lock check while the bench connects at startup
    while True:
        time.sleep(min(p["interval"], max(0.2, t_end - time.time())) if time.time() < t_end else 1.0)
        now = time.time()
        tail.poll()
        if rotate(log, p["max_log_mb"], tail):
            pass
        s = C.proc_sample(srv.pid)
        cpu = C.cpu_pct(prev, s, now - prev_t)
        sysn = C.sys_cpu_times()
        sys_cpu = 100.0 * (1 - (sysn[1] - sys0[1]) / max(1, sysn[0] - sys0[0]))
        prev, prev_t, sys0 = s, now, sysn
        q = C.net_queues(p["port"])
        new_loop = tail.loop[loop_seen:]
        loop_seen = len(tail.loop)
        if new_loop:
            last_loop_t = now
        brows = btail.read()
        for b in brows:
            if b.get("pong", {}).get("n"):
                last_pong_t = now
            last_bench = b
            acc["bench_tcp_dead"] = max(acc["bench_tcp_dead"], b.get("tcp_dead", 0))
        wrows = {k: t.read() for k, t in wtails.items()}
        werr = sum(r.get("count", {}).get("err", 0) for rows in wrows.values() for r in rows if r.get("type") == "window")
        acc["worker_err"] += werr
        stt = tail.status or {}
        if stt and acc["rate_limited0"] is None:
            acc["rate_limited0"], acc["rejected0"] = stt.get("rate_limited", 0), stt.get("rejected", 0)
        row = {"t": round(now, 3), "seg": seg["n"], "elapsed_s": round(now - seg["start"], 1),
               "server": {k: s.get(k) for k in ("alive", "rss_kb", "hwm_kb", "threads", "fds", "sockets")},
               "server_cpu_pct": None if cpu is None else round(cpu, 2), "sys_cpu_pct": round(sys_cpu, 1),
               "net": q, "mem_avail_mb": C.mem_available_mb(), "disk_mb": round(C.dir_size_mb(run_dir), 1), "status": stt,
               "loop": ({"p50": max(x[0] for x in new_loop), "p99": max(x[1] for x in new_loop),
                         "p999": max(x[2] for x in new_loop), "max": max(x[3] for x in new_loop)} if new_loop else None),
               "sql": tail.sql, "slow_kicks": tail.slow_kicks, "log_errors": tail.errors}
        if brows:
            b = brows[-1]
            row["bench"] = {"voice_loss": b["voice"]["loss_pct"], "voice_p99_ms": b["voice"]["p99_us"] / 1000,
                            "voice_exp": b["voice"]["expected"], "video_loss": b["video"]["loss_pct"],
                            "video_p99_ms": b["video"]["p99_us"] / 1000, "video_exp": b["video"]["expected"],
                            "sa_loss": b["stream_audio"]["loss_pct"], "pong_p99_ms": b["pong"]["p99_us"] / 1000,
                            "gen_lag_p99_ms": b["gen_lag"]["p99_us"] / 1000, "tcp_dead": b.get("tcp_dead", 0),
                            "imp": b.get("imp")}
        for k, rows in wrows.items():
            if rows:
                r = rows[-1]
                row.setdefault("workers", {})[k] = {"count": r.get("count"), "lat_ms": r.get("lat_ms"),
                                                    "last_error": r.get("last_error", "")}
        C.append_jsonl(tele, row)
        st["heartbeat"], st["heartbeat_iso"] = now, now_iso()
        seg["last_elapsed_s"] = round(now - seg["start"], 1)
        save_state(run_dir, st)   # telemetry is not rotated (72 h / 30 s ≈ 15 MB); disk limit --max-disk-mb

        # ---- watchdog
        if not s.get("alive"):
            status, reason = "FAILED", f"the server process ended (exit {srv.poll()})"
            break
        dead = [k for k, pr in kids.items() if pr.poll() is not None and now < t_end - 5]
        if dead:
            status, reason = "FAILED", "the load process exited unexpectedly:" + ", ".join(
                f"{k} (kod {kids[k].returncode})" for k in dead)
            break
        if now - seg["start"] > grace and (now - last_loop_t > DEADLOCK_S and now - last_pong_t > DEADLOCK_S):
            dump_hang(run_dir, srv.pid, "sunucu")
            status, reason = "DEADLOCK_SUSPECT", f"neither a loop measurement nor a Pong for more than {DEADLOCK_S} s"
            break
        if os.path.exists(stop_file) or STOP_REQ["why"]:
            status, reason = "ABORTED_USER", STOP_REQ["why"] or "STOP file"
            break
        rss_mb = (s.get("rss_kb") or 0) / 1024
        if rss_mb > p["max_server_rss_mb"]:
            status, reason = "ABORTED_LIMIT", f"server RSS {rss_mb:.0f} MB > {p['max_server_rss_mb']} MB"
            break
        if 0 <= row["mem_avail_mb"] < p["min_free_ram_mb"]:
            status, reason = "ABORTED_LIMIT", f"system free RAM {row['mem_avail_mb']} MB < {p['min_free_ram_mb']} MB"
            break
        if row["disk_mb"] > p["max_disk_mb"]:
            status, reason = "ABORTED_LIMIT", f"run folder {row['disk_mb']:.0f} MB > {p['max_disk_mb']} MB"
            break
        if now >= t_end and all(pr.poll() is not None for pr in kids.values()):
            break
        if now >= t_end + 120:
            status, reason = "FAILED", "the load processes still had not exited 120 s after the duration ended"
            break

    # ---- shutdown: loads, idle sample, server, orphan check
    for k, pr in kids.items():
        if pr.poll() is None:
            C.stop_proc(pr, grace=15)
    time.sleep(3)
    tail.poll()
    idle1 = C.proc_sample(srv.pid)
    seg["idle_after"] = {k: idle1.get(k) for k in ("rss_kb", "fds", "threads", "sockets")}
    rc = C.stop_proc(srv, grace=10)
    seg["server_exit"] = rc
    time.sleep(0.5)
    orphans = [k for k, pr in list(kids.items()) + [("server", srv)] if C.group_alive(pr.pid)]
    seg["orphans"] = orphans
    for k, pr in list(kids.items()) + [("server", srv)]:
        if C.group_alive(pr.pid):
            try:
                os.killpg(pr.pid, signal.SIGKILL)
            except OSError:
                pass
    finals = {}
    for k in kids:
        fn = os.path.join(run_dir, f"{'bench' if k == 'bench' else 'worker-' + k}-s{n}.json")
        try:
            finals[k] = C.last_json_line(open(fn).read())
        except OSError:
            finals[k] = None
    seg["finals"] = finals
    seg["log"] = {"slow_kicks": tail.slow_kicks, "errors": tail.errors, "status": tail.status, "sql": tail.sql,
                  "loop": tail.loop_summary()}
    if not p.get("keep_data"):
        shutil.rmtree(data, ignore_errors=True)
    if status:
        return status, reason
    # ---- criteria (only for a segment that ran its full time)
    why = verdict(run_dir, st, seg, p, acc)
    return ("PASS", "") if not why else ("FAIL", "; ".join(why))


def verdict(run_dir, st, seg, p, acc):
    import report as R
    why = []
    loss, delay, jit = NET[p["net"]]
    b = (seg.get("finals") or {}).get("bench") or {}
    if not b or "voice" not in b:
        return ["no final generator output"]
    if b.get("interrupted"):
        why.append("the generator was cut off")
    v = b["voice"]
    # sfu_bench subtracts the packets the generator itself dropped (--loss) from expected (moderate smoke: 0.053% measured with 3% artificial loss);
    # so the criterion is 1% independent of the network profile.
    if v["expected"] and v["loss_pct"] > 1.0:
        why.append(f"audio loss %{v['loss_pct']:.2f} (> %1)")
    lim_ms = 50 + delay + jit
    if v["expected"] and v["p99_us"] > lim_ms * 1000:
        why.append(f"ses p99 {v['p99_us'] / 1000:.1f} ms (> {lim_ms} ms)")
    vid = b.get("video", {})
    if vid.get("expected") and vid["loss_pct"] > 1.0:
        why.append(f"video loss %{vid['loss_pct']:.2f}")
    if b.get("tcp_dead"):
        why.append(f"{b['tcp_dead']} generator clients lost TCP")
    lg = seg.get("log", {}).get("status") or {}
    if p["net"] == "normal" and acc["rate_limited0"] is not None and lg.get("rate_limited", 0) - acc["rate_limited0"] > 0:
        why.append(f"rate limiting in the normal profile ({lg.get('rate_limited', 0) - acc['rate_limited0']})")
    if seg.get("log", {}).get("errors"):
        why.append(f"{seg['log']['errors']} ERROR/sanitizer lines in the server log")
    if seg.get("server_exit") not in (0, None):
        why.append(f"server exit code {seg['server_exit']}")
    if seg.get("orphans"):
        why.append("orphan process:" + ", ".join(seg["orphans"]))
    w = (seg.get("finals") or {}).get("churn")
    if p["churn_rate"] > 0:
        if not w:
            why.append("no final churn worker output")
        elif w.get("count", {}).get("err", 0) > 0:
            why.append(f"churn worker {w['count']['err']} errors ({w.get('last_error', '')[:80]})")
        elif w.get("count", {}).get("download_mismatch", 0):
            why.append("downloaded file size mismatch")
    ib, ia = seg.get("idle_before", {}), seg.get("idle_after", {})
    for k in ("fds", "threads"):
        if ib.get(k) is not None and ia.get(k) is not None and ia[k] - ib[k] > 2:
            why.append(f"idle {k} {ib[k]} -> {ia[k]} (+{ia[k] - ib[k]} > 2)")
    tr = R.rss_trend(R.load_rows(run_dir), seg["n"])
    seg["rss_trend"] = tr
    if tr and tr.get("judged") and not tr["ok"]:
        why.append(f"RSS slope {tr['slope_mb_h']:.2f} MB/h > threshold {tr['limit_mb_h']:.2f} MB/h")
    return why


# -------------------------------------------------------------------------------------------- other commands
def cmd_stop(a):
    d = resolve(runs_root(a), a.run)
    st = load_state(d) or {}
    open(os.path.join(d, "STOP"), "w").write(now_iso() + "\n")
    print(f"STOP request written: {d} (state: {st.get('status')}); the runner closes within {st.get('params', {}).get('interval', 30)} s at most")
    return 0


def cmd_report(a):
    d = resolve(runs_root(a), a.run)
    import report as R
    md, html = R.build(d)
    print(f"{md}\n{html}")
    return 0


def cmd_list(a):
    root = runs_root(a)
    if not os.path.isdir(root):
        print("no run:" + root)
        return 0
    for rid in sorted(os.listdir(root)):
        st = load_state(os.path.join(root, rid))
        if not st:
            continue
        status = st.get("status")
        if status == "RUNNING" and not (st.get("runner_pid") and pid_alive(st["runner_pid"])):
            status = "RUNNING? (no runner — the next run marks it INTERRUPTED)"
        segs = st.get("segments", [])
        longest = max((s.get("end", s.get("start", 0) + s.get("last_elapsed_s", 0)) - s["start"] for s in segs), default=0)
        print(f"{rid:32} {status:18} segment {len(segs)}  en uzun kesintisiz {longest / 3600:.2f} sa  {st.get('status_reason', '')[:80]}")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--runs", default="", help="run root folder (default ~/.cache/sona-soak/runs or SONA_SOAK_RUNS)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--mode", choices=list(MODES), default="smoke")
    r.add_argument("--duration", type=int, default=0, help="seconds (changes the duration of the mode)")
    r.add_argument("--resume", default="", help="continue an interrupted run with a new segment (id or latest)")
    r.add_argument("--bin", default=os.path.expanduser("~/.cache/sona-soak/telsiz-server"))
    r.add_argument("--bench", default=os.path.expanduser("~/.cache/sona-soak/sfu_bench"))
    r.add_argument("--users", type=int, default=40)
    r.add_argument("--speakers", type=int, default=3, help="per room")
    r.add_argument("--rooms", type=int, default=4)
    r.add_argument("--video", choices=list(VIDEO_PPS), default="1080p60", help="one streamer per room")
    r.add_argument("--viewers", type=int, default=6, help="viewers per stream")
    r.add_argument("--net", choices=list(NET), default="normal")
    r.add_argument("--churn-rate", type=float, default=1.0, help="connect/chat/DM/leave cycles/s (0: off)")
    r.add_argument("--chat-rate", type=int, default=4, help="generator chat messages/s")
    r.add_argument("--files", type=int, default=1, help="1: the churn worker uploads/downloads/cancels files")
    r.add_argument("--storage", choices=["file", "sqlite"], default="sqlite")
    r.add_argument("--port", type=int, default=17950)
    r.add_argument("--cpuset", default="0", help="server core ('' no pinning)")
    r.add_argument("--bench-cpus", default="2-7", help="load cores ('' no pinning)")
    r.add_argument("--interval", type=int, default=0, help="telemetry interval s (smoke 5, quick 10, others 30)")
    r.add_argument("--max-server-rss-mb", type=int, default=2048)
    r.add_argument("--min-free-ram-mb", type=int, default=2048)
    r.add_argument("--max-disk-mb", type=int, default=4096, help="run folder upper limit (data + log)")
    r.add_argument("--max-log-mb", type=int, default=64, help="log rotation threshold")
    s = sub.add_parser("stop")
    s.add_argument("run")
    p = sub.add_parser("report")
    p.add_argument("run")
    sub.add_parser("list")
    a = ap.parse_args()
    return {"run": cmd_run, "stop": cmd_stop, "report": cmd_report, "list": cmd_list}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
