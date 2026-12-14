"""Server TLS certificate reload: file change, SIGHUP, mismatched/expired/broken file,
the open session is not cut. 127.0.0.1 and temporary keys only.

Use: python3 tests/server_tls_reload.py <telsiz-server> <port> <work_dir>
"""
import datetime
import hashlib
import ipaddress
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID

from sona_client import connect

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST, PASS = "127.0.0.1", "yenileme-4711"
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(WORK)
CONF = os.path.join(WORK, "server.conf")
CRT, KEY = os.path.join(WORK, "tls.crt"), os.path.join(WORK, "tls.key")
LOG = os.path.join(WORK, "server.log")
with open(CONF, "w") as f:
    f.write(f"server_name = Yenileme\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 8\n"
            f"data_dir = {WORK}/data\nchannels = genel\n")

failed = 0


def check(ok, what):
    global failed
    print(("  OK   " if ok else "  FAIL") + what)
    failed += 0 if ok else 1


def new_pair(expired=False):
    """(sertifika PEM, anahtar PEM, SPKI SHA-256 hex)"""
    key = ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc)
    start = now - datetime.timedelta(days=10)
    end = now - datetime.timedelta(days=1) if expired else now + datetime.timedelta(days=30)
    subj = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "sona-yenileme")])
    cert = (x509.CertificateBuilder().subject_name(subj).issuer_name(subj).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(start).not_valid_after(end)
            .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address(HOST))]), False)
            .sign(key, hashes.SHA256()))
    spki = key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    return (cert.public_bytes(serialization.Encoding.PEM),
            key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()),
            hashlib.sha256(spki).hexdigest())


def put(path, data):
    """Atomic replacement (like certbot): temporary file + rename."""
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.chmod(tmp, 0o600)
    os.replace(tmp, path)


def seen_fp():
    """SPKI fingerprint of the certificate the server presents on a new connection."""
    t = connect(HOST, PORT)
    der = t.getpeercert(binary_form=True)
    t.close()
    spki = x509.load_der_x509_certificate(der).public_key().public_bytes(
        serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    return hashlib.sha256(spki).hexdigest()


def wait_fp(want, secs):
    end = time.time() + secs
    while time.time() < end:
        if seen_fp() == want:
            return True
        time.sleep(0.3)
    return False


def log():
    return open(LOG, encoding="utf-8", errors="replace").read()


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


def login(name):
    t = connect(HOST, PORT)
    hello = struct.pack("<H", 5) + s("yenileme")
    t.sendall(struct.pack("<IH", 2 + len(hello), 1) + hello)
    body, buf = frame(t, b"", 100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
    p = s(name) + proof + hashlib.sha256(("cihaz-" + name).encode()).digest()
    t.sendall(struct.pack("<IH", 2 + len(p), 2) + p)
    body, buf = frame(t, buf, 101)
    assert body[0] == 1, "login rejected"
    return t, buf


def chat_roundtrip(t, buf, text):
    t.sendall(struct.pack("<IH", 2 + 4, 3) + struct.pack("<I", 1))   # JoinChannel
    p = struct.pack("<I", 1) + s(text)
    t.sendall(struct.pack("<IH", 2 + len(p), 5) + p)                  # ChatSend
    for _ in range(8):   # other people's messages in the channel arrive too: wait for our own text
        body, buf = frame(t, buf, 106)
        if text.encode() in body:
            return True, buf
    return False, buf


# ---- start: certificate A
r = subprocess.run([BIN, "-c", CONF, "--gen-cert", "--san", HOST], capture_output=True, text=True, timeout=30)
fpA = r.stdout.split("fingerprint (SPKI SHA-256): ")[1].split()[0]
srv = subprocess.Popen([BIN, "-c", CONF], stdout=open(LOG, "w"), stderr=subprocess.STDOUT)
for _ in range(100):
    try:
        socket.create_connection((HOST, PORT), timeout=0.2).close()
        break
    except OSError:
        time.sleep(0.1)

check(seen_fp() == fpA, "at start the server presents certificate A")
sess, sbuf = login("Ayse")
ok, sbuf = chat_roundtrip(sess, sbuf, "once")
check(ok, "the open session works without a certificate change")

# ---- mismatched pair: only the certificate changes, the key stays old -> the old identity continues
certB, keyB, fpB = new_pair()
put(CRT, certB)
time.sleep(7)   # polled every 5 s
check(seen_fp() == fpA, "a new certificate that does not match the key rejected, old identity continues")
check("TLS certificate reload failed" in log(), "mismatch written to the log")

# ---- when the key arrives too the file change is picked up (without SIGHUP)
put(KEY, keyB)
check(wait_fp(fpB, 12), "switched to the new certificate B once the key was written too (file polling)")
check("reloaded (file changed)" in log(), "reload written to the log")
ok, sbuf = chat_roundtrip(sess, sbuf, "sonra")
check(ok, "the session opened before the reload was not cut")
try:
    t2, b2 = login("Banu")
    ok2, b2 = chat_roundtrip(t2, b2, "yeni")
    t2.close()
except Exception as e:   # noqa: BLE001
    ok2 = False
check(ok2, "a new session opens and works after the reload")

# ---- SIGHUP
certC, keyC, fpC = new_pair()
put(KEY, keyC)
put(CRT, certC)
srv.send_signal(signal.SIGHUP)
check(wait_fp(fpC, 3), "switched to certificate C with SIGHUP")
check("(SIGHUP)" in log(), "SIGHUP reload written to the log")

# ---- an expired new certificate is not accepted
certD, keyD, fpD = new_pair(expired=True)
put(KEY, keyD)
put(CRT, certD)
srv.send_signal(signal.SIGHUP)
time.sleep(1.5)
check(seen_fp() == fpC, "expired certificate rejected, old identity continues")
check("has expired" in log(), "expired certificate written to the log")

# ---- broken file
put(KEY, keyC)
put(CRT, b"bozuk icerik")
srv.send_signal(signal.SIGHUP)
time.sleep(1.5)
check(seen_fp() == fpC, "broken certificate file: old identity continues, server did not crash")
try:
    ok, sbuf = chat_roundtrip(sess, sbuf, "hala")
except Exception as e:   # noqa: BLE001
    print("      ", repr(e))
    ok = False
check(ok, "the open session still works after the broken file attempts")

# ---- recovers by itself once fixed
certE, keyE, fpE = new_pair()
put(KEY, keyE)
put(CRT, certE)
check(wait_fp(fpE, 12), "the server recovered by itself when a valid pair arrived")

sess.close()
srv.send_signal(signal.SIGTERM)
srv.wait(timeout=20)
text = log()
check("PRIVATE KEY" not in text and PASS not in text, "no key or password in the log")
check(srv.returncode == 0, f"clean shutdown (exit {srv.returncode})")
print("RESULT:" + ("FAILED" if failed else "PASSED") + f" ({failed} errors)")
sys.exit(1 if failed else 0)
