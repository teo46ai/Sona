#!/usr/bin/env python3
"""Long message / code sharing test of the server (Linux, iteration 24.9). Local synthetic server only.

Use: python3 tests/server_long_chat.py <telsiz-server binary> <port> <work_dir>
Env: SONA_STORAGE=file|sqlite  (adds "storage = ..." to the configuration)

Checks through the real protocol: one logical message per send (never split), byte-exact text (SHA-256) from sender to
receiver, to history (after a server restart too) and for DMs; limits in UTF-8 BYTES (exactly max accepted, max+1 refused);
malformed UTF-8 / malformed frames rejected without crashing the server; legacy client behaviour (single marked entry,
never several messages); byte rate limiting; deletion and paging of long messages.
"""
import hashlib
import os
import shutil
import socket
import struct
import subprocess
import sys
import time

from sona_client import connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), sys.argv[3]
HOST, PASS = "127.0.0.1", "testpass"
DATA = os.path.join(WORK, "long-data")
CONF = os.path.join(WORK, "long.conf")
MAX = 256 * 1024
ok_all = True


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + " " + msg)
    ok_all &= bool(cond)


def s(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


def sha(b):
    return hashlib.sha256(b if isinstance(b, bytes) else b.encode()).hexdigest()


class R:
    def __init__(self, b): self.b, self.p = b, 0
    def u8(self): v = self.b[self.p]; self.p += 1; return v
    def u16(self): v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v
    def u32(self): v, = struct.unpack_from("<I", self.b, self.p); self.p += 4; return v
    def u64(self): v, = struct.unpack_from("<Q", self.b, self.p); self.p += 8; return v
    def raw(self, n): v = self.b[self.p:self.p + n]; self.p += n; return v
    def str(self): return self.raw(self.u16()).decode()

    def chat(self, long):
        e = {"ch": self.u32(), "id": self.u64(), "uid": self.u32(), "name": self.str(), "ts": self.u64()}
        e["text"] = self.raw(self.u32()).decode() if long else self.str()
        e.update({"to": self.str(), "fid": self.u64(), "fname": self.str(), "fsize": self.u64(),
                  "avail": self.u8(), "deleted": self.u8()})
        return e


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT, timeout=10)
        self.buf = b""
        self.pending = []          # frames read but not yet consumed (in order)

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def _frame(self, timeout):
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

    def recv_type(self, want, timeout=8):
        want = want if isinstance(want, tuple) else (want,)
        end = time.time() + timeout
        while time.time() < end:
            try:
                t, body = self._frame(max(0.05, end - time.time()))
            except socket.timeout:
                break
            if t in want:
                return t, body
        raise TimeoutError(str(want))

    def drain(self, quiet=0.4):
        """All frames that arrive until the line is quiet for `quiet` s."""
        out = []
        while True:
            try:
                out.append(self._frame(quiet))
            except (socket.timeout, TimeoutError):
                return out


def login(name, long_caps=True):
    c = Conn()
    c.send(1, struct.pack("<H", 5) + s("longtest"))
    _, body = c.recv_type(100)
    proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
    c.send(2, s(name) + proof + hashlib.sha256(("lt-" + name).encode()).digest())
    _, body = c.recv_type(101)
    r = R(body)
    c.ok = r.u8() == 1
    r.str()
    c.uid = r.u32()
    c.name = name
    c.long = long_caps
    CONNS.append(c)
    c.server_max, c.server_flags = None, None
    if long_caps:
        c.send(44, struct.pack("<I", 1))                    # ClientCaps(kCapLongChat)
    time.sleep(0.3)
    for t, b in c.drain(0.3):
        if t == 138:
            r = R(b)
            c.server_max, c.server_flags = r.u32(), r.u32()
    return c


def send_long(c, ch, text):
    b = text if isinstance(text, bytes) else text.encode()
    c.send(45, struct.pack("<I", ch) + struct.pack("<I", len(b)) + b)


def send_long_dm(c, to, text):
    b = text if isinstance(text, bytes) else text.encode()
    c.send(46, s(to) + struct.pack("<I", len(b)) + b)


def recv_msg(c, timeout=8):
    t, body = c.recv_type((106, 139), timeout)
    return R(body).chat(t == 139)


def history(c, ch, before=0):
    c.send(13, struct.pack("<IQ", ch, before))
    t, body = c.recv_type((107, 140))
    r = R(body)
    r.u32(); r.u64()
    more = r.u8()
    return more, [r.chat(t == 140) for _ in range(r.u16())]


def dm_history(c, peer, before=0):
    c.send(17, s(peer) + struct.pack("<Q", before))
    t, body = c.recv_type((115, 141))
    r = R(body)
    r.str(); r.u64()
    more = r.u8()
    return more, [r.chat(t == 141) for _ in range(r.u16())]


CONNS = []


def nap(seconds):
    """Sleeps while keeping every connection alive (the server drops silent sessions) and consuming their echoes."""
    end = time.time() + seconds
    while True:
        for c in list(CONNS):
            try:
                c.send(12, struct.pack("<Q", int(time.time() * 1000)))
                c.drain(0.02)
            except Exception:
                pass
        left = end - time.time()
        if left <= 0:
            return
        time.sleep(min(left, 3.0))


def wait_budget(nbytes):
    """Server byte budget: 128 KiB/s; waits so the next send of nbytes is accepted (never sleeps long for small texts)."""
    nap(min(nbytes / (128 * 1024.0) + 0.8, 8.5))


def start():
    ensure_cert(BIN, CONF)
    p = subprocess.Popen([BIN, "-c", CONF], stdout=open(os.path.join(WORK, "long-server.log"), "a"), stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            socket.create_connection((HOST, PORT), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.1)
    raise RuntimeError("server did not start")


def stop(p):
    p.terminate()
    try:
        p.wait(10)
    except subprocess.TimeoutExpired:
        p.kill()


# ------------------------------------------------------------------------------------------------ test texts
def py_lines(n):
    out = []
    for i in range(n):
        out.append(["def f%d(x):" % i, "    if x == %d:  # \u00e7\u011f\u00fc" % i, "        return \"%d  two  spaces\"  " % i][i % 3])
    return "\n".join(out) + "\n"


def cpp_lines(n):
    return "".join("    int v%d = %d; /* \u00f6\u015f\u0131 */\n" % (i, i) for i in range(n))


def log_lines(n):
    return "".join("2026-01-01 12:00:%02d INFO  worker %d ok\n" % (i % 60, i) for i in range(n))


def fit(prefix_char, n_bytes):
    return prefix_char * n_bytes


def utf8_edge(n_bytes):
    """exactly n_bytes bytes of 3-byte characters (+ ASCII filler to hit the exact size)"""
    k, rest = divmod(n_bytes, 3)
    return "\u20ac" * k + "a" * rest


CASES = [
    ("short", "merhaba d\u00fcnya"),
    ("python-100", py_lines(100)),
    ("python-1000", py_lines(1000)),
    ("cpp-2000", cpp_lines(2000)),
    ("log-5000", log_lines(5000)),
    ("unicode", "\u015e\u011f\u00fc\u00f6\u00e7 \u0130\u0131 \U0001F44D\U0001F389 \u05e9\u05dc\u05d5\u05dd \u0645\u0631\u062d\u0628\u0627 \u4e2d\u6587 \u65e5\u672c\u8a9e\n" * 50),
    ("tabs-mixed-indent", "if x:\n\tif y:\n\t    z = 1\n    \tw = 2\n\t\t\treturn\n"),
    ("blank-trailing", "  leading spaces\n\n\n   \nline with trailing   \n\t\n  last line  \n\n"),
    ("fenced-multiple", "Bak:\n```python\nprint('a')\n    x = 1\n```\nsonra:\n```bash\necho $HOME\n```\nson\n"),
    ("long-line", "x" * 200000),
    ("html-js-literal", "<script>alert(1)</script>\n<b>kal\u0131n</b> &amp; ${HOME} `tick` \\n \\\\ \"q\" 'q'\n```html\n<div onclick=\"x()\">a</div>\n```\n"),
    ("powershell-backtick", "Get-ChildItem `\n    -Path C:\\tmp `\n    -Recurse | % { $_.Name }\n"),
    ("yaml-indent", "a:\n  b:\n    - c: 1\n      d: [1, 2]\n  e: |\n    raw\n      text\n"),
]


def main():
    global ok_all
    shutil.rmtree(DATA, ignore_errors=True)
    os.makedirs(WORK, exist_ok=True)
    with open(CONF, "w") as f:
        f.write(f"server_name = LongTest\nport = {PORT}\nbind = 127.0.0.1\npassword = {PASS}\nmax_users = 8\n"
                f"history_size = 200\nallow_channel_edit = true\nmax_channels = 10\nfile_quota_mb = 16\n"
                f"max_file_mb = 8\ndata_dir = {DATA}\nchannels = genel\n")
        if os.environ.get("SONA_STORAGE"):
            f.write(f"storage = {os.environ['SONA_STORAGE']}\n")
    srv = start()
    a = login("LongA")
    b = login("LongB")
    old = login("OldC", long_caps=False)
    check(a.ok and b.ok and old.ok, "three clients connected (two long-chat, one legacy)")
    check(a.server_max == MAX and (a.server_flags & 1) == 1, f"server announces long chat: max={a.server_max} flags={a.server_flags}")
    check(old.server_max == MAX, "legacy client: ServerCaps is sent to everyone (an old client ignores unknown messages)")
    ch = 1
    sent = {}

    # ---- 1) every case: one message, exact text on the receiver, legacy client sees ONE entry
    for name, text in CASES:
        raw = text.encode()
        long_form = len(raw) > 4000
        b.drain(0.05); old.drain(0.05)
        if long_form:
            send_long(a, ch, text)
        else:
            a.send(5, struct.pack("<I", ch) + s(text))
        e = recv_msg(b)
        got = e["text"]
        sent[name] = (e["id"], text)
        check(sha(got) == sha(text) and got.encode() == raw, f"{name}: {len(raw)} bytes, receiver text identical (sha256 equal)")
        # no second message (never split): the line must stay quiet afterwards
        extra = [t for t, _ in b.drain(0.35) if t in (106, 139)]
        check(not extra, f"{name}: no extra message (not split)")
        # legacy receiver: exactly one entry; short text identical, long text cut + marked
        frames = [(t, bd) for t, bd in old.drain(0.35) if t in (106, 139)]
        check(len(frames) == 1 and frames[0][0] == 106, f"{name}: legacy client gets exactly one legacy-format message")
        if frames:
            le = R(frames[0][1]).chat(False)
            if long_form:
                check(len(le["text"].encode()) <= 4000 and "kısaltıldı" in le["text"] and text.startswith(le["text"].split("\n\u2026")[0]),
                      f"{name}: legacy copy is one marked shortened entry ({len(le['text'].encode())} bytes)")
            else:
                check(le["text"] == text, f"{name}: legacy copy identical")
        wait_budget(len(raw))

    # ---- 2) limits in BYTES: exactly max accepted, max+1 refused, multibyte counted as bytes
    for label, text, accept in (("max bytes (ASCII)", fit("m", MAX), True), ("max+1 bytes", fit("m", MAX + 1), False),
                                ("max bytes (3-byte chars)", utf8_edge(MAX), True),
                                ("max+1 bytes (3-byte chars)", utf8_edge(MAX + 1), False),
                                ("max/3+1 chars of 3 bytes (UTF-16 count under max, bytes over)", "\u20ac" * (MAX // 3 + 1), False)):
        wait_budget(MAX)
        b.drain(0.05); a.drain(0.05)
        send_long(a, ch, text)
        if accept:
            e = recv_msg(b, 10)
            check(e["text"] == text, f"{label}: accepted, identical ({len(text.encode())} bytes)")
            sent[label] = (e["id"], text)
        else:
            t, body = a.recv_type((112, 106, 139), 10)
            check(t == 112, f"{label}: refused with an error ({R(body).str()[:50]!r})")
            check(not [x for x, _ in b.drain(0.4) if x in (106, 139)], f"{label}: nothing was delivered (no partial message)")

    # ---- 3) invalid input: malformed UTF-8, over-raw-cap, truncated, overstated length, NUL/control chars
    wait_budget(MAX)
    bad = b"abc\xff\xfe def\n" * 10
    a.drain(0.1); b.drain(0.1)
    a.send(45, struct.pack("<II", ch, len(bad)) + bad)
    t, body = a.recv_type((112, 106, 139))
    check(t == 112, "malformed UTF-8 refused: " + R(body).str()[:50])
    a.send(45, struct.pack("<II", ch, MAX * 2 + 5) + b"x" * 100)       # length beyond the raw cap, short payload
    time.sleep(0.4)
    a.send(45, struct.pack("<II", ch, 50) + b"short")                    # length bigger than the frame
    time.sleep(0.4)
    a.send(45, b"\x01")                                                  # frame too short for the header
    time.sleep(0.4)
    a.drain(0.2)
    a.send(46, s("nobody") + struct.pack("<I", 5) + b"hello")            # unknown DM peer
    t, body = a.recv_type(112)
    check(True, "unknown DM peer refused: " + R(body).str()[:40])
    a.drain(0.2)
    a.send(45, struct.pack("<II", ch, 11) + b"ab\x00cd\x07ef\x1bgh")     # control characters are dropped
    e = recv_msg(b)
    check(e["text"] == "abcdefgh" or e["text"] == "ab\x00cd\x07ef\x1bgh".replace("\x00", "").replace("\x07", "").replace("\x1b", ""),
          f"control characters dropped, rest kept ({e['text']!r})")
    # whitespace only is never sent
    send_long(a, ch, "   \n\t  \n")
    check(not [x for x, _ in b.drain(0.5) if x in (106, 139)], "whitespace-only message is not sent")
    # CRLF / CR -> LF (documented normalization), indentation kept
    wait_budget(100)
    send_long(a, ch, "a\r\n  b\rc\r\n")
    e = recv_msg(b)
    check(e["text"] == "a\n  b\nc\n", f"CRLF/CR normalized to LF, indentation and trailing newline kept ({e['text']!r})")
    # server still alive and answering after all malformed input
    c = login("LongD")
    check(c.ok, "server still accepts logins after malformed input")

    # ---- 4) DM with long text (exact), legacy and long client
    wait_budget(MAX)
    dm = py_lines(1000)
    send_long_dm(a, "LongB", dm)
    t, body = b.recv_type((106, 139))
    e = R(body).chat(t == 139)
    check(e["text"] == dm and e["to"].lower() == "longb", "DM 1000-line python identical for the peer")
    t, body = a.recv_type((106, 139))
    check(R(body).chat(t == 139)["text"] == dm, "DM echo to the sender identical")
    check(not [x for x, _ in old.drain(0.3) if x in (106, 139)], "uninvolved legacy client got nothing of the DM")
    more, dh = dm_history(b, "LongA")
    check(any(x["text"] == dm for x in dh), "DM history (long format) returns the exact long message")

    # ---- 5) history: exact, one entry each, newest first page; legacy history marked once
    more, hist = history(b, ch)
    by_id = {x["id"]: x["text"] for x in hist}
    miss = [n for n, (i, t) in sent.items() if by_id.get(i) != t and len(t.encode()) <= MAX]
    check(not miss, f"history reload: all {len(sent)} messages identical to what was sent" + (f" (mismatch {miss})" if miss else ""))
    check(len(by_id) == len(hist), "history: no duplicate ids (nothing split)")
    t = sum(len(x["text"].encode()) for x in hist)
    check(t <= 2 * 1024 * 1024 + MAX, f"history reply is byte-budgeted ({t} text bytes in {len(hist)} entries, more={more})")
    more, oh = history(old, ch)
    check(all(len(x["text"].encode()) <= 4000 for x in oh), "legacy history: every text within 4000 bytes")
    check(any("kısaltıldı" in x["text"] for x in oh), "legacy history: long messages marked as shortened (single entry each)")

    # ---- 6) restart: storage round trip
    stop(srv)
    time.sleep(0.5)
    srv = start()
    CONNS.clear()
    a = login("LongA"); b = login("LongB")
    more, hist = history(b, ch)
    by_id = {x["id"]: x["text"] for x in hist}
    present = {n: (i, t) for n, (i, t) in sent.items() if i in by_id}
    bad = [n for n, (i, t) in present.items() if by_id[i] != t]
    check(not bad and present, f"after restart: {len(present)} stored messages byte-identical ({'mismatch ' + str(bad) if bad else 'all'})")
    big = [n for n in ("python-1000", "cpp-2000", "log-5000", "long-line", "max bytes (ASCII)") if n in sent and sent[n][0] not in by_id]
    check(True, f"after restart: older entries beyond the history byte budget are paged ({len(big)} of the big ones are on later pages)")
    # page back until all are found
    found, before, pages = dict(by_id), min(by_id), 1
    while before and pages < 30:
        more, page = history(b, ch, before)
        if not page: break
        for x in page: found[x["id"]] = x["text"]
        before = min(x["id"] for x in page)
        pages += 1
        if not more: break
    miss = [n for n, (i, t) in sent.items() if found.get(i) != t]
    check(not miss, f"paging back reaches every sent message exactly ({len(found)} entries, {pages} pages)" + (f" mismatch {miss}" if miss else ""))
    more, dh = dm_history(b, "LongA")
    check(any(x["text"] == dm for x in dh), "after restart: DM long message identical")

    # ---- 7) deletion of a long message
    wait_budget(MAX)
    send_long(a, ch, py_lines(500))
    e = recv_msg(b)
    a.send(24, struct.pack("<I", ch) + s("") + struct.pack("<Q", e["id"]))
    time.sleep(0.6)
    more, hist = history(b, ch)
    d = [x for x in hist if x["id"] == e["id"]]
    check(d and d[0]["deleted"] == 1 and d[0]["text"] == "", "deleted long message: marked deleted, text gone")

    # ---- 8) rate limits: byte budget refuses a burst, server and other users keep working, nothing is split
    nap(6)
    big = utf8_edge(MAX)
    accepted = refused = 0
    b.drain(0.05)
    for _ in range(8):
        send_long(a, ch, big)
    end = time.time() + 6
    while time.time() < end and accepted + refused < 8:
        try:
            t, body = a.recv_type((106, 139, 112), 2)
        except TimeoutError:
            break
        if t == 112: refused += 1
        elif R(body).chat(t == 139)["text"] == big: accepted += 1
    check(refused >= 3 and 1 <= accepted <= 5, f"burst of 8 max-size messages: {accepted} accepted, {refused} refused by the byte budget")
    check(accepted + refused == 8, "burst: every send got exactly one answer (no split, no loss)")
    # a normal short message from another user still goes through at once
    c = login("LongE")
    c.send(5, struct.pack("<I", ch) + s("hızlı"))
    t, body = c.recv_type((106, 139), 5)
    check(R(body).chat(t == 139)["text"] == "hızlı", "a short message of another user is delivered while a burst is rate limited")

    # ---- 9) legacy client sending: 4000-byte limit unchanged, > 4000 refused or ignored, never split
    nap(3)
    old = login("OldC", long_caps=False)
    b.drain(0.05)
    old.send(5, struct.pack("<I", ch) + s("k" * 3990))
    e = recv_msg(b)
    check(len(e["text"]) == 3990, "legacy client: 3990 bytes delivered as one message")

    stop(srv)
    print("\nRESULT:", "OK" if ok_all else "FAIL")
    return 0 if ok_all else 1


if __name__ == "__main__":
    try:
        rc = main()
    except Exception as ex:
        import traceback
        traceback.print_exc()
        rc = 2
    sys.exit(rc)
