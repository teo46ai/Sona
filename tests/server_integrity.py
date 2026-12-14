#!/usr/bin/env python3
"""Server data integrity and disk error injection test (Linux).

Use: python3 tests/server_integrity.py <host> <port> <password> <data_dir>

The disk full (ENOSPC) state is produced without filling the real disk: the path the server is going to write
is symlinked to /dev/full beforehand (the write fails with ENOSPC). Works only in the
temporary data directory of the test server.

Scope: S-06 (atomicWrite ENOSPC), S-05 (finalize flush ENOSPC), S-07 (orphan .part/.meta after a failed
finalize), S-06b (profile picture ENOSPC), S-14 (read record when a room is
deleted), connection drop after a half upload.
"""
import hashlib
import os
import socket
import struct
import sys
import time
from sona_client import connect, Keys

HOST, PORT, PASS, DATA = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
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
    def str(self): n = self.u16(); v = self.b[self.p:self.p + n].decode(errors="replace"); self.p += n; return v


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = b""

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv(self, timeout=5):
        self.t.settimeout(timeout)
        while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
            d = self.t.recv(1 << 20)
            if not d:
                raise ConnectionError("closed")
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


class Client(Conn):
    def __init__(self, name):
        super().__init__()
        self.name = name
        self.lname = name.lower()
        self.send(1, struct.pack("<H", 5) + s("integrity"))
        _, body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + hashlib.sha256(("int-" + name).encode()).digest())
        _, body = self.recv_type(101)
        r = R(body)
        self.ok = r.u8() == 1
        r.str()
        self.uid, self.token = r.u32(), r.u64()
        if self.ok:
            self.keys = Keys(self.recv_type(134)[1])

    def file_conn(self):
        f = Conn()
        f.send(214, struct.pack("<I", self.uid) + self.keys.file_token)
        f.recv_type(201)
        return f

    def ping(self):
        self.send(12, struct.pack("<Q", 1))
        self.recv_type(111, 3)


def hexs(x): return x.encode().hex()


sfx = str(int(time.time()) % 100000)
a = Client("Int" + sfx)
check(a.ok, "client connected")

# ------------------------------------------------ S-06: atomicWrite ENOSPC -> existing file kept
chan_file = os.path.join(DATA, "channels.txt")
before = open(chan_file, "rb").read()
tmp = chan_file + ".tmp"
os.symlink("/dev/full", tmp)
a.send(14, s("enospc-oda"))                       # CreateChannel -> saveChannels -> atomicWrite
try:
    a.recv_type(113, 3)                            # the room is added in memory (broadcast happens)
except TimeoutError:
    pass
time.sleep(0.3)
after = open(chan_file, "rb").read()
check(after == before and len(before) > 0, "S-06: channels.txt was not replaced with partial/empty content on ENOSPC")
check(not os.path.lexists(tmp), "S-06: a failed atomic write cleaned its temporary file")
a.ping()
check(True, "S-06: the server answers after ENOSPC")

# ------------------------------------------------ S-05 + S-07: finalize flush ENOSPC
files_dir = os.path.join(DATA, "files")
os.makedirs(files_dir, exist_ok=True)
bins_before = {n for n in os.listdir(files_dir) if n.endswith(".bin")}
f = a.file_conn()
ukey = "enospc1"
part = os.path.join(DATA, "uploads", hexs(a.lname + "|" + ukey) + ".part")
os.symlink("/dev/full", part)                      # .part write ENOSPC
data = b"K" * 300                                  # stays in the stream buffer: the error shows at close()/flush
f.send(202, s(ukey) + s("k.bin") + struct.pack("<Q", len(data)) + struct.pack("<I", 1) + s("") + s(""))
t, body = f.recv_type((203, 204))
r = R(body); r.str()
off = r.u64() if t == 203 else 0
f.send(205, s(ukey) + struct.pack("<Q", off) + data)
t, body = f.recv_type((206, 204), timeout=5)
r = R(body); r.str()
why = r.str() if t == 204 else ""
check(t == 204, f"S-05: upload not reported successful with a full disk ({why or 'UploadDone arrived!'})")
check(not os.path.lexists(part) and not os.path.exists(part + ".meta"),
      "S-07: no orphan .part/.meta after a failed finalize")
idx = os.path.join(DATA, "files", "index.tsv")
listed = os.path.exists(idx) and b"k.bin" in open(idx, "rb").read()
check(not listed, "S-05: the failed upload was not added to the file index")
bins_after = {n for n in os.listdir(files_dir) if n.endswith(".bin")}
check(bins_after == bins_before, f"S-05: the failed upload left no .bin under files/ ({len(bins_after - bins_before)} new)")

# half upload + connection drop: recording can continue, file consistent
ukey2 = "half1"
f.send(202, s(ukey2) + s("h.bin") + struct.pack("<Q", 600000) + struct.pack("<I", 1) + s("") + s(""))
f.recv_type(203)
f.send(205, s(ukey2) + struct.pack("<Q", 0) + b"H" * 262144)
time.sleep(0.2)
f.t.close()
time.sleep(0.3)
part2 = os.path.join(DATA, "uploads", hexs(a.lname + "|" + ukey2) + ".part")
check(os.path.exists(part2) and os.path.getsize(part2) == 262144,
      "interrupted upload: .part has the received bytes (for resume)")
f2 = a.file_conn()
f2.send(207, s(ukey2))                             # UploadCancel
time.sleep(0.3)
check(not os.path.exists(part2) and not os.path.exists(part2 + ".meta"), "cancelled partial upload cleaned up")
f2.t.close()

# ------------------------------------------------ S-06b: profil resmi ENOSPC
img = os.path.join(DATA, "profiles", hexs(a.lname) + "_0.img")
os.makedirs(os.path.dirname(img), exist_ok=True)
if os.path.lexists(img):
    os.remove(img)
os.symlink("/dev/full", img)
png = b"\x89PNG\r\n\x1a\n" + b"p" * 64
a.send(20, bytes([0]) + struct.pack("<I", len(png)) + png)
t, body = a.recv_type((112, 105), 3)
check(t == 112 and "kaydedilemedi" in R(body).str().lower(), "S-06b: profile picture rejected on ENOSPC, profile unchanged")
os.remove(img)

# ------------------------------------------------ S-09: chat record ENOSPC (file opens, flush fails)
hist = os.path.join(DATA, "history", "1.log")
saved = open(hist, "rb").read() if os.path.exists(hist) else None
if os.path.lexists(hist):
    os.remove(hist)
os.symlink("/dev/full", hist)
a.send(5, struct.pack("<I", 1) + s("enospc-sohbet"))
got_err = False
end = time.time() + 3
while time.time() < end and not got_err:
    try:
        t, body = a.recv(0.5)
    except (socket.timeout, TimeoutError):
        continue
    got_err = t == 112 and "kaydedilemedi" in R(body).str().lower()
check(got_err, "S-09: chat save failure reported to the client on ENOSPC")
os.remove(hist)
if saved is not None:
    open(hist, "wb").write(saved)

# ------------------------------------------------ S-14: deleting a room clears the read record
a.send(14, s("okundu-oda"))
t, body = a.recv_type(113)
cid = R(body).u32()
a.send(5, struct.pack("<I", cid) + s("ilk mesaj"))
t, body = a.recv_type(106)
mid = struct.unpack_from("<Q", body, 4)[0]
a.send(28, struct.pack("<I", cid) + s("") + struct.pack("<Q", mid))
time.sleep(6.5)                                    # read receipts are written to disk within 5 s at most
reads = os.path.join(DATA, "reads.tsv")
key = f"c:{cid}"
has_before = os.path.exists(reads) and key.encode() in open(reads, "rb").read()
check(has_before, f"S-14: read record written to disk ({key})")
a.send(15, struct.pack("<I", cid))                 # DeleteChannel
a.recv_type(114)
time.sleep(6.5)
has_after = key.encode() in open(reads, "rb").read()
check(not has_after, "S-14: the read record is also removed from the persistent file when the room is deleted")

a.ping()
check(True, "the server is alive at the end of the tests")
print("RESULT: ALL TESTS PASSED" if ok_all else "RESULT: FAILED")
sys.exit(0 if ok_all else 1)
