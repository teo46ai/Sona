#!/usr/bin/env python3
"""Server network lifecycle and protocol resilience test (Linux).

Use: python3 tests/server_network.py <host> <port> <password> <server_pid>

Scope:
  - several frames in one TCP read; a frame arriving byte by byte; half frame + drop
  - invalid length (<2, >1024 before authentication, >4 MiB after), message before authentication
  - unknown message type, truncated/broken payloads (all known types), random TCP fuzz
  - UDP: short/wrong magic/unknown type/wrong token/excessive NACK count, random UDP fuzz
  - packets from the old UDP endpoint after the session closes are not forwarded
  - fast room switching, 300 consecutive connect-disconnects: fd/RSS stability
  - slow TCP client: send queue limited (server memory does not grow, the client is closed)
After every step the server is verified alive with a separate client (Ping/Pong).
"""
import hashlib
import os
import random
import socket
import struct
import sys
import time
from sona_client import connect, Keys, MediaSocket

HOST, PORT, PASS, PID = sys.argv[1], int(sys.argv[2]), sys.argv[3], int(sys.argv[4])
ok_all = True
rng = random.Random(1234)
# ASan quarantine keeps freed memory: RSS thresholds mean something only in a build without sanitizers.
# In a sanitizer build LSan checks leaks (at exit); RSS is only reported.
SANITIZER = os.environ.get("SONA_SANITIZER") == "1"


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg)
    ok_all &= bool(cond)


def s(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


def frame(t, p=b""):
    return struct.pack("<IH", 2 + len(p), t) + p


def fds():
    return len(os.listdir(f"/proc/{PID}/fd"))


def rss_kb():
    for line in open(f"/proc/{PID}/status"):
        if line.startswith("VmRSS:"):
            return int(line.split()[1])
    return 0


class Conn:
    def __init__(self, rcvbuf=None):
        self.t = connect(HOST, PORT, rcvbuf=rcvbuf)
        self.buf = b""

    def send(self, t, p=b""):
        self.t.sendall(frame(t, p))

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
            if t == want:
                return t, b
        raise TimeoutError(str(want))

    def closed_by_server(self, timeout=3):
        # it. 17 R1: the close is detected WITHOUT the TLS layer, with the copied raw socket. Read through TLS, the server's
        # RST left traces in OpenSSL's thread error queue/errno and under load the next SSL_read of ANOTHER socket (the watchdog)
        # gave a false ConnectionResetError (in the kernel the watchdog was ESTABLISHED, SO_ERROR 0).
        raw = socket.socket(fileno=os.dup(self.t.fileno()))
        raw.settimeout(timeout)
        try:
            while True:
                d = raw.recv(65536)
                if not d:
                    return True
        except (ConnectionResetError, BrokenPipeError):
            return True
        except (socket.timeout, TimeoutError):
            return False
        finally:
            raw.close()


class Client(Conn):
    def __init__(self, name, rcvbuf=None):
        super().__init__(rcvbuf)
        self.name = name
        self.send(1, struct.pack("<H", 5) + s("network"))
        _, body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + hashlib.sha256(("net-" + name).encode()).digest())
        _, body = self.recv_type(101)
        self.ok = body[0] == 1
        rl = struct.unpack_from("<H", body, 1)[0]
        self.uid, self.token = struct.unpack_from("<IQ", body, 3 + rl)
        if self.ok:
            self.keys = Keys(self.recv_type(134)[1])
            self.u = MediaSocket(self.keys, timeout=0.3)

    def udp_hello(self):
        self.u.sendto(bytes([0xA7, 1, 0, 0]) + struct.pack("<IQ", self.uid, self.token), (HOST, PORT))
        d, _ = self.u.recvfrom(2048)
        return d[1] == 2

    def ping(self, timeout=3):
        self.send(12, struct.pack("<Q", 7))
        self.recv_type(111, timeout)


sfx = str(int(time.time()) % 100000)
watch = Client("Wd" + sfx)                          # liveness watchdog


def alive(tag):
    t0 = time.time()
    try:
        watch.ping()
        return True
    except Exception as e:  # noqa: BLE001
        # it. 17 (R1): full diagnostics to tell the kind of an intermittent error (threshold unchanged: 3 s)
        try:
            to = watch.t.gettimeout()
        except OSError:
            to = "?"
        # Kernel TCP state and SO_ERROR: did a real RST arrive, or was the error born in user space (ssl/errno)?
        kst, soerr = "?", "?"
        try:
            lport = watch.t.getsockname()[1]
            soerr = watch.t.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
            st_names = {"01": "ESTABLISHED", "07": "CLOSE", "08": "CLOSE_WAIT", "04": "FIN_WAIT1", "05": "FIN_WAIT2"}
            for line in open("/proc/net/tcp").readlines()[1:]:
                f = line.split()
                if f[1].endswith(f":{lport:04X}"):
                    kst = st_names.get(f[3], f[3]) + f" rx_kuyruk {int(f[4].split(':')[1], 16)}"
        except OSError as e2:
            kst = f"unreadable ({e2})"
        print(f"      watchdog kernel state: {kst} | SO_ERROR {soerr}")
        print(f"      watchdog Ping error ({tag}): {type(e).__name__}: {e!r} | after {time.time() - t0:.3f} s |"
              f"buffer {len(watch.buf)} B | socket timeout {to} | server RSS {rss_kb()} KB")
        return False


fd0, rss0 = fds(), rss_kb()

# ------------------------------------------------ framing
c = Client("Fr" + sfx)
c.t.sendall(b"".join(frame(12, struct.pack("<Q", i)) for i in range(5)))   # 5 Ping tek yazmada
n = 0
try:
    for _ in range(5):
        c.recv_type(111, 2)
        n += 1
except TimeoutError:
    pass
check(n == 5, f"5 frames in one TCP write: 5 Pong ({n})")
raw = frame(12, struct.pack("<Q", 99))
for byte in raw:                                     # byte by byte
    c.t.sendall(bytes([byte]))
    time.sleep(0.002)
try:
    c.recv_type(111, 2)
    check(True, "a frame arriving byte by byte was assembled")
except TimeoutError:
    check(False, "a frame arriving byte by byte was not assembled")
c.t.sendall(raw[:7])                                 # half frame + drop
c.t.close()
time.sleep(0.2)
check(alive("half frame"), "disconnect after half a frame: server alive")

# ------------------------------------------------ invalid lengths / order
for desc, data in [("uzunluk < 2", struct.pack("<IH", 1, 12)),
                   ("before authentication > 1024", struct.pack("<IH", 2000, 1) + b"x" * 100),
                   ("ChatSend before authentication", frame(5, struct.pack("<I", 1) + s("x"))),
                   ("unknown type before authentication", frame(999))]:
    k = Conn()
    k.t.sendall(data)
    check(k.closed_by_server(3), f"{desc}: connection closed")
k = Client("Big" + sfx)
k.t.sendall(struct.pack("<IH", (4 << 20) + 100, 5))  # length > 4 MiB after authentication
check(k.closed_by_server(3), "frame > 4 MiB after authentication: connection closed")
check(alive("invalid length"), "server alive after invalid lengths")

# ------------------------------------------------ unknown type + truncated payloads + TCP fuzz (after authentication)
z = Client("Fz" + sfx)
z.send(999, b"abc")
z.ping()
check(True, "unknown message type ignored, session alive")
known = list(range(1, 40)) + list(range(100, 134)) + list(range(200, 214))
for t in known:                                      # empty and 1..7 byte truncated payload of every type
    if t in (2, 12):
        continue
    for ln in range(0, 8):
        z.t.sendall(frame(t, bytes(rng.getrandbits(8) for _ in range(ln))))
    time.sleep(0.08)                                 # control rate bucket (100/s): so truncated payloads really get processed
check(alive("truncated payloads"), "truncated payloads for all known types: server alive")
fuzz_sent = 0
for i in range(3000):                                # random type + random payload
    t = rng.choice(known + [rng.randrange(0, 65536)])
    if t in (2, 15):                                 # room deletion: fuzz must not empty the server data
        continue
    ln = rng.choice([0, 1, 2, 3, 4, 8, 16, 64, 300, 2000])
    payload = bytes(rng.getrandbits(8) for _ in range(ln))
    try:
        z.t.sendall(frame(t, payload))
        fuzz_sent += 1
    except OSError:
        z = Client("Fz2" + sfx + str(i))             # if the server closed, continue with a new session
    if i % 50 == 49:
        time.sleep(0.5)
    if i % 1000 == 999:
        alive("fuzz ara")
check(alive("TCP fuzz"), f"random TCP fuzz ({fuzz_sent} frames): server alive")

# ------------------------------------------------ UDP resilience
u = Client("Ud" + sfx)
check(u.udp_hello(), "UDP HelloAck")
bad = [b"", b"\xa7", b"\x00" * 8, bytes([0xA7, 99, 0, 0]) + b"\x00" * 20,
       bytes([0xA7, 1, 0, 0]) + struct.pack("<IQ", u.uid, u.token ^ 1),          # wrong token
       bytes([0xA7, 5, 0, 0]) + struct.pack("<I", 0) + b"\x01" * 5,              # short video
       bytes([0xA7, 8, 0, 0]) + struct.pack("<I", 0) + struct.pack("<IIH", u.uid, 1, 0xFFFF)]   # excessive NACK count
for p in bad:
    u.u.sendto(p, (HOST, PORT))          # valid envelope, broken inner packet
    u.u.raw.sendto(p, (HOST, PORT))      # ham bozuk tel verisi
for i in range(5000):
    ln = rng.choice([1, 7, 8, 9, 15, 22, 40, 200, 1200, 1500])
    p = bytes(rng.getrandbits(8) for _ in range(ln))
    if ln >= 2 and rng.random() < 0.7:
        p = bytes([0xA7, rng.choice([1, 2, 3, 4, 5, 6, 7, 8, 9, 200])]) + p[2:]
    u.u.sendto(p, (HOST, PORT))          # valid envelope, broken inner packet
    u.u.raw.sendto(p, (HOST, PORT))      # ham bozuk tel verisi
    if i % 200 == 199:
        time.sleep(0.01)
check(alive("UDP fuzz"), "broken + random UDP (5000 packets): server alive")

# ------------------------------------------------ UDP packets of an old session are not forwarded
a = Client("Oa" + sfx)
b = Client("Ob" + sfx)
a.send(3, struct.pack("<I", 1))
b.send(3, struct.pack("<I", 1))
time.sleep(0.2)
a.udp_hello()
b.udp_hello()
voice = bytes([0xA7, 3, 0, 0]) + struct.pack("<I", 0) + struct.pack("<HIB", 1, 960, 1) + b"STALE"
a.t.close()                                          # the session closes (the UDP socket stays open)
time.sleep(0.4)
a.u.sendto(voice, (HOST, PORT))
try:
    b.u.settimeout(0.5)
    while True:
        d, _ = b.u.recvfrom(2048)
        if d.endswith(b"STALE"):
            check(False, "UDP audio of a closed session was forwarded")
            break
except socket.timeout:
    check(True, "UDP packets of a closed session are not forwarded")

# ------------------------------------------------ fast room switching
r = Client("Rc" + sfx)
r.send(14, s("ikinci-" + sfx))
_, body = r.recv_type(113)
ch2 = struct.unpack_from("<I", body)[0]
for i in range(40):
    r.send(3, struct.pack("<I", 1 if i % 2 else ch2))
    time.sleep(0.005)
r.ping()
check(True, "40 fast room changes: session alive")
r.send(15, struct.pack("<I", ch2))

# ------------------------------------------------ repeated connect-disconnect: resource stability
time.sleep(0.5)
fd_a, rss_a = fds(), rss_kb()
for i in range(300):
    x = Client(f"Cy{sfx}_{i % 20}")                  # reconnecting with the same device/name is tested too
    x.u.close()
    x.t.close()
time.sleep(1.5)
fd_b, rss_b = fds(), rss_kb()
check(fd_b - fd_a <= 2, f"fd stable after 300 connect-disconnect ({fd_a} -> {fd_b})")
if SANITIZER:
    print(f"      (ASan) 300 connect-disconnect RSS: {rss_a} -> {rss_b} KB — leaks are checked by LSan")
else:
    check(rss_b - rss_a < 4096, f"RSS growth after 300 connect-disconnect < 4 MB ({rss_a} -> {rss_b} KB)")

# ------------------------------------------------ slow TCP client: queue limit
slow = Client("Sl" + sfx, rcvbuf=4096)
png = b"\x89PNG\r\n\x1a\n" + bytes(rng.getrandbits(8) for _ in range(1400 * 1024))
slow.send(20, bytes([0]) + struct.pack("<I", len(png)) + png)   # 1.4 MB avatar
time.sleep(0.5)
rss_s0 = rss_kb()
for i in range(40):                                  # 40 × 1.4 MB > 16 MB queue limit; not reading
    try:
        slow.send(21, s(slow.name) + bytes([0]))
    except OSError:
        break
    time.sleep(0.03)
time.sleep(1.0)
rss_s1 = rss_kb()
closed = slow.closed_by_server(5)
check(closed, "slow (non-reading) client closed when the send queue fills")
if SANITIZER:
    print(f"      (ASan) slow client RSS growth: {(rss_s1 - rss_s0) // 1024} MB")
else:
    check(rss_s1 - rss_s0 < 40 * 1024, f"server RSS growth for a slow client is bounded ({(rss_s1 - rss_s0) // 1024} MB)")
check(alive("slow client"), "server alive after the slow client")

time.sleep(1.0)
fd1 = fds()
print(f"      fd: start {fd0}, end {fd1}; RSS: {rss0} -> {rss_kb()} KB")
print("RESULT: ALL TESTS PASSED" if ok_all else "RESULT: FAILED")
sys.exit(0 if ok_all else 1)
