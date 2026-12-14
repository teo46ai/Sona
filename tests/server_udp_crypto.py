"""Server behaviour of protected UDP (protocol v5). 127.0.0.1 only, synthetic data.

Use: python3 tests/server_udp_crypto.py <telsiz-server> <port> <work_dir>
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

from sona_client import Keys, MediaSocket, connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST, PASS = "127.0.0.1", "udptest"
ADDR = (HOST, PORT)
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(WORK)
CONF = os.path.join(WORK, "server.conf")
LOG = os.path.join(WORK, "server.log")
with open(CONF, "w") as f:
    f.write(f"server_name = Udp\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 8\n"
            f"data_dir = {WORK}/data\nchannels = genel\nrekey_seconds = 6\n")
ensure_cert(BIN, CONF)
srv = subprocess.Popen([BIN, "-c", CONF], stdout=open(LOG, "w"), stderr=subprocess.STDOUT)
for _ in range(100):
    try:
        socket.create_connection(ADDR, timeout=0.2).close()
        break
    except OSError:
        time.sleep(0.1)

failed = 0


def check(ok, what):
    global failed
    print(("  OK   " if ok else "  FAIL") + what)
    failed += 0 if ok else 1


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = b""

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv_type(self, want, timeout=5):
        end = time.time() + timeout
        while True:
            while len(self.buf) >= 6 and len(self.buf) >= 4 + struct.unpack_from("<I", self.buf)[0]:
                ln, t = struct.unpack_from("<IH", self.buf)
                body, self.buf = self.buf[6:4 + ln], self.buf[4 + ln:]
                if t == want:
                    return body
            left = end - time.time()
            if left <= 0:
                raise TimeoutError(str(want))
            self.t.settimeout(left)
            d = self.t.recv(65536)
            if not d:
                raise ConnectionError("closed")
            self.buf += d

    def closed(self, timeout=3):
        try:
            self.recv_type(0xFFFF, timeout)
        except TimeoutError:
            return False
        except OSError:
            return True
        return False


class Client(Conn):
    def __init__(self, name):
        super().__init__()
        self.send(1, struct.pack("<H", 5) + s("udp"))
        body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + hashlib.sha256(("udp-" + name).encode()).digest())
        body = self.recv_type(101)
        rl = struct.unpack_from("<H", body, 1)[0]
        self.uid, self.token = struct.unpack_from("<IQ", body, 3 + rl)
        self.keys = Keys(self.recv_type(134))
        self.u = MediaSocket(self.keys, timeout=0.5)
        self.seq = 0

    def hello(self):
        return struct.pack("<BBHIQ", 0xA7, 1, 0, self.uid, 0)

    def voice(self, tag):
        self.seq += 1
        return struct.pack("<BBHI", 0xA7, 3, 0, 0) + struct.pack("<HIB", self.seq, self.seq * 960, 1) + tag


def got(sock, tag, wait=0.4):
    """How many times an inner packet ending with tag arrived at sock."""
    n, end = 0, time.time() + wait
    while time.time() < end:
        try:
            d, _ = sock.recvfrom(2048)
        except (socket.timeout, TimeoutError):
            continue
        n += d.endswith(tag)
    return n


a, b = Client("ali"), Client("banu")
check(a.token == 0, "no UDP token in AuthResult")
check(a.keys.conn_id != b.keys.conn_id and a.keys.c2s_key != b.keys.c2s_key and a.keys.c2s_key != a.keys.s2c_key,
      "separate key per session and direction")
for c in (a, b):
    c.u.sendto(c.hello(), ADDR)
    d, _ = c.u.recvfrom(2048)
    check(d[1] == 2, "protected Hello -> HelloAck")
    c.send(3, struct.pack("<I", 1))
time.sleep(0.2)

wire = a.u.seal(a.voice(b"SECRETVOICE"))
check(b"SECRETVOICE" not in wire, "no plain content in wire data")
a.u.raw.sendto(wire, ADDR)
b.u.raw.settimeout(1)
out, _ = b.u.raw.recvfrom(2048)
check(b"SECRETVOICE" not in out and b.u.open(out).endswith(b"SECRETVOICE"), "forwarded packet protected with the recipient's key")
a.u.raw.sendto(wire, ADDR)
check(got(b.u, b"SECRETVOICE") == 0, "replayed packet is not forwarded")

bad = bytearray(a.u.seal(a.voice(b"TAMPER")))
bad[-1] ^= 1
a.u.raw.sendto(bytes(bad), ADDR)
hdr = bytearray(a.u.seal(a.voice(b"HEADER")))
hdr[6] ^= 1                                           # counter (AAD) modified
a.u.raw.sendto(bytes(hdr), ADDR)
unknown = bytearray(a.u.seal(a.voice(b"UNKNOWN")))
unknown[2] ^= 0xFF
a.u.raw.sendto(bytes(unknown), ADDR)
a.u.raw.sendto(a.voice(b"PLAIN"), ADDR)               # old plain packet
check(got(b.u, b"TAMPER") + got(b.u, b"HEADER", 0.1) + got(b.u, b"UNKNOWN", 0.1) + got(b.u, b"PLAIN", 0.1) == 0,
      "broken tag / header / unknown id / plain packet rejected")

late = a.u.seal(a.voice(b"REORDER1"))
first = a.u.seal(a.voice(b"REORDER2"))
a.u.raw.sendto(first, ADDR)
a.u.raw.sendto(late, ADDR)
check(got(b.u, b"REORDER2") == 1, "out of order: the new packet was forwarded")
time.sleep(0.05)
a.u.raw.sendto(late, ADDR)
check(got(b.u, b"REORDER1") <= 0, "second copy of the out-of-order packet rejected")

# ---- endpoint hijacking: replaying a captured packet from another address does not change routing
attacker = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
attacker.settimeout(0.3)
stolen = b.u.seal(b.hello())
b.u.raw.sendto(stolen, ADDR)
b.u.recvfrom(2048)
attacker.sendto(stolen, ADDR)
a.u.sendto(a.voice(b"HIJACK"), ADDR)
try:
    attacker.recvfrom(2048)
    check(False, "routing does not change with replay")
except (socket.timeout, TimeoutError):
    check(got(b.u, b"HIJACK") == 1, "routing does not change with replay")

# ---- real address change (NAT): a new, verified packet binds the new address
time.sleep(1.1)
old = b.u.raw
b.u.raw = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
b.u.raw.settimeout(0.5)
b.u.sendto(b.hello(), ADDR)
d, _ = b.u.recvfrom(2048)
a.u.sendto(a.voice(b"MOVED"), ADDR)
check(d[1] == 2 and got(b.u, b"MOVED") == 1, "verified new address bound")
old.close()

# ---- file connection
f1 = Conn()
f1.send(214, struct.pack("<I", a.uid) + bytes(32))
check(f1.closed(), "wrong file token rejected")
f2 = Conn()
f2.send(200, struct.pack("<IQ", a.uid, 0))
check(f2.closed(), "old FileHello (without token) rejected")
f3 = Conn()
f3.send(214, struct.pack("<I", a.uid) + b.keys.file_token)
check(f3.closed(), "another session's file token rejected")
f4 = Conn()
f4.send(214, struct.pack("<I", a.uid) + a.keys.file_token)
f4.recv_type(201)
check(True, "correct file token accepted")

# ---- anahtar yenileme
newa = Keys(a.recv_type(134, 12))
newb = Keys(b.recv_type(134, 12))
check(newa.epoch == 1 and newa.conn_id == a.keys.conn_id and newa.c2s_key != a.keys.c2s_key
      and newa.file_token == a.keys.file_token, "renewal: epoch 1, new key, same id")
a.u.sendto(a.voice(b"OLDKEY"), ADDR)                   # not moved yet: the old key works
check(got(b.u, b"OLDKEY") == 1, "no loss with the old key during the transition")
stale = a.u.seal(a.voice(b"STALEKEY"))
oldb = b.u.keys
a.u.install(newa)
a.u.sendto(a.voice(b"NEWKEY"), ADDR)                   # the server moves a to the new key
check(got(b.u, b"NEWKEY") == 1, "sending with the new key; reaches a not yet switched recipient with the old key")
b.u.install(newb)
b.u.sendto(b.hello(), ADDR)
d, _ = b.u.recvfrom(2048)
check(d[1] == 2, "the answer comes with the new key")
time.sleep(5.5)
a.u.raw.sendto(stale, ADDR)
check(got(b.u, b"STALEKEY") == 0, "the old key is rejected after 5 s")

# ---- packet of an old session
keep = a.u.seal(a.voice(b"DEADSESSION"))
a.t.close()
time.sleep(0.5)
a.u.raw.sendto(keep, ADDR)
try:
    check(got(b.u, b"DEADSESSION") == 0, "packet of a closed session is not forwarded")
except AssertionError:
    check(False, "closed session test: unexpected epoch")

# ---- file of a deleted room
b.send(14, s("silinecek"))
room = struct.unpack_from("<I", b.recv_type(113))[0]
fb = Conn()
fb.send(214, struct.pack("<I", b.uid) + b.keys.file_token)
fb.recv_type(201)
fb.send(202, s("k1") + s("sir.txt") + struct.pack("<QI", 4, room) + s("") + s(""))
fb.recv_type(203)
fb.send(205, s("k1") + struct.pack("<Q", 0) + b"veri")
done = fb.recv_type(206)
fid = struct.unpack_from("<Q", done, len(done) - 8)[0]
fb.send(208, struct.pack("<QQ", fid, 0))
fb.recv_type(209)
fb.recv_type(212)
b.send(15, struct.pack("<I", room))
time.sleep(0.3)
fb.send(208, struct.pack("<QQ", fid, 0))
fb.recv_type(210)
check(True, "the file of a deleted room cannot be downloaded")

# ---- repeated bad file tokens block the address; a name with control characters cannot split the log
x = Conn()
x.send(1, struct.pack("<H", 5) + s("udp"))
x.recv_type(100)
x.send(2, s("kotu\n[sahte satır]") + bytes(32) + bytes(32))
x.recv_type(101)
for _ in range(5):
    y = Conn()
    y.send(214, struct.pack("<I", b.uid) + bytes(32))
    y.closed()
z = Conn()
z.send(214, struct.pack("<I", b.uid) + b.keys.file_token)
check(z.closed(), "address temporarily blocked after wrong token attempts")
check("\n[sahte satır]" not in open(LOG, encoding="utf-8", errors="replace").read(), "no line can be injected into the log")

check(srv.poll() is None, "server is up")
srv.send_signal(signal.SIGTERM)
srv.wait(timeout=20)
log = open(LOG, encoding="utf-8", errors="replace").read()
check(a.keys.c2s_key.hex() not in log and a.keys.file_token.hex() not in log, "no key in the log")
check(srv.returncode == 0, f"clean shutdown (exit {srv.returncode})")
print("RESULT:" + ("FAILED" if failed else "PASSED") + f" ({failed} errors)")
sys.exit(1 if failed else 0)
