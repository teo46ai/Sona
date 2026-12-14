#!/usr/bin/env python3
"""Data integrity test after an unexpected shutdown (SIGKILL) (Linux).

Use: python3 tests/server_crash.py <telsiz-server binary> <port> <work_dir>

Starts the server itself, applies a workload, kills it with SIGKILL, restarts it and verifies:
  - chat messages accepted before SIGKILL are in the history (the append is written to disk on every message),
  - the read mark (written at most every 5 s; the test waits 6 s) is kept,
  - a half upload continues from the byte where it stopped and the content is exact when finished,
  - persistent files (channels.txt, accounts.tsv) are not damaged.
Note: read marks are written with ≤5 s delay by design; a shutdown inside this window may lose them.
"""
import hashlib
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time
from sona_client import connect, ensure_cert, Keys

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST, PASS = "127.0.0.1", "testpass"
DATA = os.path.join(WORK, "crash-data")
CONF = os.path.join(WORK, "crash.conf")
ok_all = True


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg)
    ok_all &= bool(cond)


def s(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = b""

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv_type(self, want, timeout=5):
        end = time.time() + timeout
        while time.time() < end:
            self.t.settimeout(max(0.05, end - time.time()))
            while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
                d = self.t.recv(1 << 20)
                if not d:
                    raise ConnectionError("closed")
                self.buf += d
            ln, t = struct.unpack_from("<IH", self.buf)
            body = self.buf[6:4 + ln]
            self.buf = self.buf[4 + ln:]
            if t == want:
                return body
        raise TimeoutError(str(want))


def login(name):
    c = Conn()
    c.send(1, struct.pack("<H", 5) + s("crash"))
    body = c.recv_type(100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
    c.send(2, s(name) + proof + hashlib.sha256(("crash-" + name).encode()).digest())
    body = c.recv_type(101)
    rl = struct.unpack_from("<H", body, 1)[0]
    c.uid, c.token = struct.unpack_from("<IQ", body, 3 + rl)
    c.keys = Keys(c.recv_type(134))
    return c


def file_conn(c):
    f = Conn()
    f.send(214, struct.pack("<I", c.uid) + c.keys.file_token)
    f.recv_type(201)
    return f


def start():
    ensure_cert(BIN, CONF)
    p = subprocess.Popen([BIN, "-c", CONF], stdout=open(os.path.join(WORK, "crash-server.log"), "a"),
                         stderr=subprocess.STDOUT)
    for _ in range(50):
        try:
            socket.create_connection((HOST, PORT), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.1)
    raise RuntimeError("server did not start")


shutil.rmtree(DATA, ignore_errors=True)               # temiz veri dizini
os.makedirs(DATA, exist_ok=True)
with open(CONF, "w") as f:
    f.write(f"server_name = Crash\nport = {PORT}\nbind = 127.0.0.1\npassword = {PASS}\nmax_users = 8\n"
            f"history_size = 100\nallow_channel_edit = true\nmax_channels = 10\nfile_quota_mb = 64\n"
            f"max_file_mb = 32\ndata_dir = {DATA}\nchannels = genel\n"
            + ("storage = sqlite\n" if os.environ.get("SONA_STORAGE") == "sqlite" else ""))

srv = start()
a = login("Kaza")
b = login("Okur")
texts = [f"kalıcı-{i}" for i in range(6)]
last_id = 0
for t in texts:
    a.send(5, struct.pack("<I", 1) + s(t))
    body = a.recv_type(106)
    last_id = struct.unpack_from("<Q", body, 4)[0]
    time.sleep(0.15)                                  # chat rate bucket
b.send(28, struct.pack("<I", 1) + s("") + struct.pack("<Q", last_id))
blob = os.urandom(600 * 1024)
f = file_conn(a)
f.send(202, s("kz1") + s("kaza.bin") + struct.pack("<Q", len(blob)) + struct.pack("<I", 1) + s("") + s(""))
f.recv_type(203)
f.send(205, s("kz1") + struct.pack("<Q", 0) + blob[:262144])
time.sleep(6.5)                                       # let read marks (≤5 s) be written to disk
SQL = os.environ.get("SONA_STORAGE") == "sqlite"
chan_before = None if SQL else open(os.path.join(DATA, "channels.txt"), "rb").read()
srv.send_signal(signal.SIGKILL)                       # beklenmedik kapanma
srv.wait()
check(srv.returncode == -signal.SIGKILL, "server killed with SIGKILL")

srv = start()
a = login("Kaza")
a.send(13, struct.pack("<IQ", 1, 0))                  # RequestHistory
body = a.recv_type(107)
got = sum(1 for t in texts if t.encode() in body)
check(got == len(texts), f"all {len(texts)} messages accepted before SIGKILL are in history ({got})")
try:
    rs = a.recv_type(125, 3)                           # ReadState (after history)
    check(b"Okur" in rs and struct.pack("<Q", last_id) in rs, "the read mark was kept across the restart")
except TimeoutError:
    check(False, "ReadState gelmedi")
f = file_conn(a)
f.send(202, s("kz1") + s("kaza.bin") + struct.pack("<Q", len(blob)) + struct.pack("<I", 1) + s("") + s(""))
body = f.recv_type(203)
off = struct.unpack_from("<Q", body, 2 + len("kz1"))[0]
check(off == 262144, f"a partial upload resumes from the remaining byte (offset {off})")
chunk = 256 * 1024
while off < len(blob):
    f.send(205, s("kz1") + struct.pack("<Q", off) + blob[off:off + chunk])
    off += min(chunk, len(blob) - off)
body = f.recv_type(206, 10)
fid = struct.unpack_from("<Q", body, 2 + len("kz1"))[0]
f.send(208, struct.pack("<QQ", fid, 0))
f.recv_type(209)
data = b""
while True:
    body = f.recv_type(211, 10) if len(data) < len(blob) else None
    if body is None:
        break
    data += body[16:]
check(hashlib.sha256(data).digest() == hashlib.sha256(blob).digest(), "resumed upload content identical (SHA-256)")
if not SQL:
    check(open(os.path.join(DATA, "channels.txt"), "rb").read() == chan_before, "channels.txt not damaged after shutdown")
    acc = open(os.path.join(DATA, "accounts.tsv"), "rb").read()
    check(b"Kaza" in acc and b"Okur" in acc, "accounts.tsv consistent after shutdown")

srv.send_signal(signal.SIGTERM)
srv.wait(timeout=10)
if SQL:   # database integrity after SIGKILL + WAL recovery + clean shutdown
    r = subprocess.run([BIN, "-c", CONF, "--verify-db"], capture_output=True, text=True)
    check(r.returncode == 0 and "ok" in r.stdout, "SQLite integrity_check + foreign_key_check (after SIGKILL)")
print("RESULT: ALL TESTS PASSED" if ok_all else "RESULT: FAILED")
sys.exit(0 if ok_all else 1)
