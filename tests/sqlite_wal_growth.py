#!/usr/bin/env python3
"""SQLite WAL growth measurement: with a long reader and during online backup (SYNTHETIC, local, isolated).

Use: python3 tests/sqlite_wal_growth.py <telsiz-server binary> <port> <work_dir> [message_count=100000]

journal_size_limit (64 MB) does NOT LIMIT WAL GROWTH: it only truncates the file to that size after the WAL is reset.
An open reader (long read / backup) prevents the WAL reset and it grows at write speed. This test measures that:
  A) baseline (no reader)  B) a 15 s long read transaction open  C) after the reader is released  D) during online backup
WAL file size per phase (every 0.5 s), the server's 'pending frames' and checkpoint logs are reported.
Exit code ≠ 0: WAL exceeds 256 MB, backup does not finish, no clean shutdown, or the WAL>256MB warning counter rises.
This is a MEASUREMENT test: a short (15 s) reader; for readers open for hours growth is extrapolated linearly (see docs/SQLITE_STORAGE_PLAN.md).
"""
import hashlib, json, os, re, shutil, signal, socket, sqlite3, struct, subprocess, sys, threading, time
import ssl
from sona_client import connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
NMSG = int(sys.argv[4]) if len(sys.argv) > 4 else 100000
HOST, PASS = "127.0.0.1", "testpass"
DATA = os.path.join(WORK, "wal-data")
CONF = os.path.join(WORK, "wal.conf")
LOG = os.path.join(WORK, "wal-server.log")
GEN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "storage_gen.py")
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
            while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
                self.t.settimeout(max(0.05, end - time.time()))
                d = self.t.recv(1 << 20)
                if not d: raise ConnectionError()
                self.buf += d
            ln, t = struct.unpack_from("<IH", self.buf)
            body = self.buf[6:4 + ln]; self.buf = self.buf[4 + ln:]
            if t == want: return body
        raise TimeoutError()

    def drain(self):
        self.t.setblocking(False)
        try:
            while self.t.recv(1 << 20): pass
        except (BlockingIOError, ssl.SSLWantReadError, ConnectionError):
            pass
        self.t.setblocking(True)


def login(name):
    c = Conn()
    c.send(1, struct.pack("<H", 5) + s("wal"))
    body = c.recv_type(100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
    c.send(2, s(name) + proof + hashlib.sha256(("w-" + name).encode()).digest())
    c.recv_type(101)
    return c


shutil.rmtree(DATA, ignore_errors=True)
os.makedirs(WORK, exist_ok=True)
subprocess.check_call([sys.executable, GEN, DATA, f"50,10,{NMSG}", "--hot", "0.6", "--dm", "0.2"], stdout=subprocess.DEVNULL)
with open(CONF, "w") as f:
    f.write(f"server_name = Wal\nport = {PORT}\nbind = 127.0.0.1\npassword = {PASS}\nmax_users = 32\nhistory_size = 100\n"
            f"data_dir = {DATA}\nchannels = genel\nstats_interval = 1\nstorage = sqlite\n")
r = subprocess.run([BIN, "-c", CONF, "--migrate-sqlite"], capture_output=True, text=True)
check(r.returncode == 0, "(setup) migration:" + r.stdout.strip().splitlines()[-2][:90])
DB = os.path.join(DATA, "sona.db")
WAL = DB + "-wal"
print(f"  db boyutu: {os.path.getsize(DB) / 1e6:.1f} MB")

open(LOG, "w").close()
ensure_cert(BIN, CONF)
srv = subprocess.Popen([BIN, "-c", CONF], stdout=open(LOG, "a"), stderr=subprocess.STDOUT)
for _ in range(100):
    try: socket.create_connection((HOST, PORT), timeout=0.2).close(); break
    except OSError: time.sleep(0.1)

stop = threading.Event()
sent = [0]


def writer(i):
    c = login(f"WalW{i}")
    while not stop.is_set():
        c.send(5, struct.pack("<I", 1) + s("yazma yuku " + "x" * 120 + str(sent[0])))
        sent[0] += 1
        c.drain()
        stop.wait(0.8)   # ~1.2 messages/s/client (under the rate bucket)


threads = [threading.Thread(target=writer, args=(i,), daemon=True) for i in range(14)]
for t in threads: t.start()


def walsize():
    try: return os.path.getsize(WAL)
    except OSError: return 0


def sample(secs, label):
    out, end = [], time.time() + secs
    while time.time() < end:
        out.append(walsize()); time.sleep(0.5)
    print(f"  {label}: WAL largest {max(out) / 1e6:.2f} MB, last {out[-1] / 1e6:.2f} MB, messages written ≈ {sent[0]}")
    return out


def pending_frames():
    last = None
    for l in open(LOG, encoding="utf-8", errors="replace"):
        m = re.search(r"pending frames peak (\d+)", l)
        if m: last = int(m[1])
    return last


time.sleep(2)
A = sample(6, "A base (no reader)")
ck_a = sum(1 for l in open(LOG, encoding="utf-8", errors="replace") if "checkpoint #" in l)

# B) long reader: a read transaction stays open -> the WAL cannot be reset
rd = sqlite3.connect(DB, isolation_level=None, timeout=0)
rd.execute("BEGIN")
rd.execute("SELECT count(*) FROM messages").fetchone()
t_b = time.time()
B = sample(15, "B long reader OPEN (15 s)")
growth_b = (max(B) - max(A)) / 1e6
rd.execute("COMMIT"); rd.close()
log_b = open(LOG, encoding="utf-8", errors="replace").read()
time.sleep(3)
C = sample(8, "C after the reader is released")
pf = pending_frames()

# D) online backup (while writes continue)
bk = os.path.join(WORK, "wal.bak")
if os.path.exists(bk): os.remove(bk)
res = {}
def do_backup():
    t0 = time.time()
    p = subprocess.run([BIN, "-c", CONF, "--backup", bk], capture_output=True, text=True)
    res["rc"], res["sec"] = p.returncode, time.time() - t0
bt = threading.Thread(target=do_backup); bt.start()
D = []
while bt.is_alive():
    D.append(walsize()); time.sleep(0.5)
bt.join()
print(f"  D online backup: {res['sec']:.1f} s, rc={res['rc']}, WAL largest {max(D) / 1e6 if D else 0:.2f} MB")
time.sleep(3)

stop.set()
for t in threads: t.join(timeout=3)
srv.send_signal(signal.SIGTERM)
check(srv.wait(timeout=30) == 0, "clean shutdown")

pauses = [int(m[1]) for m in re.finditer(r"checkpoint #\d+: (\d+) µs", open(LOG, encoding="utf-8", errors="replace").read())]
print(f"  single checkpoint pauses (µs, {len(pauses)} items): max {max(pauses) if pauses else 0},"
      f"last 10 sorted: {sorted(pauses)[-10:]}")
warn = re.findall(r"WAL>256MB warnings (\d+)", open(LOG, encoding="utf-8", errors="replace").read())
check(res.get("rc") == 0, "backup completed under write load")
check(max(A + B + C + D) < 256 * 1024 * 1024, f"WAL never exceeded 256 MB (largest {max(A + B + C + D) / 1e6:.1f} MB)")
check(pf is not None and pf <= 100000, f"(info) most pending frames: {pf}")
check(warn and warn[-1] == "0", "WAL>256MB warning counter 0")
check(growth_b < 64, f"(info) WAL growth in phase B relative to A {growth_b:.2f} MB (15 s, ≈{sent[0] // 40} messages/phase)")
final = [int(x) for x in re.findall(r"pending frames peak (\d+)", open(LOG, encoding="utf-8", errors="replace").read())]
print("RESULT:", "ALL CHECKS PASSED" if ok_all else "FAILED")
sys.exit(0 if ok_all else 1)
