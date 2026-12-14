#!/usr/bin/env python3
"""Sona server capacity / overload test (it. 17.1) — stepped, self stopping, isolated (Linux).

Every scenario: clean data directory + separate port + real v5 (TLS 1.3 + AES-GCM UDP) server, optionally pinned to
one core (approximates a VPS). Load: tools/sfu_bench (SYNTHETIC media, no encoder) + tools/soak/load_worker.py.
The steps of a profile run in increasing order; at the first failed step the profile stops (capacity = last passed step).
Machine safety: MemAvailable < --min-free-mb, server RSS > --max-rss-mb or a server crash cuts the run at once.

Use:  python3 stress.py --bin <telsiz-server> --bench <sfu_bench> --work <dir> [--only A,B1,...] [--duration 15]
Output: <work>/stress-<time>.jsonl (one scenario per line) + .md summary with the same name.
"""
import argparse
import json
import os
import resource
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import common as C  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
P1080 = 1169   # 1080p60 ~10 Mbps + FEC 10% (same as bench-server-linux.sh)
P4K = 4677     # 2160p60 ~40 Mbps + FEC %10


def media(pps, subs, extra=()):
    return ["--video-subs", str(subs), "--stream-audio", "1", "--video-fps", "60", "--video-pps", str(pps), *extra]


# profile: (id, description, [(step, sfu_bench arguments, workers, extra options)])
def profiles():
    P = []
    P.append(("A", "Connected and idle (not in a room; TCP keepalive only)",
              [(n, ["--clients", n, "--speakers", 0, "--no-join", 1], [], {}) for n in (10, 25, 50, 100, 250, 500)]))
    P.append(("B1", "One room, 3 speakers",
              [(n, ["--clients", n, "--speakers", 3], [], {}) for n in (10, 25, 50, 100, 250, 500)]))
    P.append(("B2", "Rooms of 10, 3 speakers per room",
              [(n, ["--clients", n, "--rooms", n // 10, "--speakers", 3], [], {}) for n in (10, 25, 50, 100, 250, 500)]))
    P.append(("B3", "Rooms of 10, everybody talking (dense audio)",
              [(n, ["--clients", n, "--rooms", n // 10, "--speakers", 10], [], {}) for n in (10, 50, 100, 250, 500)]))
    P.append(("C", "One 1080p60 stream, N viewers (+2 speakers, stream audio)",
              [(n, ["--clients", n + 1, "--speakers", 2, *media(P1080, n)], [], {}) for n in (4, 25, 50, 100)]))
    P.append(("D", "One 4K60 stream, N viewers",
              [(n, ["--clients", n + 1, "--speakers", 2, *media(P4K, n)], [], {}) for n in (4, 25, 50, 100)]))
    P.append(("E1", "N rooms × 1 streamer 1080p60 × 6 viewers (concurrent streams)",
              [(r, ["--clients", 10 * r, "--rooms", r, "--speakers", 2, "--per-publisher-pps", 1, *media(P1080, 6)], [], {})
               for r in (2, 4, 8, 16)]))
    P.append(("E2", "N rooms × 1 streamer 4K60 × 6 viewers",
              [(r, ["--clients", 10 * r, "--rooms", r, "--speakers", 2, "--per-publisher-pps", 1, *media(P4K, 6)], [], {})
               for r in (2, 4, 8)]))
    P.append(("E3", "Same room, N streamers 4K60, 10 viewers (everybody watches all)",
              [(k, ["--clients", 12, "--publishers", k, "--speakers", 2, "--per-publisher-pps", 1, *media(P4K, 10)], [], {})
               for k in (2, 3, 4)]))
    P.append(("S3", "Churn: viewers join/leave 1 s + streamer stop/start 3 s (video_stable criterion)",
              [("1080p×4oda", ["--clients", 40, "--rooms", 4, "--speakers", 2, "--per-publisher-pps", 1, "--publishers", 2,
                               "--sub-churn", 1, "--pub-churn", 3, *media(P1080, 6)], [], {"stable": True}),
               ("4K×2oda", ["--clients", 20, "--rooms", 2, "--speakers", 2, "--per-publisher-pps", 1, "--publishers", 2,
                            "--sub-churn", 1, "--pub-churn", 3, *media(P4K, 6)], [], {"stable": True})]))

    def mixed(n):
        return ["--clients", n, "--rooms", n // 10, "--speakers", 3, "--per-publisher-pps", 1, *media(P1080, 6),
                "--chat-rate", max(1, n // 4), "--hist-rate", max(1, n // 8), "--dm-rate", 5]
    P.append(("F", "Mixed: rooms of 10, 3 speakers + 1080p60 stream + chat/history/DM",
              [(n, mixed(n), [], {}) for n in (40, 80, 160, 320)]))
    churn = ["--mode", "churn", "--rate", 2, "--pool", 20, "--upload-kb", 2048, "--upload-every", 2, "--rooms", 8]
    P.append(("G", "Mixed + connect/leave + file upload/download/cancel (load_worker churn)",
              [(n, mixed(n), [churn], {}) for n in (80, 160)]))
    P.append(("H", "Mixed + admin panel requests + churn",
              [(80, mixed(80), [churn, ["--mode", "admin"]], {"admin": True})]))
    # ---- overload / back pressure (S2): not steps, single scenarios
    P.append(("O1", "+100 connection attempts while max_users=50 is full; the existing audio of 40 must not be affected",
              [("dolu", ["--clients", 40, "--rooms", 4, "--speakers", 3], [["--mode", "overfill", "--clients", 100]],
                {"max_users": 50, "overload": True})]))
    P.append(("O2", "Room isolation: 4K60×25 viewers in room 1, measured audio of 10 in room 2",
              [("4K-neighbour", ["--clients", 10, "--speakers", 3, "--room-base", 2],
                [], {"neighbor": ["--clients", 26, "--speakers", 3, *media(P4K, 25)], "overload": True})]))
    P.append(("O3", "Room isolation: 12k pps flood in room 1 (above the rate limit), measured audio in room 2",
              [("flood-neighbour", ["--clients", 10, "--speakers", 3, "--room-base", 2],
                [], {"neighbor": ["--clients", 5, "--speakers", 2, *media(12000, 4)], "overload": True})]))
    P.append(("O4", "Non-reading clients (send queue fills) + measured audio of 20 (F3 memory)",
              [(k, ["--clients", 20, "--speakers", 3], [["--mode", "slow", "--clients", k, "--requests", 15]],
                {"overload": True}) for k in (10, 40)]))
    return P


def judge(prof, row, a, extra):
    """Did the step pass (capacity definition). Returns: (passed, reasons)."""
    why = []
    b = row.get("bench") or {}
    if row.get("crash"):
        why.append("server crashed")
    if row.get("aborted"):
        why.append("safety limit:" + row["aborted"])
    if "error" in b or not b:
        why.append("generator:" + str(b.get("error", "no output")))
        return False, why
    v, vid, st = b["voice"], b["video"], b.get("video_stable", {})
    if v["expected"] and v["loss_pct"] > 1.0:
        why.append(f"audio loss %{v['loss_pct']:.2f}")
    if v["expected"] and v["p99_us"] > a.p99_ms * 1000:
        why.append(f"ses p99 {v['p99_us'] / 1000:.1f} ms")
    if vid["expected"] and not extra.get("stable") and vid["loss_pct"] > 1.0:
        why.append(f"video loss %{vid['loss_pct']:.2f}")
    if vid["expected"] and vid["p99_us"] > a.p99_ms * 1000:
        why.append(f"video p99 {vid['p99_us'] / 1000:.1f} ms")
    if extra.get("stable") and st.get("expected") and st["loss_pct"] > 1.0:
        why.append(f"video_stable loss %{st['loss_pct']:.2f}")
    if b["pong"]["n"] and b["pong"]["p99_us"] > a.pong_ms * 1000:
        why.append(f"kontrol Pong p99 {b['pong']['p99_us'] / 1000:.1f} ms")
    if b.get("tcp_dead"):
        why.append(f"{b['tcp_dead']} clients lost TCP")
    cpu = row.get("server_cpu_pct")
    if cpu is not None and cpu > a.max_cpu:
        why.append(f"server CPU %{cpu:.0f}")
    if not extra.get("overload") and (row.get("log_status") or {}).get("rate_limited", 0) > 0:
        why.append("rate limiting at normal load")
    if row.get("fd_leak", 0) > 2:
        why.append(f"fd after close +{row['fd_leak']}")
    if row.get("orphans"):
        why.append("orphan process left")
    # the own criteria of overload scenarios
    for k, w in row.items():
        if not (k.startswith("worker") and isinstance(w, dict)):
            continue
        cnt = w.get("count", {})
        if w.get("worker") == "slow" and cnt.get("closed_by_server", 0) < cnt.get("slow_clients", 0):
            why.append(f"okumayan istemcilerin {cnt.get('slow_clients', 0) - cnt.get('closed_by_server', 0)} tanesi kesilmedi")
        if w.get("worker") == "overfill":
            room = extra.get("max_users", 600) - int(b.get("clients", 0))
            if cnt.get("accepted", 0) > room:
                why.append(f"max_users exceeded ({cnt.get('accepted', 0)} > {room})")
        if w.get("worker") in ("churn", "admin") and cnt.get("err", 0) > 0:
            why.append(f"{w['worker']} worker {cnt['err']} errors ({w.get('last_error', '')[:80]})")
    return not why, why


def run_case(a, pid, level, bench_args, workers, extra, out_dir):
    name = f"{pid}-{level}"
    work = os.path.join(out_dir, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    data = os.path.join(work, "data")
    os.makedirs(data)
    conf = os.path.join(work, "server.conf")
    C.write_conf(conf, a.port, data, max_users=extra.get("max_users", 600), storage=a.storage)
    # so the TLS key is not regenerated per scenario: copy the common certificate
    for fn in ("tls.crt", "tls.key"):
        if os.path.exists(os.path.join(a.work, fn)):
            shutil.copy(os.path.join(a.work, fn), os.path.join(work, fn))
    C.gen_cert(a.bin, conf)
    if extra.get("admin"):
        C.add_admin(a.bin, conf, "stresyon", "Stres-test-parolasi-1")
    log = os.path.join(work, "server.log")
    row = {"case": name, "profile": pid, "level": level, "storage": a.storage, "synthetic": True,
           "env": "WSL" if "microsoft" in open("/proc/version").read().lower() else "linux", "cpuset": a.cpuset}
    srv = C.start_server(a.bin, conf, log, cpuset=a.cpuset)
    tail = C.LogTail(log)
    time.sleep(0.5)
    s0 = C.proc_sample(srv.pid)
    row["idle_before"] = {k: s0.get(k) for k in ("rss_kb", "fds", "threads")}
    procs = []
    nclients = int(bench_args[bench_args.index("--clients") + 1]) if "--clients" in bench_args else 10

    def spawn_bench(args, tag):
        cmd = [a.bench, "--secure", "1", "--port", str(a.port), "--duration", str(a.duration), "--server-pid", str(srv.pid),
               *[str(x) for x in args]]
        if a.bench_cpus and shutil.which("taskset"):
            cmd = ["taskset", "-c", a.bench_cpus] + cmd
        return subprocess.Popen(cmd, stdout=open(os.path.join(work, f"{tag}.json"), "w"),
                                stderr=open(os.path.join(work, f"{tag}.err"), "w"), start_new_session=True)

    if extra.get("neighbor"):
        procs.append(("neighbor", spawn_bench(extra["neighbor"], "neighbor"), "bench"))
        time.sleep(1.0)
    for i, wk in enumerate(workers):
        wargs = [sys.executable, os.path.join(HERE, "load_worker.py"), "--port", str(a.port), "--duration",
                 str(a.duration + 5), *[str(x) for x in wk]]
        if extra.get("admin") and "admin" in wk:
            wargs += ["--admin-name", "stresyon", "--admin-pass", "Stres-test-parolasi-1"]
        procs.append((f"worker{i}", subprocess.Popen(wargs, stdout=open(os.path.join(work, f"worker{i}.json"), "w"),
                                                       stderr=open(os.path.join(work, f"worker{i}.err"), "w"),
                                                       start_new_session=True), "worker"))
    bench = spawn_bench(bench_args, "bench")
    deadline = time.time() + a.duration + 30 + nclients * 0.1 + (10 if extra.get("neighbor") else 0)
    peak = {"rss_kb": 0, "fds": 0, "threads": 0, "udp_rx": 0, "tcp_tx": 0, "tcp_conns": 0, "bench_cpu": 0.0}
    min_free = 1 << 30
    prev, prev_t = s0, time.time()
    bprev = C.proc_sample(bench.pid)
    cpu_samples = []
    while bench.poll() is None:
        time.sleep(0.5)
        tail.poll()
        now = time.time()
        s = C.proc_sample(srv.pid)
        if not s.get("alive"):
            row["crash"] = True
            break
        bs = C.proc_sample(bench.pid)
        bc = C.cpu_pct(bprev, bs, now - prev_t)
        if bc is not None:
            peak["bench_cpu"] = max(peak["bench_cpu"], bc)
        sc = C.cpu_pct(prev, s, now - prev_t)
        if sc is not None:
            cpu_samples.append(sc)
        prev, bprev, prev_t = s, bs, now
        q = C.net_queues(a.port)
        for k in ("rss_kb", "fds", "threads"):
            peak[k] = max(peak[k], s.get(k, 0))
        for k in ("udp_rx", "tcp_tx", "tcp_conns"):
            peak[k] = max(peak[k], q[k])
        free = C.mem_available_mb()
        min_free = min(min_free, free)
        if free < a.min_free_mb:
            row["aborted"] = f"MemAvailable {free} MB < {a.min_free_mb}"
        elif s.get("rss_kb", 0) > a.max_rss_mb * 1024:
            row["aborted"] = f"server RSS {s['rss_kb'] // 1024} MB > {a.max_rss_mb}"
        elif now > deadline:
            row["aborted"] = "timeout"
        if row.get("aborted"):
            for _, p, _ in procs:
                C.stop_proc(p, grace=5)
            C.stop_proc(bench, grace=5)
            break
    C.stop_proc(bench, grace=10) if bench.poll() is None else None
    for _, p, _ in procs:
        try:
            p.wait(timeout=a.duration + 20)
        except subprocess.TimeoutExpired:
            C.stop_proc(p, grace=5)
    row["bench"] = C.last_json_line(open(os.path.join(work, "bench.json")).read())
    for tag, _, kind in procs:
        row[tag] = C.last_json_line(open(os.path.join(work, f"{tag}.json")).read())
    # CPU of the measurement window only: server CPU in generator output (setup excluded)
    row["server_cpu_pct"] = (row["bench"] or {}).get("server", {}).get("cpu_pct")
    row["peak"] = peak
    row["min_mem_available_mb"] = min_free
    # generator saturation: voice tick > 5 ms late from plan (the generator loop busy waits; CPU 100% is not saturation)
    row["generator_saturated"] = ((row["bench"] or {}).get("gen_lag", {}).get("p99_us", 0)) > 5000
    time.sleep(2.0)   # session closes + maintenance round
    tail.poll()
    s1 = C.proc_sample(srv.pid)
    if not s1.get("alive"):
        row["crash"] = True
    row["idle_after"] = {k: s1.get(k) for k in ("rss_kb", "fds", "threads")}
    if s0.get("fds") is not None and s1.get("fds") is not None:
        row["fd_leak"] = s1["fds"] - s0["fds"]
        row["thread_leak"] = s1["threads"] - s0["threads"]
    rc = C.stop_proc(srv)
    row["server_exit"] = rc
    tail.poll()
    row["log_status"] = tail.status
    row["loop"] = tail.loop_summary()
    row["slow_kicks"] = tail.slow_kicks
    row["log_errors"] = tail.errors
    if a.storage == "sqlite":
        row["sqlite"] = tail.sql
    row["orphans"] = any(C.group_alive(p.pid) for _, p, _ in procs + [("b", bench, "")])
    if not a.keep:
        shutil.rmtree(data, ignore_errors=True)
    return row


def fmt_row(r):
    b = r.get("bench") or {}
    v, vid, st = b.get("voice", {}), b.get("video", {}), b.get("video_stable", {})
    lp = r.get("loop") or {}
    pk = r.get("peak") or {}
    return (f"| {r['case']} | {'PASSED' if r['pass'] else 'FAILED'} | {r.get('server_cpu_pct') or 0:.1f} |"
            f"{pk.get('rss_kb', 0) / 1024:.0f} | {pk.get('fds', 0)} | {lp.get('p99_max', '-')} / {lp.get('max', '-')} | "
            f"{v.get('loss_pct', 0):.2f} / {v.get('p99_us', 0) / 1000:.2f} | {vid.get('loss_pct', 0):.2f} / {vid.get('p99_us', 0) / 1000:.2f} | "
            f"{(st.get('loss_pct', 0) if st.get('expected') else 0):.2f} | {b.get('pong', {}).get('p99_us', 0) / 1000:.1f} | "
            f"{(r.get('log_status') or {}).get('out_mbps', 0):.0f} | {(r.get('log_status') or {}).get('rate_limited', 0)} | "
            f"{pk.get('udp_rx', 0) // 1024} | {b.get('gen_lag', {}).get('p99_us', 0) / 1000:.1f}{' ⚠' if r.get('generator_saturated') else ''} | "
            f"{'; '.join(r['why']) or '-'} |")


HEADER = ("| scenario | result | server CPU % | RSS peak MB | fd peak | loop p99/max µs | audio loss % / p99 ms |"
          "video loss % / p99 ms | video_stable loss % | Pong p99 ms | out Mbps | limited | UDP rx queue peak KB |"
          "generator delay p99 ms | reason |\n|" + "---|" * 15)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--bench", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--port", type=int, default=17940)
    ap.add_argument("--duration", type=int, default=15)
    ap.add_argument("--only", default="")
    ap.add_argument("--storage", choices=["file", "sqlite"], default="file")
    ap.add_argument("--cpuset", default="0", help="core the server is pinned to ('' = no pinning)")
    ap.add_argument("--bench-cpus", default="2-15", help="generator/worker cores ('' = no pinning)")
    ap.add_argument("--p99-ms", type=float, default=50)
    ap.add_argument("--pong-ms", type=float, default=200)
    ap.add_argument("--max-cpu", type=float, default=90)
    ap.add_argument("--max-rss-mb", type=int, default=2048)
    ap.add_argument("--min-free-mb", type=int, default=2048)
    ap.add_argument("--no-stop", action="store_true", help="continue even after a failed step")
    ap.add_argument("--keep", action="store_true", help="veri dizinlerini silme")
    a = ap.parse_args()
    a.cpuset = a.cpuset or None
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    resource.setrlimit(resource.RLIMIT_NOFILE, (min(hard, 65536), hard))   # only within the hard limit
    os.makedirs(a.work, exist_ok=True)
    conf0 = os.path.join(a.work, "cert.conf")
    C.write_conf(conf0, a.port, os.path.join(a.work, "cert-data"))
    C.gen_cert(a.bin, conf0)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    out_dir = os.path.join(a.work, f"stress-{stamp}")
    os.makedirs(out_dir)
    jl = open(out_dir + ".jsonl", "a")
    only = set(x for x in a.only.split(",") if x)
    md = [f"# Sona server stress result {stamp}", "",
          f"SYNTHETIC load (tools/sfu_bench + load_worker), real v5 encrypted protocol, loopback. Environment:"
          f"{open('/proc/version').read().split()[2]}, {os.cpu_count()} cores; server core {a.cpuset or 'free'};"
          f"duration {a.duration} s/step; storage {a.storage}. WSL results are NOT production VPS capacity.", "",
          f"Pass criterion: audio/video loss ≤ 1%, p99 ≤ {a.p99_ms:.0f} ms, Pong p99 ≤ {a.pong_ms:.0f} ms, server CPU ≤ %{a.max_cpu:.0f},"
          "0 TCP disconnects, 0 rate limiting at normal load, fd after close ≤ +2. ⚠ = generator saturated: audio tick p99 > 5 ms late (the result may be the generator's limit).", ""]
    capacity = []
    failed_any = False
    for pid, desc, levels in profiles():
        if only and pid not in only:
            continue
        md += [f"## {pid} — {desc}", "", HEADER]
        last_ok = None
        for level, args, workers, extra in levels:
            print(f"[{pid}] kademe {level} ...", flush=True)
            try:
                row = run_case(a, pid, level, [str(x) for x in args], workers, extra, out_dir)
            except Exception as e:  # noqa: BLE001 — a rig error is reported separately
                row = {"case": f"{pid}-{level}", "profile": pid, "level": level, "harness_error": f"{type(e).__name__}: {e}"}
            ok, why = (False, [row["harness_error"]]) if "harness_error" in row else judge(pid, row, a, extra)
            row["pass"], row["why"] = ok, why
            C.append_jsonl(jl, row)
            md.append(fmt_row(row) if "harness_error" not in row else f"| {row['case']} | HARNESS ERROR | {row['harness_error']} |")
            print(f"    {'PASSED' if ok else 'FAILED'} {'; '.join(why)}", flush=True)
            if ok:
                last_ok = level
            else:
                failed_any = True
                if row.get("aborted", "").startswith("MemAvailable"):
                    print("Machine memory limit: run stopped.", flush=True)
                    md.append("\n**Machine memory safety limit: run stopped.**")
                    break
                if not a.no_stop:
                    break
        capacity.append((pid, desc, last_ok, levels[-1][0]))
        md.append("")
    md += ["## Capacity summary (in this environment, last passing step per profile)", "", "| profile | description | last passed | highest tried |",
           "|---|---|---|---|"]
    md += [f"| {p} | {d} | {ok if ok is not None else 'none'} | {top} |" for p, d, ok, top in capacity]
    C.atomic_write(out_dir + ".md", "\n".join(md) + "\n")
    print(f"\nResult: {out_dir}.jsonl\nSummary:  {out_dir}.md")
    return 0


if __name__ == "__main__":
    sys.exit(main())
