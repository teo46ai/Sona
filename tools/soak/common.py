"""Common helpers of the stress and soak tools (it. 17; Linux, stdlib only).

- Isolated test server: temporary data directory, separate port, 127.0.0.1 only, its own process group (start_new_session).
- /proc sampling: CPU ticks, RSS/HWM, threads, fds, sockets; /proc/net/{udp,tcp} queues; MemAvailable.
- Server log parsing: "durum:", "loop delay", "depolama (sqlite)", "checkpoint", slow client disconnects.
Signals are sent only to processes started by these tools.
"""
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import time

CLK = os.sysconf("SC_CLK_TCK") if hasattr(os, "sysconf") else 100   # Windows: the client soak runner uses only atomic_write/append_jsonl
LOCAL = "127.0.0.1"


def write_conf(path, port, data, max_users=600, rooms=64, storage="file", extra=""):
    chans = ",".join(f"room{i}" for i in range(1, rooms + 1))
    with open(path, "w") as f:
        f.write(f"server_name = Stres\nport = {port}\nbind = {LOCAL}\npassword = testpass\nmax_users = {max_users}\n"
                f"history_size = 50\ndata_dir = {data}\nchannels = {chans}\nmax_channels = {max(rooms, 10)}\n"
                f"stats_interval = 1\nfile_quota_mb = 256\nmax_file_mb = 64\n"
                + ("storage = sqlite\n" if storage == "sqlite" else "") + extra)


def gen_cert(binary, conf):
    d = os.path.dirname(os.path.abspath(conf))
    if not os.path.exists(os.path.join(d, "tls.crt")):
        subprocess.run([binary, "-c", conf, "--gen-cert"], check=True, capture_output=True, timeout=60)


def add_admin(binary, conf, name, password, role="owner"):
    r = subprocess.run([binary, "-c", conf, "--admin-add", name, "--role", role], input=password + "\n",
                       capture_output=True, text=True, timeout=120)
    return r.returncode == 0


def port_open(port, timeout=0.2):
    try:
        socket.create_connection((LOCAL, port), timeout=timeout).close()
        return True
    except OSError:
        return False


def start_server(binary, conf, log_path, cpuset=None, env_extra=None, wait_s=15):
    env = dict(os.environ, SONA_LOOP_PROBE="1")
    if env_extra:
        env.update(env_extra)
    cmd = [binary, "-c", conf]
    if cpuset is not None and shutil.which("taskset"):
        cmd = ["taskset", "-c", str(cpuset)] + cmd
    log = open(log_path, "ab")
    p = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, start_new_session=True)
    port = int(re.search(r"^port = (\d+)", open(conf).read(), re.M).group(1))
    end = time.time() + wait_s
    while time.time() < end:
        if p.poll() is not None:
            raise RuntimeError(f"the server exited while starting (code {p.returncode}); log: {log_path}")
        if port_open(port):
            return p
        time.sleep(0.1)
    stop_proc(p)
    raise RuntimeError("the server did not start listening in time")


def stop_proc(p, grace=10):
    """Only the process (and process group) we started: SIGTERM, SIGKILL after the timeout. Returns: exit code."""
    if p is None or p.poll() is not None:
        return None if p is None else p.returncode
    try:
        os.killpg(p.pid, signal.SIGTERM)
    except (ProcessLookupError, PermissionError):
        p.terminate()
    try:
        return p.wait(timeout=grace)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            p.kill()
        return p.wait(timeout=10)


def group_alive(pgid):
    """Is there still a process in the group (orphan check)."""
    try:
        os.killpg(pgid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def proc_sample(pid):
    out = {"alive": False}
    try:
        st = open(f"/proc/{pid}/stat").read()
        f = st[st.rindex(")") + 2:].split()
        out["cpu_ticks"] = int(f[11]) + int(f[12])
        out["state"] = f[0]
        for line in open(f"/proc/{pid}/status"):
            if line.startswith("VmRSS:"):
                out["rss_kb"] = int(line.split()[1])
            elif line.startswith("VmHWM:"):
                out["hwm_kb"] = int(line.split()[1])
            elif line.startswith("Threads:"):
                out["threads"] = int(line.split()[1])
        fds = socks = 0
        for e in os.listdir(f"/proc/{pid}/fd"):
            fds += 1
            try:
                if os.readlink(f"/proc/{pid}/fd/{e}").startswith("socket:"):
                    socks += 1
            except OSError:
                pass
        out.update(fds=fds, sockets=socks, alive=out.get("state") != "Z")
    except (OSError, ValueError, IndexError):
        pass
    return out


def cpu_pct(a, b, dt):
    if not a.get("alive") or not b.get("alive") or dt <= 0:
        return None
    return 100.0 * (b["cpu_ticks"] - a["cpu_ticks"]) / CLK / dt


def net_queues(port):
    """UDP rx/tx queue + dropped packets on the server port; TCP connection count and total queues (bytes)."""
    hexp = f":{port:04X}"
    r = {"udp_rx": 0, "udp_tx": 0, "udp_drops": 0, "tcp_conns": 0, "tcp_tx": 0, "tcp_rx": 0}
    try:
        for line in open("/proc/net/udp").readlines()[1:]:
            f = line.split()
            if f[1].endswith(hexp):
                tx, rx = f[4].split(":")
                r["udp_tx"] += int(tx, 16)
                r["udp_rx"] += int(rx, 16)
                r["udp_drops"] += int(f[-1])
        for line in open("/proc/net/tcp").readlines()[1:]:
            f = line.split()
            if f[1].endswith(hexp) and f[3] == "01":   # ESTABLISHED, server side
                tx, rx = f[4].split(":")
                r["tcp_conns"] += 1
                r["tcp_tx"] += int(tx, 16)
                r["tcp_rx"] += int(rx, 16)
    except OSError:
        pass
    return r


def mem_available_mb():
    for line in open("/proc/meminfo"):
        if line.startswith("MemAvailable:"):
            return int(line.split()[1]) // 1024
    return -1


def sys_cpu_times():
    f = open("/proc/stat").readline().split()[1:]
    v = [int(x) for x in f]
    return sum(v), v[3] + (v[4] if len(v) > 4 else 0)


def dir_size_mb(path):
    total = 0
    for root, _, files in os.walk(path):
        for n in files:
            try:
                total += os.lstat(os.path.join(root, n)).st_size
            except OSError:
                pass
    return total / 1048576.0


RE_STATUS = re.compile(r"status: (\d+) users, (\d+) streams, UDP in ([\d.]+) Mbps / out ([\d.]+) Mbps, retransmits (\d+), "
                       r"dropped (\d+), rate-limited (\d+), rejected \(AEAD/replay\) (\d+), RTX budget refusals (\d+), "
                       r"packets in (\d+) / out (\d+)")
RE_LOOP = re.compile(r"loop latency \(µs\): samples (\d+) p50 (\d+) p99 (\d+) p99\.9 (\d+) max (\d+)")
RE_SQL = re.compile(r"storage \(sqlite\): WAL (\d+) KB .*?checkpoints (\d+) \(failed (\d+)\), max (\d+) µs.*?write errors (\d+)")
RE_CKPT = re.compile(r"checkpoint #(\d+): (\d+) µs")


class LogTail:
    """Reads the server log incrementally; keeps the last status line and window statistics."""

    def __init__(self, path):
        self.path, self.pos = path, 0
        self.status = None
        self.loop = []          # (p50, p99, p999, max) pencereleri
        self.sql = None
        self.ckpt_us = []
        self.slow_kicks = 0
        self.errors = 0
        self.lines = 0

    def poll(self):
        try:
            with open(self.path, "rb") as f:
                f.seek(self.pos)
                data = f.read()
                self.pos = f.tell()
        except OSError:
            return
        for raw in data.decode("utf-8", "replace").splitlines():
            self.lines += 1
            m = RE_STATUS.search(raw)
            if m:
                g = [float(x) if "." in x else int(x) for x in m.groups()]
                self.status = dict(zip(["users", "streams", "in_mbps", "out_mbps", "rtx", "dropped", "rate_limited",
                                        "rejected", "rtx_budget", "pkt_in", "pkt_out"], g))
                continue
            m = RE_LOOP.search(raw)
            if m:
                self.loop.append(tuple(int(x) for x in m.groups()[1:]))
                continue
            m = RE_SQL.search(raw)
            if m:
                self.sql = dict(zip(["wal_kb", "checkpoints", "ckpt_fail", "ckpt_max_us", "write_fail"], (int(x) for x in m.groups())))
                continue
            m = RE_CKPT.search(raw)
            if m:
                self.ckpt_us.append(int(m.group(2)))
                continue
            if "too slow (send queue full)" in raw:
                self.slow_kicks += 1
            if "ERROR" in raw or "runtime error:" in raw:
                self.errors += 1

    def loop_summary(self, since=0):
        w = self.loop[since:]
        if not w:
            return None
        return {"windows": len(w), "p50_med": sorted(x[0] for x in w)[len(w) // 2], "p99_max": max(x[1] for x in w),
                "p999_max": max(x[2] for x in w), "max": max(x[3] for x in w)}


def atomic_write(path, text):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


def append_jsonl(f, row):
    f.write(json.dumps(row, ensure_ascii=False) + "\n")
    f.flush()
    os.fsync(f.fileno())


def last_json_line(text):
    for line in reversed(text.strip().splitlines()):
        line = line.strip()
        if line.startswith("{"):
            try:
                return json.loads(line)
            except json.JSONDecodeError:
                pass
    return None
