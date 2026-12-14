"""Server TLS identity and connection acceptance (local only, temporary keys).

Use: python3 tests/server_tls.py <telsiz-server> <port> <work_dir>
"""
import hashlib
import os
import shutil
import signal
import socket
import ssl
import stat
import struct
import subprocess
import sys
import time

from cryptography import x509
from cryptography.hazmat.primitives import serialization

from sona_client import ALPN, connect, context

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST = "127.0.0.1"
PASS = "tlstest"
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(WORK)
CONF = os.path.join(WORK, "server.conf")
CRT, KEY = os.path.join(WORK, "tls.crt"), os.path.join(WORK, "tls.key")
LOG = os.path.join(WORK, "server.log")
with open(CONF, "w") as f:
    f.write(f"server_name = Tls\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 32\n"
            f"data_dir = {WORK}/data\nchannels = genel\n")

failed = 0


def check(ok, what):
    global failed
    print(("  OK   " if ok else "  FAIL") + what)
    failed += 0 if ok else 1


def cli(*args):
    return subprocess.run([BIN, "-c", CONF, *args], capture_output=True, text=True, timeout=30)


def printed_fp(out):
    return out.split("fingerprint (SPKI SHA-256): ")[1].split()[0]


# ---- key lifecycle
r = cli()   # the server must not start without a certificate
check(r.returncode != 0 and "--gen-cert" in r.stdout, "the server does not start without a certificate (no unencrypted mode)")
r = cli("--gen-cert", "--san", HOST)
check(r.returncode == 0, "--gen-cert")
fp = printed_fp(r.stdout)
check(stat.S_IMODE(os.stat(KEY).st_mode) == 0o600, "key file 0600")
key_before = open(KEY, "rb").read()
r = cli("--gen-cert")
check(r.returncode != 0 and open(KEY, "rb").read() == key_before, "--gen-cert does not overwrite an existing key")
crt_before = open(CRT, "rb").read()
r = cli("--renew-cert", "--san", HOST)
check(r.returncode == 0 and printed_fp(r.stdout) == fp and open(CRT, "rb").read() != crt_before
      and open(KEY, "rb").read() == key_before, "--renew-cert keeps the fingerprint and the key")
spki = x509.load_pem_x509_certificate(open(CRT, "rb").read()).public_key().public_bytes(
    serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
check(hashlib.sha256(spki).hexdigest() == fp, "fingerprint = SPKI SHA-256 (independent computation)")

srv = subprocess.Popen([BIN, "-c", CONF], stdout=open(LOG, "w"), stderr=subprocess.STDOUT)
for _ in range(100):
    try:
        socket.create_connection((HOST, PORT), timeout=0.2).close()
        break
    except OSError:
        time.sleep(0.1)


def frame(t, p=b""):
    return struct.pack("<IH", 2 + len(p), t) + p


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


def recv_all(sock, limit=65536):
    data = b""
    try:
        while len(data) < limit:
            d = sock.recv(4096)
            if not d:
                break
            data += d
    except (OSError, ssl.SSLError):
        pass
    return data


def read_frame(sock):
    data = b""
    while len(data) < 6 or len(data) < 4 + struct.unpack_from("<I", data)[0]:
        d = sock.recv(4096)
        if not d:
            raise ConnectionError("closed")
        data += d
    ln, t = struct.unpack_from("<IH", data)
    return t, data[6:4 + ln]


def handshake(ctx, **kw):
    raw = socket.create_connection((HOST, PORT), timeout=5)
    try:
        return ctx.wrap_socket(raw, **kw)
    except BaseException:
        raw.close()
        raise


# ---- valid connection; name verification if the certificate is trusted like a CA
t = connect(HOST, PORT)
check(t.version() == "TLSv1.3" and t.selected_alpn_protocol() == ALPN, "TLS 1.3 + ALPN sona/5")
served = t.getpeercert(binary_form=True)
check(served == x509.load_pem_x509_certificate(open(CRT, "rb").read()).public_bytes(serialization.Encoding.DER),
      "sunulan sertifika diskteki sertifika")
check(t.session is None or not t.session.has_ticket, "no session tickets (0-RTT/resumption off)")
t.close()


def verified(host):
    ctx = ssl.create_default_context(cafile=CRT)
    ctx.set_alpn_protocols([ALPN])
    try:
        handshake(ctx, server_hostname=host).close()
        return True
    except ssl.SSLCertVerificationError:
        return False


check(verified(HOST), "verification passes with the address in the SAN")
check(not verified("10.1.2.3"), "wrong address/name rejected")

# ---- weak/wrong clients
old = context()
old.minimum_version = ssl.TLSVersion.TLSv1_2
old.maximum_version = ssl.TLSVersion.TLSv1_2
try:
    handshake(old).close()
    check(False, "TLS 1.2 reddediliyor")
except (ssl.SSLError, ConnectionError):
    check(True, "TLS 1.2 reddediliyor")


def refused_after_handshake(ctx):
    try:
        t = handshake(ctx)
    except (ssl.SSLError, ConnectionError):
        return True
    try:
        t.sendall(frame(1, struct.pack("<H", 5) + s("x")))
        return recv_all(t) == b""
    except (ssl.SSLError, OSError):
        return True
    finally:
        t.close()


noalpn = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
noalpn.check_hostname = False
noalpn.verify_mode = ssl.CERT_NONE
check(refused_after_handshake(noalpn), "no answer to a client without ALPN")
wrong = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
wrong.check_hostname = False
wrong.verify_mode = ssl.CERT_NONE
wrong.set_alpn_protocols(["http/1.1"])
check(refused_after_handshake(wrong), "wrong ALPN rejected")

# ---- unencrypted (old v4) client: refusal message only, no Challenge
p = socket.create_connection((HOST, PORT), timeout=5)
p.sendall(frame(1, struct.pack("<H", 4) + s("Sona Desktop 2.13")))
data = recv_all(p)
p.close()
ok = len(data) > 7 and struct.unpack_from("<H", data, 4)[0] == 101 and data[6] == 0
check(ok and b"Challenge" not in data and len(data) == 4 + struct.unpack_from("<I", data)[0],
      "old client: a single AuthResult(ok=0) and close")
p = socket.create_connection((HOST, PORT), timeout=5)
p.sendall(b"GET / HTTP/1.1\r\nHost: x\r\n\r\n")
check(recv_all(p) == b"", "non-TLS garbage closes without an answer")
p.close()

# ---- handshakes cut half way (lifecycle; meaningful under ASan)
hello = None
inbio, outbio = ssl.MemoryBIO(), ssl.MemoryBIO()
obj = context().wrap_bio(inbio, outbio)
try:
    obj.do_handshake()
except ssl.SSLWantReadError:
    hello = outbio.read()
for cut in (1, 2, 5, len(hello) // 2, len(hello) - 1, len(hello)):
    p = socket.create_connection((HOST, PORT), timeout=5)
    p.sendall(hello[:cut])
    time.sleep(0.02)
    p.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))   # RST
    p.close()
for _ in range(20):   # dropping right after the handshake, in the middle of Hello
    t = connect(HOST, PORT)
    t.sendall(frame(1, struct.pack("<H", 5) + s("x"))[:7])
    t.close()
time.sleep(0.5)
check(srv.poll() is None, "the server is up after aborted connections")

# ---- pending connection limit and handshake timeout
stalled = []
for _ in range(24):
    p = socket.create_connection((HOST, PORT), timeout=5)
    stalled.append(p)
time.sleep(0.5)


def closed(p):
    p.settimeout(0.05)
    try:
        return p.recv(1) == b""
    except (socket.timeout, TimeoutError):
        return False
    except OSError:
        return True


dropped = sum(closed(p) for p in stalled)
check(dropped == 24 - 16, f"limit of 16 pending per IP (closed {dropped}/24)")
t0 = time.time()
while time.time() - t0 < 14 and not all(closed(p) for p in stalled):
    time.sleep(0.5)
check(all(closed(p) for p in stalled), f"slow handshakes closed by timeout ({time.time() - t0:.1f} s)")
for p in stalled:
    p.close()
t = connect(HOST, PORT)
t.sendall(frame(1, struct.pack("<H", 5) + s("x")))
check(read_frame(t)[0] == 100, "a new client gets the Challenge after the flood")
t.close()

# ---- no secrets in the log
srv.send_signal(signal.SIGTERM)
srv.wait(timeout=20)
log = open(LOG, encoding="utf-8", errors="replace").read()
check(PASS not in log and "PRIVATE KEY" not in log, "no password or key in the log")
check(fp in log, "fingerprint logged at startup")
check(srv.returncode == 0, f"clean shutdown (exit {srv.returncode})")

print("RESULT:" + ("FAILED" if failed else "PASSED") + f" ({failed} errors)")
sys.exit(1 if failed else 0)
