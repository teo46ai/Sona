#!/usr/bin/env python3
"""Presentation conversion lifecycle and total resource budget (it. 17 R8): real server + LibreOffice + poppler.

Use: server_convert_lifecycle.py <telsiz-server> <fixture_dir> <work_dir>
  fixture: heavy_xl.pptx (long conversion), s1_text.pptx (short) — produced by tests/fixtures/pptx/make_pptx.py.
Starts the server itself (local port, temporary data directory). Checks:
  F5a stopping the activity kills the running conversion tree within ≤ 2 s; the conversion of the next activity starts without waiting
  F5b deleting the document being converted kills the process tree within ≤ 2 s; the next queued document gets ready
  F6  while the service converts `--convert-test` waits on the same lock: at most ONE soffice.bin tree at once
  K1  engine crash (SIGSEGV to soffice.bin): document "hata" + understandable message; server alive
  K2  server SIGTERM during conversion: the process exits within ≤ 10 s, no orphan soffice.bin
  K3  when the activity ends its file directory is cleaned
"""
import hashlib
import json
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sona_client import connect, Keys  # noqa: E402

BIN, FIX, WORK = sys.argv[1], sys.argv[2], sys.argv[3]
HOST, PORT, PASS, ACT = "127.0.0.1", 17993, "testpass", "deneme"
ok_all = True


def check(c, m):
    global ok_all
    print(("  OK   " if c else "  FAIL") + m, flush=True)
    ok_all &= bool(c)


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = bytearray()

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv_type(self, want, timeout=10):
        end = time.time() + timeout
        while True:
            while len(self.buf) >= 6 and len(self.buf) >= 4 + struct.unpack_from("<I", self.buf)[0]:
                ln, t = struct.unpack_from("<IH", self.buf)
                body = bytes(self.buf[6:4 + ln])
                del self.buf[:4 + ln]
                if t == want or (isinstance(want, tuple) and t in want):
                    return t, body
            left = end - time.time()
            if left <= 0:
                raise TimeoutError(want)
            self.t.settimeout(left)
            d = self.t.recv(1 << 20)
            if not d:
                raise ConnectionError("closed")
            self.buf += d


def login(name):
    c = Conn()
    c.send(1, struct.pack("<H", 5) + s("donusum-test"))
    _, body = c.recv_type(100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
    c.send(2, s(name) + proof + hashlib.sha256(("cihaz-" + name).encode()).digest())
    _, body = c.recv_type(101)
    assert body[0] == 1, "login rejected"
    rl = struct.unpack_from("<H", body, 1)[0]
    c.uid = struct.unpack_from("<I", body, 3 + rl)[0]
    c.keys = Keys(c.recv_type(134)[1])
    return c


def upload(c, name):
    data = open(os.path.join(FIX, name), "rb").read()
    f = Conn()
    f.send(214, struct.pack("<I", c.uid) + c.keys.file_token)
    f.recv_type(201)
    tid = "t" + name[:10] + str(time.time_ns() % 100000)
    f.send(202, s(tid) + s(name) + struct.pack("<QI", len(data), 0) + s("#etkinlik") + s("slides"))
    f.recv_type(203)
    for off in range(0, len(data), 200000):
        f.send(205, s(tid) + struct.pack("<Q", off) + data[off:off + 200000])
    _, body = f.recv_type((206, 112), timeout=60)
    n = struct.unpack_from("<H", body)[0]
    return struct.unpack_from("<Q", body, 2 + n)[0]


def doc_state(c, ids, until, limit):
    """docId -> last state; returns when until(docs) is True or the time runs out."""
    docs, end = {}, time.time() + limit
    while time.time() < end and not until(docs):
        c.send(12, struct.pack("<Q", 1))   # liveness: the server drops an idle session by timeout
        try:
            _, body = c.recv_type(132, timeout=1)
        except TimeoutError:
            continue
        n = struct.unpack_from("<H", body)[0]
        k = body[2:2 + n].decode()
        m = struct.unpack_from("<H", body, 2 + n)[0]
        v = body[4 + n:4 + n + m].decode()
        for i in ids:
            if k == f"_dosya/{i}" and v:
                docs[i] = json.loads(v)
    return docs


def soffice_trees(data_dir=None):
    """soffice.bin processes of this user: {pid: UserInstallation path}."""
    out = {}
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            if os.stat(f"/proc/{pid}").st_uid != os.getuid():
                continue
            cmd = open(f"/proc/{pid}/cmdline", "rb").read().split(b"\0")
        except OSError:
            continue
        if cmd and cmd[0].endswith(b"soffice.bin"):
            inst = next((a.decode(errors="replace") for a in cmd if a.startswith(b"-env:UserInstallation")), "")
            if data_dir is None or data_dir in inst or "/sona-tani-" in inst:
                out[int(pid)] = inst
    return out


def wait_soffice(data_dir, limit=30):
    end = time.time() + limit
    while time.time() < end:
        t = soffice_trees(data_dir)
        if t:
            return t
        time.sleep(0.05)
    return {}


def wait_gone(data_dir, limit):
    t0 = time.time()
    while time.time() - t0 < limit:
        if not soffice_trees(data_dir):
            return time.time() - t0
        time.sleep(0.02)
    return None


def start_server(data):
    try:   # if the port is busy we would connect to another (e.g. an earlier leftover) server: the test would be invalid
        socket.create_connection((HOST, PORT), timeout=0.2).close()
        raise RuntimeError(f"port {PORT} is in use; a previous test server may be left")
    except OSError:
        pass
    p = subprocess.Popen([BIN, "-c", CONF], stdout=open(os.path.join(WORK, "server.log"), "ab"), stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            socket.create_connection((HOST, PORT), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.1)
    raise RuntimeError("server did not start")


os.makedirs(WORK, exist_ok=True)
DATA = os.path.join(WORK, "data")
shutil.rmtree(DATA, ignore_errors=True)
os.makedirs(os.path.join(DATA, "activities", ACT))
open(os.path.join(DATA, "activities", ACT, "activity.conf"), "w").write("name = Deneme\nicon = emoji:x\nentry = main.qml\nmax_players = 4\n")
open(os.path.join(DATA, "activities", ACT, "main.qml"), "w").write('import QtQuick\nRectangle { color: "red" }\n')
CONF = os.path.join(WORK, "server.conf")
open(CONF, "w").write(f"server_name = DonusumTest\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\ndata_dir = {DATA}\nchannels = genel\n"
                      f"max_file_mb = 64\nconvert_sandbox = {os.environ.get('SONA_CONVERT_SANDBOX', 'require')}\nactivities_allow = *\n")
if not os.path.exists(os.path.join(WORK, "tls.crt")):
    subprocess.run([BIN, "-c", CONF, "--gen-cert"], check=True, capture_output=True)
HEAVY, SMALL = "heavy_xl.pptx", "s1_text.pptx"
for n in (HEAVY, SMALL):
    if not os.path.exists(os.path.join(FIX, n)):
        print(f"fixture missing: {n} (tests/fixtures/pptx/make_pptx.py)")
        sys.exit(2)

srv = start_server(DATA)


def _cleanup():
    # The server is closed on an exception too (an orphan test server spoils the next run)
    if srv.poll() is None:
        srv.send_signal(signal.SIGTERM)
        try:
            srv.wait(timeout=15)
        except subprocess.TimeoutExpired:
            srv.kill()


import atexit  # noqa: E402
atexit.register(_cleanup)
c = login("Donusum")
c.send(30, s(ACT))
c.recv_type(133)

# ---- F5a: stopping the activity kills the running conversion
d1 = upload(c, HEAVY)
check(bool(wait_soffice(DATA)), "F5a: the heavy presentation started converting (soffice.bin)")
c.send(33)                                            # ActivityStop
gone = wait_gone(DATA, 10)
check(gone is not None and gone <= 2.0, f"F5a: the soffice tree died within {gone if gone is None else f'{gone:.2f} s'} after the activity stopped (≤ 2 s)")
time.sleep(0.5)
af = os.path.join(DATA, "activity-files")
left = [x for x in os.listdir(af)] if os.path.isdir(af) else []
check(not left, f"K3: activity file folder cleaned ({left})")
# the short conversion in the next activity finishes without waiting (queue not locked by the old job)
c.send(30, s(ACT))
c.recv_type(133)
t0 = time.time()
d2 = upload(c, SMALL)
docs = doc_state(c, [d2], lambda d: d2 in d and d[d2]["status"] != "donusturuluyor", 120)
dt = time.time() - t0
check(docs.get(d2, {}).get("status") == "hazir" and dt < 60, f"F5a: a short presentation in the next activity ready in {dt:.1f} s")

# ---- F5b: deleting the document being converted kills the process tree, the next queued document is processed
d3 = upload(c, HEAVY)
check(bool(wait_soffice(DATA)), "F5b: the heavy presentation started converting")
d4 = upload(c, SMALL)                                 # kuyrukta bekler
c.send(38, struct.pack("<Q", d3))                     # ActivityDeleteFile (the one being converted)
gone = wait_gone(DATA, 10)
check(gone is not None and gone <= 2.0, f"F5b: the soffice tree of the deleted document died within {gone if gone is None else f'{gone:.2f} s'}")
docs = doc_state(c, [d4], lambda d: d4 in d and d[d4]["status"] != "donusturuluyor", 120)
check(docs.get(d4, {}).get("status") == "hazir", f"F5b: the next queued document is ready ({docs.get(d4, {}).get('status')})")

# ---- F6: while the service converts, the diagnostic tool waits on the same lock (at most one soffice tree at once)
peak = {"n": 0}
stop = threading.Event()


def sampler():
    while not stop.is_set():
        insts = set(soffice_trees(None).values())
        insts = {i for i in insts if DATA in i or "/sona-tani-" in i}
        peak["n"] = max(peak["n"], len(insts))
        time.sleep(0.03)


th = threading.Thread(target=sampler)
th.start()
d5 = upload(c, HEAVY)
wait_soffice(DATA)
tani_work = os.path.join(WORK, "tani")
os.makedirs(tani_work, exist_ok=True)
t0 = time.time()
tani = subprocess.Popen([BIN, "-c", CONF, "--convert-test", os.path.join(FIX, SMALL), "--work", tani_work],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
tani_out = []
tani_th = threading.Thread(target=lambda: tani_out.append(tani.stdout.read()))
tani_th.start()
docs = doc_state(c, [d5], lambda d: d5 in d and d[d5]["status"] != "donusturuluyor", 600)
doc_state(c, [], lambda d: tani.poll() is not None, 600)   # until the diagnostic tool finishes (with Ping)
tani.wait(timeout=60)
tani_th.join()
tani_dt = time.time() - t0
tani.stdout_text = "".join(tani_out)
stop.set()
th.join()
waited = "another conversion is running" in tani.stdout_text
check(tani.returncode == 0, f"F6: diagnostic tool succeeds (exit {tani.returncode}, {tani_dt:.1f} s)")
check(waited, "F6: the diagnostic tool waited for the service conversion (lock)")
check(peak["n"] <= 1, f"F6: at most one soffice tree at a time (observed {peak['n']})")
check(docs.get(d5, {}).get("status") == "hazir", f"F6: the service conversion finished ({docs.get(d5, {}).get('status')})")

# ---- K1: engine crash gives an understandable error, server alive. First SIGSEGV (LibreOffice may catch it with its own handler:
# if the process does not die it is written as info), then sudden death (SIGKILL; like the OOM killer)
d6 = upload(c, HEAVY)
trees = wait_soffice(DATA)
time.sleep(1.0)
for pid in trees:
    try:
        os.kill(pid, signal.SIGSEGV)
    except ProcessLookupError:
        pass
time.sleep(3.0)
still = [pid for pid in trees if os.path.exists(f"/proc/{pid}") and open(f"/proc/{pid}/stat").read().split()[2] != "Z"]
print(f"  info: 3 s after an external SIGSEGV soffice.bin {'is ALIVE (signal caught)' if still else 'died'}")
for pid in still:
    try:
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
docs = doc_state(c, [d6], lambda d: d6 in d and d[d6]["status"] != "donusturuluyor", 120)
st6, err = docs.get(d6, {}).get("status"), docs.get(d6, {}).get("error", "")
# LibreOffice (oosplash) may restart a crashed soffice.bin itself: "hazir" is a correct result; "hata" must be understandable
check(st6 == "hazir" or (st6 == "hata" and ("kapandı" in err or "oluşturamadı" in err)),
      f"K1: document after a single soffice.bin crash {st6} ({'LibreOffice restarted itself' if st6 == 'hazir' else repr(err)})")

# ---- K1b: the engine dies on every restart too (permanent crash): understandable error, the queue does not stick
d7 = upload(c, HEAVY)
kills, t_end = 0, time.time() + 90
docs = {}
while time.time() < t_end:
    for pid in soffice_trees(DATA):
        try:
            os.kill(pid, signal.SIGKILL)
            kills += 1
        except ProcessLookupError:
            pass
    docs = doc_state(c, [d7], lambda d: d7 in d and d[d7]["status"] != "donusturuluyor", 0.3)
    if d7 in docs and docs[d7]["status"] != "donusturuluyor":
        break
st7, err7 = docs.get(d7, {}).get("status"), docs.get(d7, {}).get("error", "")
check(st7 == "hata" and ("kapandı" in err7 or "oluşturamadı" in err7 or "PDF" in err7),
      f"K1b: clear error on a permanent engine crash ({kills} kills) ({err7!r})")
c.send(12, struct.pack("<Q", 1))
try:
    c.recv_type(111, 5)
    check(True, "K1: the server is alive after the crash (Ping/Pong)")
except (TimeoutError, ConnectionError):
    check(False, "K1: the server did not answer after the crash")

# ---- K2: SIGTERM during conversion: the process exits, no orphan
upload(c, HEAVY)
wait_soffice(DATA)
time.sleep(0.5)
t0 = time.time()
srv.send_signal(signal.SIGTERM)
try:
    srv.wait(timeout=10)
    check(True, f"K2: SIGTERM during conversion: the server exited in {time.time() - t0:.2f} s")
except subprocess.TimeoutExpired:
    check(False, "K2: the server did not exit within 10 s")
    srv.kill()
    srv.wait()
time.sleep(0.3)
check(not soffice_trees(DATA), f"K2: no orphan soffice.bin ({soffice_trees(DATA)})")
print("RESULT: ALL CONVERSION LIFECYCLE CHECKS PASSED" if ok_all else "RESULT: FAILED")
sys.exit(0 if ok_all else 1)
