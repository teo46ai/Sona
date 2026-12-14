"""Client TLS rules: fingerprint, expiry, name, version, ALPN, no fallback to plaintext.

127.0.0.1 only and temporary keys generated on every run.
Use: python secure_socket_test.py <secure_socket_probe>
"""
import datetime
import hashlib
import ipaddress
import os
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

PROBE = sys.argv[1]
TMP = tempfile.mkdtemp(prefix="sona-tls-")
failed = 0


def make_cert(name, key=None, expired=False):
    key = key or ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc)
    start, end = now - datetime.timedelta(days=10), now + datetime.timedelta(days=30)
    if expired:
        end = now - datetime.timedelta(days=1)
    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "sona-server")])
    cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(start).not_valid_after(end)
            .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address("127.0.0.1"))]), False)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), False)
            .sign(key, hashes.SHA256()))
    crt, pem = os.path.join(TMP, name + ".crt"), os.path.join(TMP, name + ".key")
    with open(crt, "wb") as f:
        f.write(cert.public_bytes(serialization.Encoding.PEM))
    with open(pem, "wb") as f:
        f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                  serialization.NoEncryption()))
    spki = key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    return crt, pem, hashlib.sha256(spki).hexdigest(), key


class Server:
    """Accumulates the plain data received on every connection."""

    def __init__(self, cert=None, alpn="sona/5", tls12=False):
        self.got = b""
        self.ctx = None
        if cert:
            self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            self.ctx.load_cert_chain(cert[0], cert[1])
            if tls12:
                self.ctx.maximum_version = ssl.TLSVersion.TLSv1_2
            if alpn:
                self.ctx.set_alpn_protocols([alpn])
        self.s = socket.socket()
        self.s.bind(("127.0.0.1", 0))
        self.s.listen(8)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            c.settimeout(5)
            try:
                if self.ctx:
                    c = self.ctx.wrap_socket(c, server_side=True)
                while True:
                    d = c.recv(4096)
                    if not d:
                        break
                    self.got += d
                    if not self.ctx and self.got[:1] == b"":
                        break   # old (unencrypted) server: does not understand the TLS greeting, closes
            except (OSError, ssl.SSLError):
                pass
            finally:
                c.close()


def make_ca(name):
    key = ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc)
    subj = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "sona-test-ca")])
    cert = (x509.CertificateBuilder().subject_name(subj).issuer_name(subj).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(now - datetime.timedelta(days=10))
            .not_valid_after(now + datetime.timedelta(days=30))
            .add_extension(x509.BasicConstraints(ca=True, path_length=None), True)
            .add_extension(x509.KeyUsage(False, False, False, False, False, True, True, False, False), True)
            .sign(key, hashes.SHA256()))
    path = os.path.join(TMP, name + ".pem")
    with open(path, "wb") as f:
        f.write(cert.public_bytes(serialization.Encoding.PEM))
    return path, cert, key


def make_leaf(ca, name, dns=(), ips=(), expired=False, key=None):
    """Server certificate signed by a CA (chain: leaf -> CA)."""
    key = key or ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc)
    end = now - datetime.timedelta(days=1) if expired else now + datetime.timedelta(days=30)
    sans = [x509.DNSName(d) for d in dns] + [x509.IPAddress(ipaddress.ip_address(i)) for i in ips]
    cert = (x509.CertificateBuilder().subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)]))
            .issuer_name(ca[1].subject).public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(days=10)).not_valid_after(end)
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), True)
            .add_extension(x509.SubjectAlternativeName(sans), False)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), False)
            .sign(ca[2], hashes.SHA256()))
    crt, pem = os.path.join(TMP, name + ".crt"), os.path.join(TMP, name + ".key")
    with open(crt, "wb") as f:
        f.write(cert.public_bytes(serialization.Encoding.PEM))
    with open(pem, "wb") as f:
        f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                  serialization.NoEncryption()))
    spki = key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    return crt, pem, hashlib.sha256(spki).hexdigest(), key


def probe(srv, pin, name="127.0.0.1", mode="secure", ca=None):
    r = subprocess.run([PROBE, str(srv.port), pin or "-", name, mode] + ([ca] if ca else []),
                       capture_output=True, timeout=20)
    time.sleep(0.2)
    return r.returncode, r.stdout.decode("utf-8", "replace").strip()


def check(ok, what, detail=""):
    global failed
    print(("  OK   " if ok else "  FAIL") + what + ("" if ok else f"  [{detail}]"))
    failed += 0 if ok else 1


def expect_ready(srv, what, **kw):
    code, out = probe(srv, **kw)
    check(code == 0 and out.startswith("READY") and srv.got == b"PROBE", what, out)


def expect_refused(srv, what, **kw):
    code, out = probe(srv, **kw)
    # no application data must reach a refused server
    check(code != 0 and not out.startswith("READY") and b"PROBE" not in srv.got, what, out)
    return out


good = make_cert("good")
other = make_cert("other")
expired = make_cert("expired", expired=True)

expect_ready(Server(good), "correct fingerprint: connects", pin=good[2])
out = expect_refused(Server(good), "wrong fingerprint: rejected", pin=other[2])
check("kimliği değişti" in out, "mismatch gives the server-identity-changed warning", out)
expect_refused(Server(good), "no fingerprint + self-signed: rejected (no TOFU)", pin=None)
expect_refused(Server(expired), "expired certificate: rejected even if the fingerprint matches", pin=expired[2])
renewed = make_cert("renewed", key=good[3])
expect_ready(Server(renewed), "certificate renewed with the same key: connects with the same fingerprint", pin=good[2])
expect_ready(Server(good), "name mismatch accepted when the fingerprint matches", pin=good[2], name="ornek.invalid")
expect_refused(Server(good, tls12=True), "TLS 1.2 server: rejected", pin=good[2])
expect_refused(Server(good, alpn=None), "server without ALPN: rejected", pin=good[2])
expect_refused(Server(good, alpn="http/1.1"), "wrong ALPN: rejected", pin=good[2])

plain = Server()
expect_refused(plain, "unencrypted server: no automatic downgrade", pin=good[2])
check(b"PROBE" not in plain.got and plain.got[:1] == b"\x16", "only a TLS hello went to the unencrypted server",
      plain.got[:8].hex())
expect_ready(Server(), "explicitly chosen legacy mode: connects unencrypted", pin=None, mode="legacy")

# ---------------------------------------------------------------- CA certificate (temporary test CA)
ca = make_ca("testca")
ca_pem = ca[0]
expect_ready_mode = lambda srv, what, mode, **kw: (
    lambda r: check(r[0] == 0 and r[1] == "READY " + mode and srv.got == b"PROBE", what, r[1]))(probe(srv, **kw))
dns_leaf = make_leaf(ca, "sona-dns", dns=["sona.test"])
ip_leaf = make_leaf(ca, "sona-ip", ips=["127.0.0.1"])
expect_ready_mode(Server(dns_leaf), "CA certificate + domain name: connects without a fingerprint", "ca",
                  pin=None, name="sona.test", ca=ca_pem)
expect_ready_mode(Server(ip_leaf), "CA certificate + IP SAN: connects without a fingerprint", "ca",
                  pin=None, name="127.0.0.1", ca=ca_pem)
expect_ready_mode(Server(dns_leaf), "CA certificate + correct fingerprint: connects", "ca",
                  pin=dns_leaf[2], name="sona.test", ca=ca_pem)
out = expect_refused(Server(dns_leaf), "CA certificate but wrong name: rejected", pin=None, name="baska.test", ca=ca_pem)
check("[pin-missing]" in out, "problem 'pin-missing' for a wrong name", out)
expect_refused(Server(make_leaf(ca, "sona-old", dns=["sona.test"], expired=True)),
               "CA issued but expired certificate: rejected", pin=None, name="sona.test", ca=ca_pem)
out = expect_refused(Server(dns_leaf), "untrusted CA: rejected (no TOFU)", pin=None, name="sona.test")
check("[pin-missing]" in out and "Gelişmiş" in out, "untrusted CA: fingerprint guidance", out)
out = expect_refused(Server(dns_leaf), "CA valid but the stored fingerprint is old: rejected", pin=other[2],
                     name="sona.test", ca=ca_pem)
check("[pin-stale]" in out, "the pin-stale problem is reported (the user decides explicitly)", out)
out = expect_refused(Server(good), "self-signed + wrong fingerprint: 'identity changed', NOT pin-stale", pin=other[2])
check("[]" in out and "kimliği değişti" in out, "a self-signed mismatch does not count as pin-stale", out)
expect_ready_mode(Server(good), "self-signed + correct fingerprint: mode 'pin'", "pin", pin=good[2])

print("RESULT:" + ("FAILED" if failed else "PASSED") + f" ({failed} errors)")
sys.exit(1 if failed else 0)
