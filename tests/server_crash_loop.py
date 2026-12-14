#!/usr/bin/env python3
"""Repeated SIGKILL under load: durability of every confirmed message (it. 17 R7). Linux, local, isolated.

Use: python3 tests/server_crash_loop.py <telsiz-server> <port> <work_dir> [rounds=20]
Env:   SONA_STORAGE=sqlite (default file), SONA_CRASH_BENCH=<sfu_bench> (background media load: 20 clients, 3 speakers)

Every round: start the server → are all messages CONFIRMED (echoed by the server) in earlier rounds in the history of the 8 rooms?
→ 6 threads send chat (+ half upload; optional media load) → SIGKILL after a random 3-6 s.
At the end of the last round: clean shutdown; if sqlite --verify-db, --backup → --restore into a temporary directory → --verify-db.
Disk full is NOT in this test; the existing /dev/full based server_integrity/server_sqlite_fault cover it.
WARNING: this is not a power loss proof (SIGKILL only kills the process; the kernel cache stays, fsync effects are invisible).
"""
import hashlib
import os
import random
import shutil
import signal
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time
from sona_client import connect, ensure_cert, Keys

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
ROUNDS = int(sys.argv[4]) if len(sys.argv) > 4 else 20
HOST, PASS, NCH = "127.0.0.1", "testpass", 8
SQL = os.environ.get("SONA_STORAGE") == "sqlite"
BENCH = os.environ.get("SONA_CRASH_BENCH", "")
DATA = os.path.join(WORK, "crashloop-data")
CONF = os.path.join(WORK, "crashloop.conf")
ok_all = True
rng = random.Random(1717)


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg, flush=True)
    ok_all &= bool(cond)


def s(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = bytearray()

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv_type(self, want, timeout=5):
        end = time.time() + timeout
        while True:
            while len(self.buf) >= 6 and len(self.buf) >= 4 + struct.unpack_from("<I", self.buf)[0]:
                ln, t = struct.unpack_from("<IH", self.buf)
                body = bytes(self.buf[6:4 + ln])
                del self.buf[:4 + ln]
                if t == want:
                    return body
            left = end - time.time()
            if left <= 0:
                raise TimeoutError(str(want))
            self.t.settimeout(left)
            d = self.t.recv(1 << 20)
            if not d:
                raise ConnectionError("closed")
            self.buf += d


def login(name):
    c = Conn()
    c.send(1, struct.pack("<H", 5) + s("crashloop"))
    body = c.recv_type(100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
    c.send(2, s(name) + proof + hashlib.sha256(("cl-" + name).encode()).digest())
    body = c.recv_type(101)
    rl = struct.unpack_from("<H", body, 1)[0]
    c.uid, c.token = struct.unpack_from("<IQ", body, 3 + rl)
    c.keys = Keys(c.recv_type(134))
    return c


def start():
    ensure_cert(BIN, CONF)
    p = subprocess.Popen([BIN, "-c", CONF], stdout=open(os.path.join(WORK, "crashloop-server.log"), "a"),
                         stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            socket.create_connection((HOST, PORT), timeout=0.2).close()
            return p
        except OSError:
            if p.poll() is not None:
                raise RuntimeError("the server exited while starting")
            time.sleep(0.1)
    raise RuntimeError("server did not start")


shutil.rmtree(DATA, ignore_errors=True)
os.makedirs(DATA)
chans = ",".join(f"o{i}" for i in range(1, NCH + 1))
with open(CONF, "w") as f:
    f.write(f"server_name = CrashLoop\nport = {PORT}\nbind = 127.0.0.1\npassword = {PASS}\nmax_users = 64\n"
            f"history_size = 500\nmax_channels = 20\nfile_quota_mb = 128\nmax_file_mb = 32\ndata_dir = {DATA}\nchannels = {chans}\n"
            + ("storage = sqlite\n" if SQL else ""))

acked = {}                      # oda -> [metin]
lock = threading.Lock()
srv = start()
total_acked = lost = 0
for rnd in range(1, ROUNDS + 1):
    # --- do the confirmations of earlier rounds survive the restart
    v = login("Dogrula")
    missing = 0
    for ch in range(1, NCH + 1):
        v.send(13, struct.pack("<IQ", ch, 0))
        body = v.recv_type(107, 10)
        missing += sum(1 for t in acked.get(ch, []) if t.encode() not in body)
    lost += missing
    if missing or rnd % 5 == 1:
        check(missing == 0, f"round {rnd}: all {total_acked} earlier acknowledged messages are in history (missing {missing})")
    v.t.close()

    # --- load: chat senders + half upload (+ media load); SIGKILL at a random time
    stop = threading.Event()

    def sender(k, rnd=rnd):
        try:
            c = login(f"Gonder{k}")
            ch = 1 + (rnd + k) % NCH                     # each sender in its own room (must be a room member for the echo = confirmation)
            c.send(3, struct.pack("<I", ch))             # JoinChannel
            n = 0
            while not stop.is_set():
                text = f"r{rnd}-k{k}-{n}-{rng.getrandbits(32):08x}"
                c.send(5, struct.pack("<I", ch) + s(text))
                end = time.time() + 3
                try:
                    while True:                          # chat is broadcast to everyone: read until we find our own text
                        body = c.recv_type(106, max(0.05, end - time.time()))
                        if text.encode() in body:        # the server echoed = confirmed
                            with lock:
                                acked.setdefault(ch, []).append(text)
                            break
                except (TimeoutError, ConnectionError, OSError):
                    return
                n += 1
                time.sleep(0.6)                          # chat rate bucket (1.5/s)
        except (TimeoutError, ConnectionError, OSError, ssl.SSLError) as e:
            if not stop.is_set() and os.environ.get("SONA_CRASH_DEBUG"):
                print(f"      sender {k} dropped: {type(e).__name__}: {e}")
            return

    def uploader(rnd=rnd):
        try:
            c = login("Yukleyen")
            f = Conn()
            f.send(214, struct.pack("<I", c.uid) + c.keys.file_token)
            f.recv_type(201)
            blob = os.urandom(1 << 20)
            f.send(202, s(f"y{rnd}") + s("y.bin") + struct.pack("<Q", len(blob)) + struct.pack("<I", 1) + s("") + s(""))
            f.recv_type(203)
            off = 0
            while not stop.is_set() and off < len(blob):
                f.send(205, s(f"y{rnd}") + struct.pack("<Q", off) + blob[off:off + 65536])
                off += 65536
                time.sleep(0.05)
        except (TimeoutError, ConnectionError, OSError, ssl.SSLError):
            return
    ths = [threading.Thread(target=sender, args=(k,)) for k in range(6)] + [threading.Thread(target=uploader)]
    for t in ths:
        t.start()
    bench = None
    if BENCH:
        bench = subprocess.Popen([BENCH, "--secure", "1", "--port", str(PORT), "--duration", "30", "--clients", "20", "--speakers", "3"],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    time.sleep(rng.uniform(3.0, 6.0))
    srv.send_signal(signal.SIGKILL)
    srv.wait()
    stop.set()
    for t in ths:
        t.join(timeout=10)
    if bench:
        try:
            os.killpg(bench.pid, signal.SIGKILL)
        except OSError:
            pass
        bench.wait()
    total_acked = sum(len(x) for x in acked.values())
    srv = start()                                       # verified at the start of the next round

v = login("Dogrula")                                     # final verification
missing = 0
for ch in range(1, NCH + 1):
    v.send(13, struct.pack("<IQ", ch, 0))
    body = v.recv_type(107, 10)
    missing += sum(1 for t in acked.get(ch, []) if t.encode() not in body)
lost += missing
check(missing == 0, f"end: all {total_acked} acknowledged messages persisted (missing {missing}); {ROUNDS} SIGKILL rounds")
check(total_acked >= ROUNDS * 3, f"enough load applied ({total_acked} acknowledged messages)")
v.t.close()
srv.send_signal(signal.SIGTERM)
check(srv.wait(timeout=15) == 0, "clean shutdown exit code 0")
if SQL:
    r = subprocess.run([BIN, "-c", CONF, "--verify-db"], capture_output=True, text=True, timeout=120)
    check(r.returncode == 0 and "ok" in r.stdout, "SQLite integrity_check + foreign_key_check (after repeated SIGKILL)")
    bk = os.path.join(WORK, "crashloop-backup.db")
    if os.path.exists(bk):
        os.remove(bk)
    r = subprocess.run([BIN, "-c", CONF, "--backup", bk], capture_output=True, text=True, timeout=120)
    check(r.returncode == 0 and os.path.exists(bk), "backup taken (--backup)")
    shutil.rmtree(DATA + "-r", ignore_errors=True)
    os.makedirs(DATA + "-r")
    conf_r = CONF + ".r"
    open(conf_r, "w").write(open(CONF).read().replace(f"data_dir = {DATA}", f"data_dir = {DATA}-r"))
    r = subprocess.run([BIN, "-c", conf_r, "--restore", bk], capture_output=True, text=True, timeout=120)
    check(r.returncode == 0, f"backup restored (--restore): {r.stdout.strip()[-80:] or r.stderr.strip()[-80:]}")
    r = subprocess.run([BIN, "-c", conf_r, "--verify-db"], capture_output=True, text=True, timeout=120)
    check(r.returncode == 0 and "ok" in r.stdout, "restored database --verify-db")
else:
    # flat file: channel file and accounts readable/undamaged (last line complete)
    for fn in ("accounts.tsv", "channels.txt"):
        p = os.path.join(DATA, fn)
        check(os.path.exists(p) and open(p, "rb").read().endswith(b"\n"), f"{fn} ends with a full line")
print(f"SUMMARY: {ROUNDS} rounds, {total_acked} acknowledged messages, lost {lost}")
print("RESULT: ALL TESTS PASSED" if ok_all else "RESULT: FAILED")
sys.exit(0 if ok_all else 1)
