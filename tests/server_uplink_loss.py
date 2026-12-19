#!/usr/bin/env python3
"""Upload loss line of the server status log:  python3 tests/server_uplink_loss.py <host> <port> <password> <server log>
The server must run with stats_interval = 2. One client skips every 10th counter (10% loss), another sends everything."""
import hashlib, re, socket, struct, sys, time
from sona_client import connect, Keys, MediaSocket

HOST, PORT, PASS, LOG = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]


def s(x): b = x.encode(); return struct.pack("<H", len(b)) + b


class Client:
    def __init__(self, name):
        self.t, self.buf = connect(HOST, PORT), b""
        self.send(1, struct.pack("<H", 5) + s("loss"))
        body = self.recv(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + hashlib.sha256(name.encode()).digest())
        body = self.recv(101)
        assert body[0] == 1, "login failed"
        n, = struct.unpack_from("<H", body, 1)
        self.uid, self.token = struct.unpack_from("<IQ", body, 3 + n)
        self.u = MediaSocket(Keys(self.recv(134)), timeout=2)
        self.u.sendto(bytes([0xA7, 1, 0, 0]) + struct.pack("<IQ", self.uid, self.token), (HOST, PORT))
        self.u.recvfrom(2048)

    def send(self, t, p=b""): self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv(self, want):
        while True:
            while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
                d = self.t.recv(1 << 20)
                if not d: raise ConnectionError("closed")
                self.buf += d
            ln, t = struct.unpack_from("<IH", self.buf)
            body, self.buf = self.buf[6:4 + ln], self.buf[4 + ln:]
            if t == want: return body


lossy, clean = Client("LossyUp"), Client("CleanUp")
voice = bytes([0xA7, 3, 0, 0]) + struct.pack("<IHIB", 0, 1, 480, 3) + b"OPUS"
for i in range(900):                      # ~4.5 s: covers at least one full status window
    if i % 10 == 9: lossy.u.counter += 1  # this packet "was lost on the way"
    lossy.u.sendto(voice, (HOST, PORT))
    clean.u.sendto(voice, (HOST, PORT))
    time.sleep(0.005)
time.sleep(2.5)
log = open(LOG, encoding="utf-8", errors="replace").read()
pcts = [float(x) for x in re.findall(r"uplink loss: LossyUp (\d+\.\d)%", log)]
ok = bool(pcts) and all(7.0 <= p <= 12.0 for p in pcts) and "uplink loss: CleanUp" not in log
print(("OK   " if ok else "FAIL ") + f"uplink loss lines for LossyUp: {pcts}, none for CleanUp")
sys.exit(0 if ok else 1)
