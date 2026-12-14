"""Capture check: all bytes between client and server pass through a local forwarder and are recorded;
known plain text markers (name, chat, DM, file name/content, token, synthetic audio) must not appear on the wire.

This is a leak smoke test, NOT a cryptographic proof. 127.0.0.1 and synthetic data only.
Use: python3 tests/server_capture.py <telsiz-server> <port> <work_dir>
"""
import hashlib
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

from sona_client import Keys, MediaSocket, connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST, PASS, RELAY = "127.0.0.1", "GizliParola-4711", PORT + 1
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(WORK)
CONF = os.path.join(WORK, "server.conf")
with open(CONF, "w") as f:
    f.write(f"server_name = GizliSunucuAdi\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 8\n"
            f"data_dir = {WORK}/data\nchannels = genel\n")
ensure_cert(BIN, CONF)
srv = subprocess.Popen([BIN, "-c", CONF], stdout=open(os.path.join(WORK, "server.log"), "w"), stderr=subprocess.STDOUT)
for _ in range(100):
    try:
        socket.create_connection((HOST, PORT), timeout=0.2).close()
        break
    except OSError:
        time.sleep(0.1)

captured = {"tcp": bytearray(), "udp": bytearray()}


def pump(src, dst):
    try:
        while True:
            d = src.recv(65536)
            if not d:
                break
            captured["tcp"] += d
            dst.sendall(d)
    except OSError:
        pass
    finally:
        for s_ in (src, dst):
            try:
                s_.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


def tcp_relay(listener):
    while True:
        try:
            c, _ = listener.accept()
        except OSError:
            return
        u = socket.create_connection((HOST, PORT))
        threading.Thread(target=pump, args=(c, u), daemon=True).start()
        threading.Thread(target=pump, args=(u, c), daemon=True).start()


def udp_relay(front):
    backs = {}

    def back_to_front(back, addr):
        while True:
            try:
                d = back.recv(4096)
            except OSError:
                return
            captured["udp"] += d
            front.sendto(d, addr)

    while True:
        try:
            d, addr = front.recvfrom(4096)
        except OSError:
            return
        if addr not in backs:
            backs[addr] = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            backs[addr].connect((HOST, PORT))
            threading.Thread(target=back_to_front, args=(backs[addr], addr), daemon=True).start()
        captured["udp"] += d
        backs[addr].send(d)


lst = socket.socket()
lst.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
lst.bind((HOST, RELAY))
lst.listen(16)
front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
front.bind((HOST, RELAY))
threading.Thread(target=tcp_relay, args=(lst,), daemon=True).start()
threading.Thread(target=udp_relay, args=(front,), daemon=True).start()


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


class Conn:
    def __init__(self):
        self.t = connect(HOST, RELAY)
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
            self.t.settimeout(max(0.05, end - time.time()))
            d = self.t.recv(65536)
            if not d:
                raise ConnectionError("closed")
            self.buf += d


class Client(Conn):
    def __init__(self, name):
        super().__init__()
        self.send(1, struct.pack("<H", 5) + s("capture"))
        body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.device = hashlib.sha256(("capture-" + name).encode()).digest()
        self.proof = proof
        self.send(2, s(name) + proof + self.device)
        body = self.recv_type(101)
        rl = struct.unpack_from("<H", body, 1)[0]
        self.uid, _ = struct.unpack_from("<IQ", body, 3 + rl)
        self.keys = Keys(self.recv_type(134))
        self.u = MediaSocket(self.keys, timeout=1)


a, b = Client("GizliAli"), Client("GizliBanu")
for c in (a, b):
    c.u.sendto(struct.pack("<BBHIQ", 0xA7, 1, 0, c.uid, 0), (HOST, RELAY))
    c.u.recvfrom(2048)
    c.send(3, struct.pack("<I", 1))
time.sleep(0.2)
a.send(5, struct.pack("<I", 1) + s("COK-GIZLI-SOHBET-METNI"))
a.send(16, s("GizliBanu") + s("COK-GIZLI-OZEL-MESAJ"))
voice = struct.pack("<BBHI", 0xA7, 3, 0, 0) + struct.pack("<HIB", 1, 960, 1) + b"GIZLI-SES-VERISI" * 8
for _ in range(20):
    a.u.sendto(voice, (HOST, RELAY))
f = Conn()
f.send(214, struct.pack("<I", a.uid) + a.keys.file_token)
f.recv_type(201)
data = b"COK-GIZLI-DOSYA-ICERIGI " * 400
f.send(202, s("k1") + s("gizli-rapor.txt") + struct.pack("<QI", len(data), 1) + s("") + s(""))
f.recv_type(203)
f.send(205, s("k1") + struct.pack("<Q", 0) + data)
f.recv_type(206)
time.sleep(0.5)

failed = 0


def check(ok, what):
    global failed
    print(("  OK   " if ok else "  FAIL") + what)
    failed += 0 if ok else 1


b.u.settimeout(1)
got_voice = False
try:
    for _ in range(40):
        got_voice |= b"GIZLI-SES-VERISI" in b.u.recvfrom(2048)[0]
except (socket.timeout, TimeoutError):
    pass
check(got_voice and len(captured["tcp"]) > 12000 and len(captured["udp"]) > 2000,
      f"traffic went through the relay (TCP {len(captured['tcp'])} B, UDP {len(captured['udp'])} B)")
blob = bytes(captured["tcp"]) + bytes(captured["udp"])
markers = {
    "user name": b"GizliAli", "server name": b"GizliSunucuAdi", "parola": PASS.encode(),
    "sohbet": b"COK-GIZLI-SOHBET", "direct message": b"COK-GIZLI-OZEL", "ses": b"GIZLI-SES",
    "file name": b"gizli-rapor", "file content": b"COK-GIZLI-DOSYA",
    "identity proof": a.proof, "device id": a.device, "file token": a.keys.file_token,
    "media key": a.keys.c2s_key,
}
for name, m in markers.items():
    check(m not in blob, f"not visible in plain text on the wire: {name}")

srv.send_signal(signal.SIGTERM)
srv.wait(timeout=20)
lst.close()
front.close()
print("RESULT:" + ("FAILED" if failed else "PASSED") + f" ({failed} errors)")
sys.exit(1 if failed else 0)
