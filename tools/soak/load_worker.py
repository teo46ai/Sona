#!/usr/bin/env python3
"""Sona load worker (it. 17) — synthetic user behaviour over the real v5 TLS control protocol. LOCAL test server ONLY.

Modes:
  churn     connect → join room → chat → history → DM → DM list → (optional file upload/download/cancel) → leave → close
            loop. Name pool limited (--pool): the account count does not grow in a long run.
  slow      non reading clients: upload a profile picture, then request their own picture again and again (server send queue fills).
            Measures whether the server cuts these clients and its own memory (F3).
  overfill  tries connections above max_users: count of "server full" refusals and successful logins; holds them for the duration.
  admin     admin session: login + loop of read only requests (--admin-name/--admin-pass).

Output: --report JSONL (fsync per line), window counters + latency p50/p99/max every --interval s; at the end a
"final" line and one JSON to stdout. SIGTERM/SIGINT: ends cleanly.
Produces no media (UDP): the media load is in tools/sfu_bench.
"""
import argparse
import hashlib
import json
import os
import random
import signal
import socket
import ssl
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tests"))
from sona_client import connect, Keys  # noqa: E402

STOP = False


def _stop(*_):
    global STOP
    STOP = True


signal.signal(signal.SIGTERM, _stop)
signal.signal(signal.SIGINT, _stop)


def s(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


class Conn:
    def __init__(self, host, port, rcvbuf=None, timeout=10):
        self.t = connect(host, port, timeout=timeout, rcvbuf=rcvbuf)
        self.buf = bytearray()
        self.off = 0

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def _frame(self):
        if len(self.buf) - self.off < 6:
            return None
        ln, t = struct.unpack_from("<IH", self.buf, self.off)
        if len(self.buf) - self.off < 4 + ln:
            return None
        body = bytes(self.buf[self.off + 6:self.off + 4 + ln])
        self.off += 4 + ln
        if self.off > (1 << 20):            # offset buffer: no O(n^2) copy
            del self.buf[:self.off]
            self.off = 0
        return t, body

    def recv_type(self, want, timeout=10):
        end = time.time() + timeout
        while True:
            f = self._frame()
            if f is not None:
                if f[0] == want:
                    return f[1]
                continue
            left = end - time.time()
            if left <= 0:
                raise TimeoutError(f"type {want}")
            self.t.settimeout(max(0.05, left))
            d = self.t.recv(1 << 20)
            if not d:
                raise ConnectionError("the server closed")
            self.buf += d

    def close(self):
        try:
            self.t.close()
        except OSError:
            pass


def login(host, port, pw, name, rcvbuf=None):
    """(Conn, ok, reason). If ok=False, reason is the server text."""
    c = Conn(host, port, rcvbuf=rcvbuf)
    c.send(1, struct.pack("<H", 5) + s("load_worker"))
    body = c.recv_type(100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(pw.encode()).digest()).digest()
    c.send(2, s(name) + proof + hashlib.sha256(("lw-" + name).encode()).digest())
    body = c.recv_type(101)
    ok = body[0] == 1
    rl = struct.unpack_from("<H", body, 1)[0]
    reason = body[3:3 + rl].decode("utf-8", "replace")
    if ok:
        c.uid, c.token = struct.unpack_from("<IQ", body, 3 + rl)
        c.keys = Keys(c.recv_type(134))
    return c, ok, reason


class Stats:
    def __init__(self):
        self.lat = {}
        self.cnt = {}

    def add(self, k, ms):
        self.lat.setdefault(k, []).append(ms)

    def inc(self, k, n=1):
        self.cnt[k] = self.cnt.get(k, 0) + n

    def snapshot(self, reset=True):
        out = {"count": dict(self.cnt), "lat_ms": {}}
        for k, v in self.lat.items():
            v = sorted(v)
            out["lat_ms"][k] = {"n": len(v), "p50": round(v[len(v) // 2], 2),
                                "p99": round(v[min(len(v) - 1, int(0.99 * len(v)))], 2), "max": round(v[-1], 2)}
        if reset:
            self.lat = {}
            self.cnt = {}
        return out


class Reporter:
    def __init__(self, path, interval, mode):
        self.f = open(path, "a") if path else None
        self.interval, self.mode = interval, mode
        self.t0 = self.last = time.time()
        self.win = Stats()
        self.total = Stats()

    def add(self, k, ms):
        self.win.add(k, ms)
        self.total.add(k, ms)

    def inc(self, k, n=1):
        self.win.inc(k, n)
        self.total.inc(k, n)

    def tick(self, extra=None, final=False):
        now = time.time()
        if not final and (not self.f or now - self.last < self.interval):
            return
        snap = self.win.snapshot()
        row = {"type": "final" if final else "window", "worker": self.mode, "unix_ms": int(now * 1000),
               "elapsed_s": round(now - self.t0, 2), "window_s": round(now - self.last, 2), **snap}
        if extra:
            row.update(extra)
        if self.f:
            self.f.write(json.dumps(row, ensure_ascii=False) + "\n")
            self.f.flush()
            os.fsync(self.f.fileno())
        self.last = now


def timed(rep, key, fn):
    t = time.perf_counter()
    r = fn()
    rep.add(key, (time.perf_counter() - t) * 1000)
    return r


# ------------------------------------------------------------------------------------------------ kipler
def run_churn(a, rep):
    rng = random.Random(a.seed)
    tag = a.tag or str(os.getpid() % 100000)
    pool = [f"cw{tag}_{i}" for i in range(a.pool)]
    blob = os.urandom(a.upload_kb * 1024) if a.upload_kb > 0 else b""
    cycle = 0
    next_t = time.time()
    while not STOP and time.time() < a.end:
        next_t += 1.0 / a.rate
        name = pool[cycle % len(pool)]
        peer = pool[(cycle + 1) % len(pool)]
        cycle += 1
        c = None
        try:
            c, ok, reason = timed(rep, "login", lambda: login(a.host, a.port, a.password, name))
            if not ok:
                rep.inc("login_rejected")
                rep.inc("err")
                c.close()
                continue
            room = 1 + rng.randrange(a.rooms)
            c.send(3, struct.pack("<I", room))
            text = f"churn {cycle} — çğıöşü"
            c.send(5, struct.pack("<I", room) + s(text))
            timed(rep, "chat_echo", lambda: c.recv_type(106))
            c.send(13, struct.pack("<IQ", room, 0))
            timed(rep, "history", lambda: c.recv_type(107))
            c.send(16, s(peer) + s(f"dm {cycle}"))
            c.send(18)
            timed(rep, "dm_list", lambda: c.recv_type(116))
            if blob and cycle % a.upload_every == 0:
                f = Conn(a.host, a.port)
                f.send(214, struct.pack("<I", c.uid) + c.keys.file_token)
                f.recv_type(201)
                key = f"u{tag}{cycle}"
                f.send(202, s(key) + s(f"yuk{cycle}.bin") + struct.pack("<Q", len(blob)) + struct.pack("<I", room) + s("") + s(""))
                f.recv_type(203)
                if a.cancel_every and cycle % (a.upload_every * a.cancel_every) == 0:   # cancel half way
                    f.send(205, s(key) + struct.pack("<Q", 0) + blob[:min(len(blob), 65536)])
                    f.send(207, s(key))
                    rep.inc("upload_cancel")
                else:
                    def up():
                        off = 0
                        while off < len(blob):
                            ch = blob[off:off + 262144]
                            f.send(205, s(key) + struct.pack("<Q", off) + ch)
                            off += len(ch)
                        return f.recv_type(206, 30)
                    body = timed(rep, "upload", up)
                    fid = struct.unpack_from("<Q", body, 2 + len(key))[0]
                    f.send(208, struct.pack("<QQ", fid, 0))

                    def down():
                        f.recv_type(209, 30)
                        got = 0
                        while got < len(blob):
                            got += len(f.recv_type(211, 30)) - 16
                        return got
                    got = timed(rep, "download", down)
                    if got != len(blob):
                        rep.inc("download_mismatch")
                    rep.inc("upload_ok")
                f.close()
            c.send(4)
            rep.inc("cycles")
        except (OSError, TimeoutError, ConnectionError, ssl.SSLError, struct.error) as e:
            rep.inc("err")
            rep.last_error = f"{type(e).__name__}: {e}"
        finally:
            if c:
                c.close()
        rep.tick({"last_error": getattr(rep, "last_error", "")})
        d = next_t - time.time()
        if d > 0:
            time.sleep(d)
        else:
            next_t = time.time()


def run_slow(a, rep):
    tag = a.tag or str(os.getpid() % 100000)
    png = b"\x89PNG\r\n\x1a\n" + os.urandom(1400 * 1024)
    slow = []
    for i in range(a.clients):
        name = f"sl{tag}_{i}"
        try:
            c, ok, _ = login(a.host, a.port, a.password, name, rcvbuf=4096)
            if not ok:
                rep.inc("login_rejected")
                continue
            c.name = name
            c.send(20, bytes([0]) + struct.pack("<I", len(png)) + png)
            slow.append(c)
        except (OSError, TimeoutError, ConnectionError, ssl.SSLError) as e:
            rep.inc("err")
            rep.last_error = str(e)
    time.sleep(0.5)
    closed = 0
    t_req = time.time()
    for k in range(a.requests):          # request without reading: the queue grows on the server side
        for c in slow:
            if getattr(c, "dead", False):
                continue
            try:
                c.send(21, s(c.name) + bytes([0]))
            except OSError:
                c.dead = True
                closed += 1
        time.sleep(0.03)
        if STOP:
            break
    rep.inc("requests_sent", a.requests * len(slow))
    # did the server close? (the buffer being full, read only now)
    for c in slow:
        if getattr(c, "dead", False):
            continue
        c.t.settimeout(5)
        try:
            while True:
                d = c.t.recv(65536)
                if not d:
                    closed += 1
                    break
        except (ConnectionResetError, BrokenPipeError, ssl.SSLError):
            closed += 1
        except (socket.timeout, TimeoutError):
            pass
    rep.inc("slow_clients", len(slow))
    rep.inc("closed_by_server", closed)
    rep.request_s = round(time.time() - t_req, 2)
    while not STOP and time.time() < a.end:
        time.sleep(0.2)
    for c in slow:
        c.close()


def run_overfill(a, rep):
    tag = a.tag or str(os.getpid() % 100000)
    held = []
    reasons = {}
    for i in range(a.clients):
        if STOP:
            break
        try:
            c, ok, reason = timed(rep, "login", lambda: login(a.host, a.port, a.password, f"of{tag}_{i}"))
            if ok:
                held.append(c)
                rep.inc("accepted")
            else:
                reasons[reason] = reasons.get(reason, 0) + 1
                rep.inc("rejected")
                c.close()
        except (OSError, TimeoutError, ConnectionError, ssl.SSLError) as e:
            rep.inc("conn_error")                      # the server closed TCP at once (session limit)
            reasons[type(e).__name__] = reasons.get(type(e).__name__, 0) + 1
    rep.reasons = reasons
    while not STOP and time.time() < a.end:
        for c in held:                                 # are the held sessions alive
            try:
                c.send(12, struct.pack("<Q", 1))
            except OSError:
                pass
        time.sleep(1)
        rep.tick({"held": len(held)})
    for c in held:
        c.close()


def run_admin(a, rep):
    tag = a.tag or str(os.getpid() % 100000)
    while not STOP and time.time() < a.end:
        c = None
        try:
            c, ok, _ = login(a.host, a.port, a.password, f"adm{tag}")
            if not ok:
                rep.inc("err")
                time.sleep(1)
                continue
            c.send(41, s(a.admin_name) + s(a.admin_pass))
            body = timed(rep, "admin_login", lambda: c.recv_type(136, 30))   # AdminState
            if not body or body[0] != 1:
                rep.inc("admin_login_fail")
            for k in range(10):
                if STOP:
                    break
                req = struct.pack("<I", k) + s("overview" if k % 2 == 0 else "users.list") + struct.pack("<H", 0)
                c.send(43, req)
                body = timed(rep, "admin_req", lambda: c.recv_type(137, 30))   # AdminResult
                if len(body) < 5 or body[4] != 1:
                    rep.inc("admin_req_fail")
                time.sleep(0.5)
            c.send(42)
            rep.inc("cycles")
        except (OSError, TimeoutError, ConnectionError, ssl.SSLError, struct.error) as e:
            rep.inc("err")
            rep.last_error = f"{type(e).__name__}: {e}"
        finally:
            if c:
                c.close()
        rep.tick({"last_error": getattr(rep, "last_error", "")})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, required=True)
    ap.add_argument("--password", default="testpass")
    ap.add_argument("--mode", choices=["churn", "slow", "overfill", "admin"], required=True)
    ap.add_argument("--duration", type=float, default=30)
    ap.add_argument("--clients", type=int, default=10)
    ap.add_argument("--rate", type=float, default=1.0, help="churn: cycles/s")
    ap.add_argument("--pool", type=int, default=20, help="churn: ad havuzu")
    ap.add_argument("--rooms", type=int, default=1)
    ap.add_argument("--upload-kb", type=int, default=0)
    ap.add_argument("--upload-every", type=int, default=5)
    ap.add_argument("--cancel-every", type=int, default=3, help="cancel one in every N uploads halfway (0: never)")
    ap.add_argument("--requests", type=int, default=40, help="slow: requests per client")
    ap.add_argument("--admin-name", default="")
    ap.add_argument("--admin-pass", default="")
    ap.add_argument("--report", default="")
    ap.add_argument("--interval", type=float, default=5)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--tag", default="")
    a = ap.parse_args()
    if a.host not in ("127.0.0.1", "localhost", "::1"):
        print(json.dumps({"error": "local test server only (127.0.0.1)"}))
        return 2
    a.end = time.time() + a.duration
    rep = Reporter(a.report, a.interval, a.mode)
    {"churn": run_churn, "slow": run_slow, "overfill": run_overfill, "admin": run_admin}[a.mode](a, rep)
    extra = {k: getattr(rep, k) for k in ("reasons", "request_s", "last_error") if hasattr(rep, k)}
    rep.tick(extra, final=True)
    out = {"worker": a.mode, "interrupted": STOP, **rep.total.snapshot(reset=False), **extra}
    print(json.dumps(out, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
