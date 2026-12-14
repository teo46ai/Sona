#!/usr/bin/env python3
"""Presentation conversion end to end test (iteration 15.2 B): real server + LibreOffice + poppler.
Use: server_presentation.py HOST PORT PASSWORD FIXTURE_DIR [activity-id]
Expectation table: file -> ("hazir", min_pages) | ("hata", fragment_of_the_error_text).
16.3 environment variables: SONA_PRES_ONLY="a.pptx,b.pptx" only these; SONA_PRES_EXPECT="a.pptx=hata:memory limit;..."
changes the expectation (e.g. with a low convert_mem_mb); SONA_PRES_CONCURRENT=1 uploads two files at once at the end (order/queue);
SONA_PRES_PING=1 compares event loop latency (Ping/Pong) while heavy_xl converts with idle."""
import hashlib, json, os, struct, sys, time
from sona_client import connect, Keys

HOST, PORT, PASS, FIX = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
ACT = sys.argv[5] if len(sys.argv) > 5 else "deneme"
ok_all = True


def s(x): b = x.encode(); return struct.pack("<H", len(b)) + b
def check(c, m):
    global ok_all
    print(("  OK   " if c else "  FAIL") + m); ok_all &= bool(c)


class R:
    def __init__(self, b): self.b, self.p = b, 0
    def u8(self): v = self.b[self.p]; self.p += 1; return v
    def u64(self): v, = struct.unpack_from("<Q", self.b, self.p); self.p += 8; return v
    def u16(self): v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v
    def str(self): n = self.u16(); v = self.b[self.p:self.p + n].decode(); self.p += n; return v


class Conn:
    def __init__(self): self.t = connect(HOST, PORT); self.buf = b""
    def send(self, t, p=b""): self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)
    def recv(self):
        while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
            d = self.t.recv(1 << 20)
            if not d: raise ConnectionError("closed")
            self.buf += d
        ln, t = struct.unpack_from("<IH", self.buf)
        body = self.buf[6:4 + ln]; self.buf = self.buf[4 + ln:]
        return t, body
    def recv_type(self, want, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            t, b = self.recv()
            if t == want or (isinstance(want, tuple) and t in want): return t, b
        raise TimeoutError(want)


c = Conn()
c.send(1, struct.pack("<H", 5) + s("sunum-test"))
_, body = c.recv_type(100)
proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
c.send(2, s("Sunucu" + str(int(time.time()) % 10000)) + proof + hashlib.sha256(b"sunum-test-cihaz").digest())
_, body = c.recv_type(101)
r = R(body)
assert r.u8() == 1, "login rejected"
r.str(); uid = struct.unpack_from("<I", body, r.p)[0]
r.p += 4; r.u64()
keys = Keys(c.recv_type(134)[1])
c.send(30, s(ACT)); c.recv_type(133)

EXPECT = {
    "s1_text.pptx": ("hazir", 1), "s10_table_image.pptx": ("hazir", 10), "s50_chart.pptx": ("hazir", 50),
    "blank.pptx": ("hazir", 1), "ratio_4x3.pptx": ("hazir", 1), "ratio_9x16.pptx": ("hazir", 1),
    "missing_font.pptx": ("hazir", 1), "big_image.pptx": ("hazir", 1), "macro_external.pptx": ("hazir", 1),
    "corrupt.pptx": ("hata", "bozuk"), "not_a_zip.pptx": ("hata", "biçiminde"), "encrypted.pptx": ("hata", "parola"),
    "evil_traversal.pptx": ("hata", "güvenli olmayan"), "evil_abs.pptx": ("hata", "güvenli olmayan"),
    "evil_backslash.pptx": ("hata", "güvenli olmayan"), "evil_symlink.pptx": ("hata", "güvenli olmayan"),
    "evil_bomb.pptx": ("hata", "çok büyük"), "evil_many.pptx": ("hata", "çok büyük"),
    # 16.3: synthetic decks like the 6.3 MB image heavy presentation that crashed in production (24 / 30 slides, photo-like JPEG)
    "heavy_images.pptx": ("hazir", 24), "heavy_xl.pptx": ("hazir", 30),
}
if os.environ.get("SONA_PRES_ONLY"):
    keep = set(os.environ["SONA_PRES_ONLY"].split(","))
    EXPECT = {k: v for k, v in EXPECT.items() if k in keep}
for item in filter(None, os.environ.get("SONA_PRES_EXPECT", "").split(";")):
    k, v = item.split("=", 1)
    st, arg = v.split(":", 1)
    EXPECT[k] = (st, int(arg) if st == "hazir" else arg)


def upload(name):
    data = open(os.path.join(FIX, name), "rb").read()
    f = Conn(); f.send(214, struct.pack("<I", uid) + keys.file_token); f.recv_type(201)
    tid = "t" + name[:10]
    f.send(202, s(tid) + s(name) + struct.pack("<QI", len(data), 0) + s("#etkinlik") + s("slides"))
    f.recv_type(203)
    for off in range(0, len(data), 200000):
        f.send(205, s(tid) + struct.pack("<Q", off) + data[off:off + 200000])
    _, body = f.recv_type((206, 112), timeout=60)
    rr = R(body)
    try:
        rr.str(); return rr.u64()
    except Exception:
        return None


def wait_docs(ids, limit=300):
    """docId -> last state (until the conversion finishes)."""
    docs, end = {}, time.time() + limit
    while time.time() < end and any(i not in docs or docs[i]["status"] == "donusturuluyor" for i in ids):
        try: _, body = c.recv_type(132, timeout=5)
        except TimeoutError: continue
        r2 = R(body); k = r2.str(); v = r2.str()
        for i in ids:
            if k == "_dosya/%d" % i and v: docs[i] = json.loads(v)
    return docs


for name, (want, extra) in EXPECT.items():
    path = os.path.join(FIX, name)
    if not os.path.exists(path): print(f"  --   {name} missing, skipped"); continue
    try:
        docId = upload(name)
    except TimeoutError:
        check(False, f"{name}: upload did not finish"); continue
    t0 = time.time()
    doc = wait_docs([docId]).get(docId) if docId else None
    dt = time.time() - t0
    if want == "hazir":
        check(doc and doc["status"] == "hazir" and len(doc["pages"]) >= extra,
              f"{name}: ready ({doc and len(doc['pages'])} pages, expected ≥{extra}, {dt:.1f} s)" + ("" if doc and doc["status"] == "hazir" else f" error={doc and doc.get('error')}"))
    else:
        check(doc and doc["status"] == "hata" and extra in doc["error"],
              f"{name}: rejected/error ({doc and doc.get('error')!r}, expected '{extra}', {dt:.1f} s)")
    if docId:
        c.send(38, struct.pack("<Q", docId))   # clean up (our own upload)
        time.sleep(0.2)
if os.environ.get("SONA_PRES_PING") and os.path.exists(os.path.join(FIX, "heavy_xl.pptx")):
    # The server event loop (same thread as media UDP) must not stall during conversion: control channel
    # Ping/Pong round trip when idle and during the heaviest conversion, every 20 ms
    import threading
    pc = Conn()
    pc.send(1, struct.pack("<H", 5) + s("sunum-ping"))
    _, b0 = pc.recv_type(100)
    pc.send(2, s("Ping" + str(int(time.time()) % 10000)) + hashlib.sha256(b0[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
            + hashlib.sha256(b"sunum-ping-cihaz").digest())
    pc.recv_type(101)
    def rtts(n=None, until=None):
        out = []
        while (n is None or len(out) < n) and (until is None or not until.is_set()):
            t0 = time.perf_counter()
            pc.send(12, struct.pack("<Q", int(time.time() * 1000)))
            pc.recv_type(111, timeout=5)
            out.append((time.perf_counter() - t0) * 1000)
            time.sleep(0.02)
        return sorted(out)
    pct = lambda v, q: v[min(len(v) - 1, int(len(v) * q))]
    idle = rtts(150)
    done = threading.Event(); during = []
    th = threading.Thread(target=lambda: during.extend(rtts(until=done))); th.start()
    did = upload("heavy_xl.pptx")
    wait_docs([did], 300)
    done.set(); th.join()
    during.sort()
    print(f"  ping idle: p50 {pct(idle, .5):.2f} p99 {pct(idle, .99):.2f} max {idle[-1]:.2f} ms ({len(idle)}) |"
          f"while converting: p50 {pct(during, .5):.2f} p99 {pct(during, .99):.2f} max {during[-1]:.2f} ms ({len(during)})")
    check(len(during) > 100 and pct(during, .99) <= pct(idle, .99) + 10.0,
          "event loop delay p99 during conversion within idle + 10 ms")
    c.send(38, struct.pack("<Q", did)); time.sleep(0.2)
if os.environ.get("SONA_PRES_CONCURRENT"):
    # Two uploads in a row: the conversion queue processes them in order on one thread, both must finish
    a, b = [n for n in ("s10_table_image.pptx", "heavy_images.pptx") if os.path.exists(os.path.join(FIX, n))][:2] or (None, None)
    if a and b:
        t0 = time.time()
        ids = [upload(a), upload(b)]
        docs = wait_docs(ids, 400)
        st = [docs.get(i, {}).get("status") for i in ids]
        check(st == ["hazir", "hazir"], f"two concurrent uploads: {st} ({time.time() - t0:.1f} s)")
        for i in ids:
            c.send(38, struct.pack("<Q", i)); time.sleep(0.2)
print("ALL PRESENTATION END TO END CHECKS PASSED" if ok_all else "THERE ARE FAILED CHECKS")
sys.exit(0 if ok_all else 1)
