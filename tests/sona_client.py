"""Common TLS helpers of the server tests (local test servers only).

Behaviour tests do not verify the certificate; identity/fingerprint verification is tested in server_tls.py.
Keys and certificates are generated in a temporary directory during the test, not committed.
"""
import os
import socket
import struct
import ssl
import subprocess

ALPN = "sona/5"


def context():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    ctx.set_alpn_protocols([ALPN])
    # The server closes without sending close_notify: return b"" like plain TCP
    ctx.options |= getattr(ssl, "OP_IGNORE_UNEXPECTED_EOF", 0)
    return ctx


_CTX = context()


def connect(host, port, timeout=5, rcvbuf=None):
    """Socket with the TLS handshake done (instead of create_connection)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        if rcvbuf:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
        s.settimeout(timeout)
        s.connect((host, port))
        return _CTX.wrap_socket(s)
    except BaseException:
        s.close()
        raise


def ensure_cert(binary, conf):
    """If there is no tls.crt/tls.key in the configuration directory, makes the server generate them."""
    d = os.path.dirname(os.path.abspath(conf))
    if not os.path.exists(os.path.join(d, "tls.crt")):
        subprocess.run([binary, "-c", conf, "--gen-cert"], check=True, capture_output=True, timeout=30)


# ---------------------------------------------------------------- v5 media protection
class Keys:
    """MediaKeys (134) body."""

    def __init__(self, body):
        self.conn_id, self.epoch, self.suite = struct.unpack_from("<IBB", body)
        parts, off = [], 6
        for n in (32, 12, 32, 12, 32):
            parts.append(body[off:off + n])
            off += n
        self.c2s_key, self.c2s_iv, self.s2c_key, self.s2c_iv, self.file_token = parts
        assert len(body) == off and self.suite == 1


def _nonce(iv, ctr):
    return bytes(a ^ b for a, b in zip(iv, b"\0\0\0\0" + ctr.to_bytes(8, "big")))


class MediaSocket:
    """Behaves like a UDP socket: sendto seals the inner packet, recvfrom returns the opened inner packet.

    An independent (Python) implementation of common/MediaCrypto.h. .raw for raw wire access.
    """

    def __init__(self, keys, timeout=2):
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
        self.raw = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.raw.settimeout(timeout)
        self.counter = 0
        self.install(keys)

    def install(self, keys):
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
        self.keys = keys
        self.seal_aead = AESGCM(keys.c2s_key)
        self.open_aead = AESGCM(keys.s2c_key)
        self.counter = 0

    def seal(self, inner):
        k = self.keys
        head = bytes([0xA8, k.epoch]) + struct.pack("<I", k.conn_id) + self.counter.to_bytes(6, "little")
        wire = head + self.seal_aead.encrypt(_nonce(k.c2s_iv, self.counter), inner, head)
        self.counter += 1
        return wire

    def open(self, wire):
        k = self.keys
        assert wire[0] == 0xA8 and wire[1] == k.epoch and struct.unpack_from("<I", wire, 2)[0] == k.conn_id
        ctr = int.from_bytes(wire[6:12], "little")
        return self.open_aead.decrypt(_nonce(k.s2c_iv, ctr), wire[12:], wire[:12])

    def sendto(self, inner, addr):
        return self.raw.sendto(self.seal(inner), addr)

    def recvfrom(self, n):
        wire, addr = self.raw.recvfrom(max(n, 2048))
        return self.open(wire), addr

    def __getattr__(self, name):          # settimeout, close, fileno, setsockopt ...
        return getattr(self.raw, name)
