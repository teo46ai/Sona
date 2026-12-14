#!/usr/bin/env python3
"""Server resource limits / data integrity regression test.

Use: python3 tests/server_limits.py [host] [port] [password] [data_dir]

Assumptions:
  - The server was started before this script with an empty temporary data directory and
    file_quota_mb=256 / max_file_mb=32 / history_size=100.
  - The data directory has a "deneme" activity package (for the S-04 test).
"""
import hashlib
import os
import socket
import struct
import sys
import time
from sona_client import connect, Keys, MediaSocket

HOST = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 17877
PASS = sys.argv[3] if len(sys.argv) > 3 else "testpass"
DATA = sys.argv[4] if len(sys.argv) > 4 else ""
ok_all = True


def s(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg)
    ok_all &= bool(cond)


class R:
    def __init__(self, b):
        self.b, self.p = b, 0

    def u8(self):
        v = self.b[self.p]
        self.p += 1
        return v

    def u16(self):
        v, = struct.unpack_from("<H", self.b, self.p)
        self.p += 2
        return v

    def u32(self):
        v, = struct.unpack_from("<I", self.b, self.p)
        self.p += 4
        return v

    def u64(self):
        v, = struct.unpack_from("<Q", self.b, self.p)
        self.p += 8
        return v

    def str(self):
        n = self.u16()
        v = self.b[self.p:self.p + n].decode(errors="replace")
        self.p += n
        return v


class Conn:
    def __init__(self, rcvbuf=None):
        self.t = connect(HOST, PORT, rcvbuf=rcvbuf)
        self.t.settimeout(5)
        self.buf = b""

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv(self, timeout=5):
        self.t.settimeout(timeout)
        while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
            d = self.t.recv(1 << 20)
            if not d:
                raise ConnectionError("connection closed")
            self.buf += d
        ln, t = struct.unpack_from("<IH", self.buf)
        body = self.buf[6:4 + ln]
        self.buf = self.buf[4 + ln:]
        return t, body

    def recv_type(self, want, timeout=5):
        end = time.time() + timeout
        while time.time() < end:
            try:
                t, b = self.recv(max(0.05, end - time.time()))
            except (socket.timeout, TimeoutError):
                break
            if t == want or (isinstance(want, tuple) and t in want):
                return t, b
        raise TimeoutError(str(want))

    def no_reply(self, timeout=0.5):
        """No frame must arrive within the given time."""
        end = time.time() + timeout
        while time.time() < end:
            try:
                self.recv(max(0.02, end - time.time()))
                return False
            except (socket.timeout, TimeoutError):
                break
        return True


class Client(Conn):
    def __init__(self, name, password=PASS):
        super().__init__()
        self.name = name
        self.device = hashlib.sha256(("limit-" + name).encode()).digest()
        self.send(1, struct.pack("<H", 5) + s("limits"))
        _, body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(password.encode()).digest()).digest()
        self.send(2, s(name) + proof + self.device)
        _, body = self.recv_type(101)
        r = R(body)
        self.ok = r.u8() == 1
        self.reason = r.str()
        self.uid, self.token = r.u32(), r.u64()
        if self.ok:
            self.keys = Keys(self.recv_type(134)[1])
            self.u = MediaSocket(self.keys, timeout=0.3)

    def udp_hello(self):
        self.u.sendto(bytes([0xA7, 1, 0, 0]) + struct.pack("<IQ", self.uid, self.token), (HOST, PORT))
        d, _ = self.u.recvfrom(2048)
        return d[1] == 2

    def file_conn(self, rcvbuf=None):
        f = Conn(rcvbuf)
        f.send(214, struct.pack("<I", self.uid) + self.keys.file_token)
        f.recv_type(201)
        return f

    def ping(self, timeout=3):
        self.send(12, struct.pack("<Q", 123456789))
        self.recv_type(111, timeout)


def begin(f, key, name, size, ch=1, dm="", caption=""):
    f.send(202, s(key) + s(name) + struct.pack("<Q", size) + struct.pack("<I", ch) + s(dm) + s(caption))


def upload_one(f, key, data, ch=1, dm="", caption=""):
    """UploadBegin + 256 KB chunks; returns the result type (206 Done / 204 Rejected)."""
    begin(f, key, key + ".bin", len(data), ch, dm, caption)
    t, b = f.recv_type((203, 204))
    if t == 204:
        r = R(b)
        return 204, r.str(), r.str()
    r = R(b)
    r.str()
    off = r.u64()
    chunk = 256 * 1024                       # proto::kFileChunk
    while off < len(data):
        piece = data[off:off + chunk]
        f.send(205, s(key) + struct.pack("<Q", off) + piece)
        off += len(piece)
    t, b = f.recv_type((206, 204), timeout=20)
    r = R(b)
    return t, r.str(), (r.u64() if t == 206 else r.str())


sfx = str(int(time.time()) % 100000)
a = Client("Ali" + sfx)
b = Client("Banu" + sfx)
check(a.ok and b.ok, "two clients connected")

# ---------------------------------------------------------------- S-13: control plane flood
a.send(3, struct.pack("<I", 1))
b.send(3, struct.pack("<I", 1))
time.sleep(0.2)
for i in range(250):
    a.send(6, bytes([1 if i % 2 else 2]))          # SetState: flood above the limit
time.sleep(1.3)                                     # kova yenilensin
try:
    a.ping()
    check(True, "S-13: the session is alive after a control plane flood (Pong)")
except Exception as e:
    check(False, f"S-13: no Pong after the flood ({e})")
try:
    b.ping()
    check(True, "S-13: the flood does not affect the other session")
except Exception as e:
    check(False, f"S-13: the other session was affected ({e})")

# ---------------------------------------------------------------- AUD-NET-001: history paging flood
# With the file backend every page request scans the channel file on the event loop: 4 requests/s per session, burst 8.
time.sleep(1.3)
for i in range(40):
    a.send(13, struct.pack("<IQ", 1, 999999999))   # RequestHistory(before != 0)
hist = errs = 0
end = time.time() + 2.5
while time.time() < end:
    try:
        t, _ = a.recv(max(0.05, end - time.time()))
    except (socket.timeout, TimeoutError):
        break
    hist += t == 107
    errs += t == 112
check(hist <= 12 and errs >= 20, f"AUD-NET-001: history flood limited (replies {hist}, rate errors {errs}; of 40 requests)")
time.sleep(1.5)                                     # kova yenilensin
a.send(13, struct.pack("<IQ", 1, 999999999))
try:
    a.recv_type(107, timeout=3)
    check(True, "AUD-NET-001: a normal history request is still answered after the limit")
except (TimeoutError, ConnectionError):
    check(False, "AUD-NET-001: history request after the limit got no answer")

# ---------------------------------------------------------------- S-12: UDP data rate
# the S-13 flood may have changed A's mute/deafen flags: clear them.
a.send(6, b"\x00")
b.send(6, b"\x00")
time.sleep(0.2)
check(a.udp_hello() and b.udp_hello(), "UDP HelloAck")


def voice(n, payload=b"OPUS"):
    # [A7][03][00 00][userId u32] + body: seq u16, ts u32, flags u8, opus...
    return bytes([0xA7, 3, 0, 0]) + struct.pack("<I", 1) + struct.pack("<HIB", n & 0xFFFF, n * 960, 0) + payload


def drain_udp(sock, timeout=0.4, limit=100000):
    got = 0
    end = time.time() + timeout
    sock.settimeout(0.05)
    while got < limit and time.time() < end:
        try:
            sock.recvfrom(2048)
            got += 1
        except socket.timeout:
            if got:
                continue
        except OSError:
            break
    return got


for i in range(200):                                # normal use: 200 packets under the limit
    a.u.sendto(voice(i), (HOST, PORT))
    if i % 20 == 0:
        time.sleep(0.01)
got = drain_udp(b.u, 0.6)
check(got >= 190, f"S-12: normal traffic is not dropped (received {got}/200)")

for i in range(15000):                              # flood: above the limit (8000 pkt/s)
    a.u.sendto(voice(1000 + (i % 20000)), (HOST, PORT))
flooded = drain_udp(b.u, 0.8)
time.sleep(0.4)
a.u.sendto(voice(99999, b"AFTER"), (HOST, PORT))
try:
    d, _ = b.u.recvfrom(2048)
    alive = d.endswith(b"AFTER")
except socket.timeout:
    alive = False
check(flooded < 15000, f"S-12: flood limited (forwarded {flooded}/15000)")
check(alive, "S-12: a normal audio packet is forwarded after the flood")

# ---------------------------------------------------------------- S-16: a video flood must not choke the same session's voice
# Voice and video spend from separate buckets. A starts streaming (B is NOT subscribed: so B's socket buffer
# does not overflow with video, it gets only room voice). A interleaves 20 voice packets into ≈12000 pkt/s
# paced video: all voice packets must reach B. With a shared bucket ≈33% would drop.
time.sleep(1.2)                                     # kovalar dolsun
a.send(7, struct.pack("<HHBB", 1920, 1080, 60, 0))  # StreamStart
time.sleep(0.3)
drain_udp(b.u, 0.2)


def video(fid, idx):
    return (bytes([0xA7, 5, 0, 0]) + struct.pack("<I", 1) + struct.pack("<IHHBBI", fid, idx, 20, 0, 0, 0)
            + b"V" * 1100)


def paced(n, rate, make, extra=None):
    """Sends n packets at rate pkt/s; if extra(i) exists an extra packet is interleaved. Returns the real rate."""
    t0 = time.time()
    for i in range(n):
        a.u.sendto(make(i), (HOST, PORT))
        if extra:
            extra(i)
        if i % 24 == 23:
            ahead = t0 + (i + 1) / rate - time.time()
            if ahead > 0:
                time.sleep(ahead)
    return n / max(1e-6, time.time() - t0)


def mid_voice(i):
    if i % 600 == 300:
        a.u.sendto(voice(50000 + i, b"MIDFLOOD"), (HOST, PORT))


got_voice = 0
end_rx = None
import threading
rx = {"n": 0, "stop": False}


def rx_loop(tag, sock):
    sock.settimeout(0.05)
    while not rx["stop"]:
        try:
            d, _ = sock.recvfrom(2048)
            if d[1] == 3 and d.endswith(tag):
                rx["n"] += 1
        except socket.timeout:
            pass
        except OSError:
            break


th = threading.Thread(target=rx_loop, args=(b"MIDFLOOD", b.u), daemon=True)
th.start()
rate = paced(12000, 12000, lambda i: video(1 + i // 20, i % 20), mid_voice)
time.sleep(0.5)
rx["stop"] = True
th.join()
got_voice = rx["n"]
check(rate > 9000, f"S-16: the video flood is really above the limit (≈{rate:.0f} pkt/s)")
check(got_voice >= 19, f"S-16: the streamer's audio got through under a video flood ({got_voice}/20)")

# a voice flood is limited by its own bucket (300 pkt/s, burst 300): 1000 pkt/s for 2 s ->
# ≈300 + 2×300 = 900 forwarded. In the old shared 8000 bucket all 2000 would pass.
time.sleep(1.2)
rx.update(n=0, stop=False)
th = threading.Thread(target=rx_loop, args=(b"VFLOOD", b.u), daemon=True)
th.start()
paced(2000, 1000, lambda i: voice(60000 + i, b"VFLOOD"))
time.sleep(0.5)
rx["stop"] = True
th.join()
vf = rx["n"]
check(700 <= vf <= 1100, f"S-16: audio flood limited by a separate bucket (forwarded {vf}/2000, expected ≈900)")
a.send(8)                                            # StreamStop
time.sleep(0.2)

# ---------------------------------------------------------------- S-15: empty chunk + resume on a dropped connection
f = a.file_conn()
begin(f, "resume", "r.bin", 2000)
t, body = f.recv_type(203)
r = R(body); r.str(); off = r.u64()
check(off == 0, "upload start offset 0")
f.send(205, s("resume") + struct.pack("<Q", 0) + b"A" * 1000)
time.sleep(0.15)
f.t.close()                                          # connection dropped: half upload

f2 = a.file_conn(rcvbuf=4096)      # small receive buffer: for the download queue limit test
begin(f2, "resume", "r.bin", 2000)
t, body = f2.recv_type(203)
r = R(body); r.str(); off = r.u64()
check(off == 1000, f"S-15: resumes after a broken connection (offset {off})")
f2.send(205, s("resume") + struct.pack("<Q", 0) + b"")     # empty chunk
check(f2.no_reply(0.4), "S-15: empty UploadChunk ignored (no reply)")
f2.send(205, s("resume") + struct.pack("<Q", 1000) + b"B" * 1000)
t, body = f2.recv_type(206)
r = R(body); r.str(); fid = r.u64()
check(t == 206 and fid > 0, "S-15: the continuing upload completed")

# ---------------------------------------------------------------- S-15: download queue limit
# Files over 512 KB: when the server send queue fills, the download record stays waiting.
big = b"Q" * (4 * 1024 * 1024)        # fills the send queue (the record stays waiting)
ids = []
for i in range(9):
    t, _, fid = upload_one(f2, f"q{i}", big)
    ids.append(fid)
check(len(ids) == 9, "9 large files uploaded")
f2.t.settimeout(10)
for fid in ids[:8]:
    f2.send(208, struct.pack("<QQ", fid, 0))
f2.send(208, struct.pack("<QQ", ids[8], 0))       # dokuzuncu: kuyruk dolu
try:
    t, body = f2.recv_type(210, timeout=10)
    r = R(body); r.u64(); why = r.str()
    check("fazla" in why.lower(), f"S-15: the 9th concurrent download is rejected ({why})")
except TimeoutError:
    check(False, "S-15: the 9th concurrent download was not rejected")
f2.t.close()

# ---------------------------------------------------------------- AUD-NET-003: pending uploads per user (4)
f3 = a.file_conn()
accepted, rejected = [], []
for i in range(5):
    key = f"u{i}"
    begin(f3, key, key + ".bin", 1)
    t, body = f3.recv_type((203, 204))
    if t == 203:
        accepted.append(key)
    else:
        r = R(body); r.str(); rejected.append(r.str())
check(len(accepted) == 4 and len(rejected) == 1 and "fazla" in rejected[0].lower(),
      f"AUD-NET-003: pending uploads per user limited to 4 (accepted {len(accepted)}, rejected {rejected[:1]})")
for key in accepted:
    f3.send(207, s(key))
time.sleep(0.2)

# Extra users: the global limit (32) and quota tests can no longer be done with a single account
pool = []
for n in range(10):
    c = Client(f"Yuk{n}_" + sfx)
    if not c.ok:
        break
    pool.append((c, c.file_conn()))
check(len(pool) == 10, f"extra upload clients connected ({len(pool)}/10)")

# ---------------------------------------------------------------- S-03: number of pending uploads (global 32)
accepted, rejected = [], []
for n, (c, f) in enumerate(pool[:9]):
    for i in range(4):
        key = f"c{n}_{i}"
        begin(f, key, key + ".bin", 1)
        t, body = f.recv_type((203, 204))
        if t == 203:
            accepted.append((f, key))
        else:
            r = R(body); r.str(); rejected.append(r.str())
check(len(accepted) == 32 and len(rejected) >= 1 and "fazla" in rejected[0].lower(),
      f"S-03: pending uploads overall limited to 32 (accepted {len(accepted)}, rejected {rejected[:1]})")
for f, key in accepted:
    f.send(207, s(key))
time.sleep(0.3)

# ---------------------------------------------------------------- S-03: file quota (256 MB)
# Consecutive 32 MB declarations (4 per user): when the remaining quota runs out a "kota" refusal must come.
accepted = []
rejected, why = False, ""
for i in range(12):
    f = pool[i // 4][1]
    key = f"k{i}"
    begin(f, key, key + ".bin", 32 << 20)
    t, body = f.recv_type((203, 204))
    r = R(body); r.str()
    if t == 203:
        accepted.append((f, key))
    else:
        rejected = True
        why = r.str()
        break
check(rejected and "kota" in why.lower(),
      f"S-03: upload rejected at the quota limit (accepted {len(accepted)}, {why})")
for f, key in accepted:
    f.send(207, s(key))
time.sleep(0.2)
for c, f in pool:
    f.t.close()
    c.t.close()

# ---------------------------------------------------------------- S-09/S-06b: disk write errors
if DATA:
    hist = os.path.join(DATA, "history")
    prof = os.path.join(DATA, "profiles")
    if os.path.isdir(hist):   # file backend; in sqlite mode there is no history directory (ENOSPC/permission: test_sqlite_store.cpp)
        try:
            for name in os.listdir(hist):
                os.remove(os.path.join(hist, name))
            os.chmod(hist, 0o500)
            a.send(5, struct.pack("<I", 1) + s("disk-hatasi"))
            saw_msg, saw_err = False, False
            end = time.time() + 3
            while time.time() < end and not saw_err:
                try:
                    t, body = a.recv(0.5)
                except (socket.timeout, TimeoutError):
                    continue
                if t == 106:
                    saw_msg = True
                elif t == 112:
                    saw_err = True
            check(saw_err, "S-09: an Error is returned to the client when saving chat fails")
            os.chmod(hist, 0o700)
            a.send(5, struct.pack("<I", 1) + s("tekrar-calisiyor"))
            t, body = b.recv_type(106)
            check(R(body).str() != "", "S-09: the server keeps running after the write error")
        finally:
            os.chmod(hist, 0o700)

    try:
        os.chmod(prof, 0o500)
        png = b"\x89PNG\r\n\x1a\n" + b"x" * 32       # the server only verifies the signature
        a.send(20, bytes([0]) + struct.pack("<I", len(png)) + png)
        t, body = a.recv_type(112, timeout=3)
        check("kaydedilemedi" in R(body).str().lower(), "S-06b: a failed profile picture write is rejected")
    finally:
        os.chmod(prof, 0o700)

# ---------------------------------------------------------------- S-08: ActivityList rate limit + new package detection
a.send(29)
a.recv_type(127)
a.send(29)
check(a.no_reply(0.5), "S-08: a second ActivityList within a second is not answered")


def catalog_ids(body):
    r = R(body)
    n = r.u16()
    ids = []
    for _ in range(n):
        i = r.str(); r.str(); r.str(); r.str(); r.str()
        r.u16(); r.u16()
        ids.append(i)
    return ids


if DATA:
    # New package without restarting the server: the signature change must be detected within ≤1 s.
    pkg = os.path.join(DATA, "activities", "yeni")
    os.makedirs(pkg, exist_ok=True)
    with open(os.path.join(pkg, "activity.conf"), "w") as f:
        f.write("name = Yeni\nicon = emoji:y\nentry = main.qml\nmax_players = 2\n")
    with open(os.path.join(pkg, "main.qml"), "w") as f:
        f.write('import QtQuick\nRectangle { color: "blue" }\n')
    time.sleep(1.1)                                   # 1/s gate per session
    a.send(29)
    _, body = a.recv_type(127, timeout=3)
    check("yeni" in catalog_ids(body), "S-08: a new package is detected without restart")

    # Two clients at once: the signature check is shared, both get the current list.
    time.sleep(1.1)                                   # A's 1/s per session gate
    b.send(29)
    a.send(29)
    ok_b = "yeni" in catalog_ids(b.recv_type(127, timeout=3)[1])
    ok_a = "yeni" in catalog_ids(a.recv_type(127, timeout=3)[1])
    check(ok_a and ok_b, "S-08: concurrent lists are consistent and current")

# ---------------------------------------------------------------- S-04: activity document count limit
try:
    a.send(30, s("deneme"))
    a.recv_type(128, timeout=3)
    f4 = a.file_conn()
    done = 0
    rejected = ""
    for i in range(129):
        t, _, info = upload_one(f4, f"act{i}", b"Z", ch=0, dm="#etkinlik")
        if t == 206:
            done += 1
        else:
            rejected = info
            break
    check(done == 128 and "kaydedilemedi" in rejected.lower(),
          f"S-04: activity file count limited to 128 (ok {done})")
    f4.t.close()
    a.send(33)
except (TimeoutError, ConnectionError) as e:
    check(False, f"S-04: the activity limit test could not run ({e})")

try:
    b.ping()
    check(True, "the server is alive at the end of the tests")
except Exception as e:
    check(False, f"the server is not alive ({e})")

print("RESULT: ALL TESTS PASSED" if ok_all else "RESULT: FAILED")
sys.exit(0 if ok_all else 1)
