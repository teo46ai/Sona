#!/usr/bin/env python3
"""FAKE HTTPS server for link preview tests (127.0.0.1 only). A test certificate is generated on every run (python "cryptography"); no key is kept in the repository.
Connects to no real site. Output: `PORT <n>`, then `CA <base64 DER>`. Every request is logged: GET /__log -> JSON.
Behaviour is chosen by the Host header and path (tests route real platform host names to this server)."""
import base64, datetime, json, os, ssl, struct, sys, tempfile, threading, time, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
FIX = os.path.join(HERE, "fixtures", "linkpreview")
HOSTS = ["mock.test", "*.mock.test", "www.youtube.com", "i.ytimg.com", "store.steampowered.com", "shared.akamai.steamstatic.com",
         "steamcommunity.com", "www.sahibinden.com", "github.com", "tr.wikipedia.org", "open.spotify.com", "uploads.mock.test"]
LOG = []
LOCK = threading.Lock()


def png(w, h, color=(200, 60, 60)):
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(color) * w for _ in range(h))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def png_header_only(w, h):
    """PNG whose header says w×h but whose body is small (image bomb imitation: tries the decode limit)."""
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    row = b"\x00" + b"\x00\x00\x00" * w
    comp = zlib.compressobj()
    data = b"".join(comp.compress(row) for _ in range(h)) + comp.flush()
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", data) + chunk(b"IEND", b"")


OG = ("<!doctype html><html><head><meta charset='utf-8'><title>Yedek Başlık</title>"
      "<meta property='og:title' content='Örnek Sayfa &amp; Başlık'>"
      "<meta property='og:description' content='Açıklama metni'>"
      "<meta property='og:image' content='https://mock.test/img.png'></head><body>x</body></html>")


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "mock"

    def log_message(self, *a): pass

    def send(self, code, body=b"", ctype="text/html; charset=utf-8", extra=None, close=True):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items(): self.send_header(k, v)
        self.send_header("Connection", "close")
        self.end_headers()
        try: self.wfile.write(body)
        except OSError: pass

    def do_GET(self):
        host = (self.headers.get("Host") or "").split(":")[0]
        path = self.path
        with LOCK:
            LOG.append({"host": host, "path": path, "ua": self.headers.get("User-Agent"), "cookie": self.headers.get("Cookie"),
                        "auth": self.headers.get("Authorization"), "enc": self.headers.get("Accept-Encoding")})
        if path == "/__log":
            with LOCK: return self.send(200, json.dumps(LOG).encode(), "application/json")
        if path == "/__reset":
            with LOCK: LOG.clear()
            return self.send(200, b"[]", "application/json")
        # ---- platforms (real host names resolve to the fake server)
        if host == "www.youtube.com" and path.startswith("/oembed"):
            return self.send(200, json.dumps({"title": "Test Videosu", "author_name": "Test Kanalı",
                                              "thumbnail_url": "https://i.ytimg.com/vi/abc/hq.jpg"}).encode(), "application/json")
        if host == "i.ytimg.com": return self.send(200, png(320, 180), "image/png")
        if host == "store.steampowered.com" and path.startswith("/api/appdetails"):
            return self.send(200, json.dumps({"620": {"success": True, "data": {
                "name": "Portal 2", "short_description": "Bulmaca oyunu", "developers": ["Valve"], "is_free": False,
                "header_image": "https://shared.akamai.steamstatic.com/h.jpg",
                "price_overview": {"final_formatted": "₺ 79,00", "discount_percent": 75}}}}).encode(), "application/json")
        if host == "shared.akamai.steamstatic.com": return self.send(200, png(460, 215), "image/png")
        if host == "steamcommunity.com":
            return self.send(200, ("<head><meta property='og:title' content='Atölye Öğesi'><meta property='og:description' content='Mod'>"
                                   "<meta property='og:image' content='https://shared.akamai.steamstatic.com/w.jpg'></head>").encode())
        if host == "www.sahibinden.com": return self.send(403, b"<html>Just a moment...</html>")   # imitation of bot protection
        if host == "github.com": return self.send(200, OG.encode())
        if host == "tr.wikipedia.org":
            return self.send(200, json.dumps({"title": "Ankara", "description": "Türkiye'nin başkenti", "extract": "Ankara, Türkiye'nin başkentidir.",
                                              "thumbnail": {"source": "https://mock.test/img.png"}}).encode(), "application/json")
        # ---- genel senaryolar (mock.test)
        if path == "/ok.html": return self.send(200, OG.encode())
        if path == "/og-huge.html":
            return self.send(200, b"<head><meta property='og:title' content='Dev gorsel'><meta property='og:image' content='https://mock.test/img-huge.png'></head>")
        if path == "/og-garbage.html":
            return self.send(200, b"<head><meta property='og:title' content='Bozuk gorsel'><meta property='og:image' content='https://mock.test/img-garbage.png'></head>")
        if path == "/img.png": return self.send(200, png(800, 450), "image/png")
        if path == "/img-huge.png": return self.send(200, png_header_only(6000, 6000), "image/png")
        if path == "/img-garbage.png": return self.send(200, b"\x89PNG\r\n\x1a\n" + os.urandom(500), "image/png")
        if path == "/img-notimage": return self.send(200, b"<html></html>", "text/html")
        if path == "/redir1": return self.send(302, b"", extra={"Location": "/redir2"})
        if path == "/redir2": return self.send(301, b"", extra={"Location": "/redir3"})
        if path == "/redir3": return self.send(307, b"", extra={"Location": "https://mock.test/ok.html"})
        if path == "/redir4": return self.send(302, b"", extra={"Location": "/redir1"})            # 4 redirects → refused
        if path == "/loop": return self.send(302, b"", extra={"Location": "/loop"})
        if path == "/redir-private": return self.send(302, b"", extra={"Location": "https://127.0.0.1/gizli"})
        if path == "/redir-ip6": return self.send(302, b"", extra={"Location": "https://[::1]/gizli"})
        if path == "/redir-file": return self.send(302, b"", extra={"Location": "file:///etc/passwd"})
        if path == "/redir-userinfo": return self.send(302, b"", extra={"Location": "https://u:p@mock.test/ok.html"})
        if path == "/redir-http": return self.send(302, b"", extra={"Location": "http://mock.test/ok.html"})   # upgraded to https
        if path == "/big":
            body = "<head><meta property='og:title' content='Büyük'></head>".encode() + b"a" * (5 * 1024 * 1024)
            return self.send(200, body)
        if path == "/chunked":
            self.send_response(200); self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Transfer-Encoding", "chunked"); self.send_header("Connection", "close"); self.end_headers()
            for part in (OG[:40], OG[40:90], OG[90:]):
                b = part.encode(); self.wfile.write(b"%x\r\n" % len(b) + b + b"\r\n")
            self.wfile.write(b"0\r\n\r\n"); return
        if path == "/gzip": return self.send(200, zlib.compress(OG.encode()), extra={"Content-Encoding": "gzip"})
        if path == "/nostore.html": return self.send(200, OG.encode(), extra={"Cache-Control": "no-store"})
        if path.startswith("/delay"):   # /delay?ms=300&n=..: delayed response (priority/dedup tests)
            time.sleep(0.4); return self.send(200, OG.encode())
        if path == "/404": return self.send(404, b"yok")
        if path == "/429": return self.send(429, b"yavas", extra={"Retry-After": "60"})
        if path == "/500": return self.send(500, b"hata")
        if path == "/octet": return self.send(200, b"\x00\x01", "application/octet-stream")
        if path == "/slow":
            time.sleep(12); return self.send(200, OG.encode())
        if path == "/hdr-bomb": return self.send(200, OG.encode(), extra={"X-Junk": "a" * 40000})
        if path == "/cl-huge":
            self.send_response(200); self.send_header("Content-Type", "text/html"); self.send_header("Content-Length", str(10 ** 12))
            self.send_header("Connection", "close"); self.end_headers(); self.wfile.write(b"x"); return
        if path == "/xss":
            return self.send(200, ("<head><meta property='og:title' content='&lt;img src=x onerror=alert(1)&gt;'>"
                                   "<meta property='og:image' content='javascript:alert(1)'></head>").encode())
        return self.send(404, b"bilinmiyor")


def load_throwaway_cert(ctx):
    """Generates a short lived self-signed certificate and loads it into the context; the key file is deleted at once. Returns DER."""
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID
    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "sona-linkpreview-test-ca")])
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(minutes=5)).not_valid_after(now + datetime.timedelta(days=1))
            .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
            .add_extension(x509.SubjectAlternativeName([x509.DNSName(h) for h in HOSTS]), critical=False)
            .sign(key, hashes.SHA256()))
    with tempfile.TemporaryDirectory() as d:
        pem = os.path.join(d, "server.pem")
        with open(pem, "wb") as f:
            f.write(cert.public_bytes(serialization.Encoding.PEM))
            f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
        ctx.load_cert_chain(pem)
    return cert.public_bytes(serialization.Encoding.DER)


def main():
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    der = load_throwaway_cert(ctx)
    srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    srv.daemon_threads = True
    print("PORT %d\nCA %s" % (srv.server_address[1], base64.b64encode(der).decode()), flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
