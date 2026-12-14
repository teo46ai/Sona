#!/usr/bin/env python3
"""SERVER LEVEL write failure (disk full) test for the SQLite backend — SYNTHETIC, local, isolated.

Use: python3 tests/server_sqlite_fault.py <telsiz-server binary (SQLITE on)> <port> <work_dir>

Fault injection: RLIMIT_FSIZE=4096 is applied to the running server process (resource.prlimit). The server ignores SIGXFSZ
(the test starts it with SIG_IGN); WAL/db growth fails with EFBIG, SQLite returns SQLITE_FULL/IOERR.
When the limit is removed storage is "usable again". Works only in this test's temporary data directory; NO fault injection
path is added to production code (closed in a normal deployment, since it is only an external process limit).

Verified (after a failed transaction):
  - chat / DM / message delete / room creation / new account: no false success to the client (Error or login refusal),
    no broadcast to the other client
  - memory == disk: a failed operation does not show in history/rooms (live query + after restart)
  - the server keeps answering
  - when the limit is lifted writes continue and are durable; --verify-db ok
"""
import hashlib, os, resource, shutil, signal, socket, struct, subprocess, sys, time
from sona_client import connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST, PASS = "127.0.0.1", "testpass"
DATA = os.path.join(WORK, "fault-data")
CONF = os.path.join(WORK, "fault.conf")
ok_all = True


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg)
    ok_all &= bool(cond)


def s(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


class R:
    def __init__(self, b): self.b, self.p = b, 0
    def u8(self): v = self.b[self.p]; self.p += 1; return v
    def u16(self): v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v
    def u32(self): v, = struct.unpack_from("<I", self.b, self.p); self.p += 4; return v
    def u64(self): v, = struct.unpack_from("<Q", self.b, self.p); self.p += 8; return v
    def str(self): n = self.u16(); v = self.b[self.p:self.p + n].decode(); self.p += n; return v

    def chat(self):
        return {"ch": self.u32(), "id": self.u64(), "uid": self.u32(), "name": self.str(), "ts": self.u64(),
                "text": self.str(), "to": self.str(), "fid": self.u64(), "fname": self.str(), "fsize": self.u64(),
                "avail": self.u8(), "deleted": self.u8()}


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = b""

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv_any(self, timeout):
        end = time.time() + timeout
        while True:
            if len(self.buf) >= 6 and len(self.buf) >= 4 + struct.unpack_from("<I", self.buf)[0]:
                ln, t = struct.unpack_from("<IH", self.buf)
                body = self.buf[6:4 + ln]
                self.buf = self.buf[4 + ln:]
                return t, body
            rem = end - time.time()
            if rem <= 0:
                raise TimeoutError()
            self.t.settimeout(rem)
            try:
                d = self.t.recv(1 << 20)
            except socket.timeout:
                raise TimeoutError()
            if not d:
                raise ConnectionError("closed")
            self.buf += d

    def recv_type(self, want, timeout=5):
        end = time.time() + timeout
        while time.time() < end:
            t, body = self.recv_any(max(0.05, end - time.time()))
            if t == want or (isinstance(want, tuple) and t in want):
                return t, body
        raise TimeoutError(str(want))

    def types_for(self, secs):
        """All (type, body) pairs arriving within secs."""
        out, end = [], time.time() + secs
        while time.time() < end:
            try:
                out.append(self.recv_any(max(0.05, end - time.time())))
            except TimeoutError:
                break
        return out


def login(name):
    c = Conn()
    c.send(1, struct.pack("<H", 5) + s("fault"))
    _, body = c.recv_type(100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
    c.send(2, s(name) + proof + hashlib.sha256(("ft-" + name).encode()).digest())
    _, body = c.recv_type(101)
    r = R(body)
    c.ok = r.u8() == 1
    c.reason = r.str()
    if c.ok:
        c.uid, c.token = r.u32(), r.u64()
        try:
            _, st = c.recv_type(102, 3)
            c.state = st
        except TimeoutError:
            c.state = b""
    return c


def history(c, ch=1):
    c.send(13, struct.pack("<IQ", ch, 0))
    _, body = c.recv_type(107)
    r = R(body)
    r.u32(); r.u64(); r.u8()
    return [r.chat() for _ in range(r.u16())]


def dm_history(c, peer):
    c.send(17, s(peer) + struct.pack("<Q", 0))
    _, body = c.recv_type(115)
    r = R(body)
    r.str(); r.u64(); r.u8()
    return [r.chat() for _ in range(r.u16())]


def alive(c):
    c.send(12, struct.pack("<Q", 1))
    try:
        c.recv_type(111, 3)
        return True
    except (TimeoutError, ConnectionError):
        return False


def send_chat(c, text):
    c.send(5, struct.pack("<I", 1) + s(text))
    return c.recv_type((106, 112), 4)[0]


def start():
    signal.signal(signal.SIGXFSZ, signal.SIG_IGN)   # return EFBIG as an error, the process must not die (inherited)
    ensure_cert(BIN, CONF)
    p = subprocess.Popen([BIN, "-c", CONF], stdout=open(os.path.join(WORK, "fault-server.log"), "a"), stderr=subprocess.STDOUT,
                         restore_signals=False)   # SIGXFSZ=SIG_IGN stays inherited by the child (the default True restores it)
    for _ in range(100):
        try:
            socket.create_connection((HOST, PORT), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.1)
    raise RuntimeError("server did not start")


shutil.rmtree(DATA, ignore_errors=True)
os.makedirs(DATA)
open(os.path.join(WORK, "fault-server.log"), "w").close()
with open(CONF, "w") as f:
    f.write(f"server_name = Fault\nport = {PORT}\nbind = 127.0.0.1\npassword = {PASS}\nmax_users = 8\nhistory_size = 100\n"
            f"allow_channel_edit = true\nmax_channels = 10\ndata_dir = {DATA}\nchannels = genel\nstorage = sqlite\n")

srv = start()
a, b = login("FaultA"), login("FaultB")
check(a.ok and b.ok, "two clients connected (healthy storage)")
check(send_chat(a, "once-1") == 106, "chat accepted on healthy storage")
b.types_for(0.3)
a.send(16, s("FaultB") + s("dm-once")); a.recv_type((106, 112), 4); time.sleep(0.8)
once_id = [e["id"] for e in history(a) if e["text"] == "once-1"][0]
b.types_for(0.3)

# ------------------------------------------------------------ fault injection: every file growth gives EFBIG
resource.prlimit(srv.pid, resource.RLIMIT_FSIZE, (4096, resource.RLIM_INFINITY))   # soft limit only: can be undone later
time.sleep(0.3)

t = send_chat(a, "kayip-1")
check(t == 112, "write failed: Error returned to the client for chat (no false success)")
ev = b.types_for(1.0)
check(not any(t == 106 and b"kayip-1" in body for t, body in ev), "the failed message was NOT published to the other client")
time.sleep(0.8)
a.send(16, s("FaultB") + s("kayip-dm"))
check(a.recv_type((106, 112), 4)[0] == 112, "Error returned to the client for DM")
time.sleep(0.8)

a.send(24, struct.pack("<I", 1) + s("") + struct.pack("<Q", once_id))
t, _ = a.recv_type((112, 121), 4)
check(t == 112, "message deletion failed: Error returned, MessageDeleted not published")
a.send(14, s("kayip-oda"))
t, _ = a.recv_type((112, 113), 4)
check(t == 112, "room creation failed: Error returned")
ev = b.types_for(0.8)
check(not any(t in (113, 124) and b"kayip-oda" in body for t, body in ev), "the failed room was not published to the other client")
n = login("FaultYeni")
check(not n.ok, "new account could not be saved: sign-in rejected (no identity given):" + getattr(n, "reason", ""))
check(alive(a) and alive(b), "the server keeps answering")

h = history(a)
check(all(e["text"] != "kayip-1" for e in h), "memory: the failed message is not in history")
check(any(e["text"] == "once-1" and not e["deleted"] for e in h), "memory: the message that could not be deleted is still there and not deleted")
check(all(e["text"] != "kayip-dm" for e in dm_history(a, "FaultB")), "memory: the failed DM is not in history")
a.t.close(); b.t.close()

# ------------------------------------------------------------ storage can be used again
resource.prlimit(srv.pid, resource.RLIMIT_FSIZE, (resource.RLIM_INFINITY, resource.RLIM_INFINITY))
time.sleep(0.5)
a, b = login("FaultA"), login("FaultB")
check(a.ok and b.ok, "signed in again when the limit was lifted")
check(send_chat(a, "geri-1") == 106, "chat writes resumed when the limit was lifted")
a.send(14, s("geri-oda"))
check(a.recv_type((112, 113), 4)[0] == 113, "room creation resumed when the limit was lifted")
n = login("FaultYeni")
check(n.ok, "a new account could be created when the limit was lifted")
time.sleep(0.8)
a.t.close(); b.t.close(); n.t.close()

srv.send_signal(signal.SIGTERM)
check(srv.wait(timeout=20) == 0, "clean shutdown with SIGTERM (exit 0)")
r = subprocess.run([BIN, "-c", CONF, "--verify-db"], capture_output=True, text=True)
check(r.returncode == 0 and "ok" in r.stdout, "integrity_check + foreign_key_check ok")

# ------------------------------------------------------------ restart: disk state == memory state
srv = start()
a = login("FaultA")
h = history(a)
texts = [e["text"] for e in h]
check("once-1" in texts and "geri-1" in texts, "on disk: successful messages persisted")
check("kayip-1" not in texts, "on disk: NO failed message (memory/disk did not diverge)")
check(all(e["text"] != "kayip-dm" for e in dm_history(a, "FaultB")) and any(e["text"] == "dm-once" for e in dm_history(a, "FaultB")),
      "on disk: DM state equals memory")
check(any(e["text"] == "once-1" and not e["deleted"] for e in h), "on disk: the message that could not be deleted is not deleted")
check(b"geri-oda" in a.state and b"kayip-oda" not in a.state, "on disk: room list equals memory (no failed room)")
c = login("FaultYeni")
check(c.ok, "on disk: the account created after the limit persisted")
srv.send_signal(signal.SIGTERM)
srv.wait(timeout=20)
print("RESULT:", "ALL TESTS PASSED" if ok_all else "FAILED")
sys.exit(0 if ok_all else 1)
