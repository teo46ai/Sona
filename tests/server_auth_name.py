"""First sign-in name (empty user name): with the right password a "name required" code, with a wrong one a plain refusal; no account is created.

127.0.0.1 and a temporary certificate only. Use: python3 tests/server_auth_name.py <telsiz-server> <port> <work_dir>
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

from sona_client import connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST, PASS = "127.0.0.1", "ortak-parola-4711"
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(WORK)
CONF = os.path.join(WORK, "server.conf")
with open(CONF, "w") as f:
    f.write(f"server_name = AdTesti\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 8\n"
            f"data_dir = {WORK}/data\nchannels = genel\n")
ensure_cert(BIN, CONF)
LOG = os.path.join(WORK, "server.log")
srv = subprocess.Popen([BIN, "-c", CONF], stdout=open(LOG, "w"), stderr=subprocess.STDOUT)
for _ in range(100):
    try:
        socket.create_connection((HOST, PORT), timeout=0.2).close()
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


def frame(sock, buf, want, timeout=5):
    sock.settimeout(timeout)
    while True:
        while len(buf) >= 6 and len(buf) >= 4 + struct.unpack_from("<I", buf)[0]:
            ln, t = struct.unpack_from("<IH", buf)
            body, buf = buf[6:4 + ln], buf[4 + ln:]
            if t == want:
                return body, buf
        d = sock.recv(65536)
        if not d:
            raise ConnectionError("closed")
        buf += d


def attempt(name, password=PASS):
    t = connect(HOST, PORT)
    hello = struct.pack("<H", 5) + s("authname")
    t.sendall(struct.pack("<IH", 2 + len(hello), 1) + hello)
    body, buf = frame(t, b"", 100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(password.encode()).digest()).digest()
    dev = hashlib.sha256(("cihaz-" + name).encode()).digest()
    p = s(name) + proof + dev
    t.sendall(struct.pack("<IH", 2 + len(p), 2) + p)
    body, buf = frame(t, buf, 101)
    ok = body[0]
    rl = struct.unpack_from("<H", body, 1)[0]
    reason = body[3:3 + rl].decode()
    off = 3 + rl
    uid, _tok, _port = struct.unpack_from("<IQH", body, off)
    rest = body[off + 14:]
    closed = False
    t.settimeout(3)
    try:
        for _ in range(50):
            d = t.recv(65536)
            if not d:
                closed = True
                break
    except (socket.timeout, TimeoutError, OSError):
        pass
    t.close()
    return ok, reason, uid, rest, closed


ok, reason, uid, rest, closed = attempt("")
check(ok == 0 and reason == "Kullanıcı adı gerekli" and rest == b"\x01", "empty name + correct password: 'name required' code 1")
check(closed, "the connection closes after the name-required reply")

ok, reason, uid, rest, closed = attempt("", "yanlis-parola")
check(ok == 0 and reason == "Sunucu şifresi yanlış" and rest == b"", "empty name + wrong password: plain rejection, no code (no information leak)")

ok, reason, uid, rest, closed = attempt("   ")
check(ok == 0 and rest == b"" and "Geçersiz" in reason, "name of only spaces: invalid name, no code")

ok, reason, uid, rest, closed = attempt("Ayse")
check(ok == 1 and uid == 1, "sign-in with a name works and the account id is 1 (earlier attempts created no account)")

with open(LOG, encoding="utf-8", errors="replace") as f:
    log = f.read()
check(log.count("new account") == 1, "only one new account in the log")

srv.send_signal(signal.SIGTERM)
srv.wait(timeout=20)
print("RESULT:" + ("FAILED" if failed else "PASSED") + f" ({failed} errors)")
sys.exit(1 if failed else 0)
