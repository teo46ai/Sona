#!/usr/bin/env python3
"""Sona server smoke test (protocol v2):  python3 tests/server_smoke.py [host] [port] [password]"""
import hashlib, os, socket, struct, sys, time
from sona_client import connect, Keys, MediaSocket

HOST = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 7777
PASS = sys.argv[3] if len(sys.argv) > 3 else "test"
ok_all = True


def s(x): b = x.encode(); return struct.pack("<H", len(b)) + b


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg)
    ok_all &= bool(cond)


class R:
    def __init__(self, b): self.b, self.p = b, 0
    def u8(self): v = self.b[self.p]; self.p += 1; return v
    def u16(self): v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v
    def u32(self): v, = struct.unpack_from("<I", self.b, self.p); self.p += 4; return v
    def u64(self): v, = struct.unpack_from("<Q", self.b, self.p); self.p += 8; return v
    def str(self): n = self.u16(); v = self.b[self.p:self.p + n].decode(); self.p += n; return v
    def chat(self):
        return dict(ch=self.u32(), id=self.u64(), uid=self.u32(), name=self.str(), ts=self.u64(), text=self.str(),
                    to=self.str(), fileId=self.u64(), fileName=self.str(), fileSize=self.u64(), avail=self.u8(),
                    deleted=self.u8())


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = b""

    def send(self, t, p=b""): self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv(self):
        while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
            d = self.t.recv(1 << 20)
            if not d: raise ConnectionError("connection closed")
            self.buf += d
        ln, t = struct.unpack_from("<IH", self.buf)
        body = self.buf[6:4 + ln]; self.buf = self.buf[4 + ln:]
        return t, body

    def recv_type(self, want, timeout=5):
        end = time.time() + timeout
        while time.time() < end:
            t, b = self.recv()
            if t == want or (isinstance(want, tuple) and t in want): return t, b
        raise TimeoutError(want)


class Client(Conn):
    def __init__(self, name, password=PASS, device=None):
        super().__init__()
        self.name = name
        self.device = device or hashlib.sha256(("cihaz-" + name).encode()).digest()
        self.send(1, struct.pack("<H", 5) + s("smoke"))
        _, body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(password.encode()).digest()).digest()
        self.send(2, s(name) + proof + self.device)
        _, body = self.recv_type(101)
        r = R(body)
        self.ok = r.u8() == 1
        self.reason = r.str()
        self.uid, self.token = r.u32(), r.u64()
        if self.ok:
            self.keys = Keys(self.recv_type(134)[1])
            self.u = MediaSocket(self.keys, timeout=2)

    def udp_hello(self):
        self.u.sendto(bytes([0xA7, 1, 0, 0]) + struct.pack("<IQ", self.uid, self.token), (HOST, PORT))
        d, _ = self.u.recvfrom(2048)
        return d[1] == 2

    def file_conn(self):
        f = Conn()
        f.send(214, struct.pack("<I", self.uid) + self.keys.file_token)
        f.recv_type(201)
        return f


print(f"Sunucu: {HOST}:{PORT}")
bad = Client("kotu", "yanlis-sifre")
check(not bad.ok and "yanlış" in bad.reason, f"wrong password rejected ({bad.reason})")

sfx = str(int(time.time()) % 100000)
a = Client("Ali" + sfx); b = Client("Banu" + sfx)
check(a.ok and b.ok, f"two users connected (id {a.uid}, {b.uid})")
dup = Client(("ali" + sfx))
check(not dup.ok, f"same name rejected ({dup.reason})")
check(a.udp_hello() and b.udp_hello(), "UDP Hello -> HelloAck")

a.send(3, struct.pack("<I", 1)); b.send(3, struct.pack("<I", 1)); time.sleep(0.2)
voice = bytes([0xA7, 3, 0, 0]) + struct.pack("<IHIB", 999, 1, 480, 3) + b"OPUSDATA"
a.u.sendto(voice, (HOST, PORT))
d, _ = b.u.recvfrom(2048)
check(struct.unpack_from("<I", d, 4)[0] == a.uid and d.endswith(b"OPUSDATA"), "audio forwarded, forged identity corrected")

# ---- channel messages + paged history
for i in range(8):                                   # rate limit: bucket of 8 messages
    a.send(5, struct.pack("<I", 1) + s(f"mesaj {i} 🎧")); time.sleep(0.02)
last = None
for _ in range(8):
    _, body = b.recv_type(106); last = R(body).chat()
check(last and last["text"].startswith("mesaj 7"), "chat messages published")
a.send(13, struct.pack("<IQ", 1, last["id"] - 5))
_, body = a.recv_type(107)
r = R(body); ch, before, more, n = r.u32(), r.u64(), r.u8(), r.u16()
items = [r.chat() for _ in range(n)]
check(n > 0 and all(x["id"] < last["id"] - 5 for x in items), f"older message page returned ({n} messages, more: {more})")

# ---- private message (fill the rate limit bucket)
time.sleep(1.5)
a.send(16, s(b.name) + s("gizli selam"))
_, body = b.recv_type(106); e = R(body).chat()
check(e["ch"] == 0 and e["to"] == b.name and e["text"] == "gizli selam", "direct message reached the recipient")
_, body = a.recv_type(106)
check(R(body).chat()["text"] == "gizli selam", "direct message echoed to the sender")
b.send(17, s(a.name) + struct.pack("<Q", 0))
_, body = b.recv_type(115); r = R(body); peer = r.str(); r.u64(); r.u8(); n = r.u16()
check(peer == a.name and n >= 1, f"DM history persisted ({n} messages)")
b.send(18)
_, body = b.recv_type(116); r = R(body); n = r.u16(); names = [r.str() for _ in range(1)] if n else []
check(n >= 1 and names[0] == a.name, "DM listesi")

# ---- profil
a.send(19, bytes([0]) + s("preset:7"))
_, body = b.recv_type(105)
check(b"preset:7" in body, "avatar preset published to everyone")
png = bytes.fromhex("89504e470d0a1a0a") + os.urandom(2000)
a.send(20, bytes([1]) + struct.pack("<I", len(png)) + png)
_, body = b.recv_type(105)
check(b"img:" in body, "background image uploaded")
b.send(21, s(a.name) + bytes([1]))
_, body = b.recv_type(117); r = R(body); r.str(); r.u8(); desc = r.str(); ln = r.u32()
check(desc.startswith("img:") and body[r.p:r.p + ln] == png, "profile picture downloaded (identical)")

# ---- file: cut half way, resume, download
fa = a.file_conn()
payload = os.urandom(700_000)
key = "k" + sfx
fa.send(202, s(key) + s("rapor.pdf") + struct.pack("<QI", len(payload), 1) + s("") + s("işte dosya"))
_, body = fa.recv_type(203); r = R(body); r.str(); off = r.u64()
check(off == 0, "upload started")
CH = 256 * 1024
fa.send(205, s(key) + struct.pack("<Q", 0) + payload[:CH])
time.sleep(0.2); fa.t.close()                                  # "pause" (connection dropped)
fb = a.file_conn()
fb.send(202, s(key) + s("rapor.pdf") + struct.pack("<QI", len(payload), 1) + s("") + s("işte dosya"))
_, body = fb.recv_type(203); r = R(body); r.str(); off = r.u64()
check(off == CH, f"upload resumes where it stopped (offset {off})")
while off < len(payload):
    fb.send(205, s(key) + struct.pack("<Q", off) + payload[off:off + CH]); off += CH
_, body = fb.recv_type(206); r = R(body); r.str(); fid = r.u64()
_, body = b.recv_type(106); e = R(body).chat()
check(e["fileId"] == fid and e["fileName"] == "rapor.pdf" and e["avail"] == 1, f"file posted to the chat (#{fid})")

fc = b.file_conn()
fc.send(208, struct.pack("<QQ", fid, 300_000))                # ortadan devam eden indirme
_, body = fc.recv_type(209)
got = b""
while True:
    t, body = fc.recv_type((211, 212))
    if t == 212: break
    got += body[16:]
check(got == payload[300_000:], "download resumed from the middle, content identical")

# ---- mesaj silme (v3)
b.send(24, struct.pack("<I", 1) + s("") + struct.pack("<Q", last["id"]))
_, body = b.recv_type(112)
check("kendi" in R(body).str(), "cannot delete somebody else's message")
a.send(24, struct.pack("<I", 1) + s("") + struct.pack("<Q", last["id"]))
_, body = b.recv_type(121); r = R(body)
check(r.u32() == 1 and r.str() == "" and r.u64() == last["id"] and r.str() == a.name, "delete notification reached everyone")
a.send(13, struct.pack("<IQ", 1, 0))
_, body = a.recv_type(107); r = R(body); r.u32(); r.u64(); r.u8(); n = r.u16()
hist = {x["id"]: x for x in (r.chat() for _ in range(n))}
check(hist.get(last["id"], {}).get("deleted") == 1 and hist[last["id"]]["text"] == "", "marked as deleted in history")
a.send(24, struct.pack("<I", 1) + s("") + struct.pack("<Q", e["id"]))   # message with a file
_, body = b.recv_type(120)
check(struct.unpack_from("<Q", body)[0] == fid, "the file of a deleted message was removed too (FileRemoved)")

# ---- stream: resend from the server with NACK (v3)
a.send(7, struct.pack("<HHBB", 1280, 720, 30, 0)); b.recv_type(108)
b.send(9, struct.pack("<I", a.uid)); time.sleep(0.2)
def vpkt(frame, idx, cnt, flags=0, data=b"X" * 100):
    return bytes([0xA7, 5, 0, 0]) + struct.pack("<I", a.uid) + struct.pack("<IHHBBI", frame, idx, cnt, flags, 0, 1234) + data
for i in range(3):
    a.u.sendto(vpkt(77, i, 3, data=bytes([i]) * 100), (HOST, PORT))
b.u.settimeout(2)
seen = set()
for _ in range(3):
    d, _ = b.u.recvfrom(2048); seen.add(struct.unpack_from("<H", d, 12)[0])
check(seen == {0, 1, 2}, "video fragments forwarded to the viewer")
nack = bytes([0xA7, 8, 0, 0]) + struct.pack("<I", b.uid) + struct.pack("<IIH", a.uid, 77, 1) + struct.pack("<H", 1)
b.u.sendto(nack, (HOST, PORT))
d, _ = b.u.recvfrom(2048)
check(struct.unpack_from("<IH", d, 8) == (77, 1) and d[16] & 4 and d[22:] == bytes([1]) * 100,
      "NACK: the lost fragment was resent from the server cache")
whole = bytes([0xA7, 8, 0, 0]) + struct.pack("<I", b.uid) + struct.pack("<IIH", a.uid, 77, 1) + struct.pack("<H", 0xFFFF)
b.u.sendto(whole, (HOST, PORT))
got = set()
for _ in range(3):
    d, _ = b.u.recvfrom(2048); got.add(struct.unpack_from("<H", d, 12)[0])
check(got == {0, 1, 2}, "NACK: the whole frame was resent")

# ---- room editing: name, color, icon (ChannelMeta broadcast to everyone, persistent)
a.send(27, struct.pack("<I", 1) + s("genel 🎮") + struct.pack("<I", 0x00ff8800) + s("preset:gamepad"))
_, body = b.recv_type(124); r = R(body)
cid, cname, ccol, cicon = r.u32(), r.str(), r.u32(), r.str()
check(cid == 1 and cname == "genel 🎮" and ccol == 0xFFFF8800 and cicon == "preset:gamepad", "room name/colour/icon published")
a.send(27, struct.pack("<I", 1) + s("genel") + struct.pack("<I", 0) + s("bozuk:<script>"))
_, body = a.recv_type(112)
check("simge" in R(body).str(), "invalid room icon rejected")
a.send(27, struct.pack("<I", 1) + s("genel") + struct.pack("<I", 0) + s("emoji:🎧"))
_, body = b.recv_type(124); r = R(body); r.u32(); nm = r.str(); r.u32()
check(nm == "genel" and r.str() == "emoji:🎧", "emoji room icon")
z = Client("Zeki" + sfx)
_, body = z.recv_type(124); r = R(body)
check(r.u32() == 1 and r.str() == "genel" and r.u32() == 0 and r.str() == "emoji:🎧", "a new connection receives the room information")

# ---- read marks
b.send(28, struct.pack("<I", 1) + s("") + struct.pack("<Q", last["id"]))
_, body = a.recv_type(126); r = R(body)
check(r.u32() == 1 and r.str() == "" and r.str() == b.name and r.u64() == last["id"], "room read state published")
b.send(28, struct.pack("<I", 1) + s("") + struct.pack("<Q", last["id"] - 3))   # does not go backwards: there must be no broadcast
a.send(13, struct.pack("<IQ", 1, 0)); a.recv_type(107)
_, body = a.recv_type(125); r = R(body); r.u32(); r.str(); n = r.u16()
rs = {r.str(): r.u64() for _ in range(n)}
check(rs.get(b.name) == last["id"], "read state came with history and did not go back")
b.send(28, struct.pack("<I", 0) + s(a.name) + struct.pack("<Q", e["id"]))
_, body = a.recv_type(126); r = R(body); r.u32(); conv = r.str(); who = r.str(); mid = r.u64()
check(conv == b.name and who == b.name and mid == e["id"], "DM read state reached the other side")

# ---- etkinlikler
import os
DATA = os.environ.get("SMOKE_DATA", "/tmp/smk/data")
pk = os.path.join(DATA, "activities", "deneme")
os.makedirs(os.path.join(pk, "img"), exist_ok=True)
open(os.path.join(pk, "activity.conf"), "w").write("name = Deneme Etkinliği\nicon = emoji:🧪\nmax_players = 2\n")
mainqml = ("import QtQuick\nRectangle { color: 'red' }\n" + "// " + "x" * 300000 + "\n").encode()
open(os.path.join(pk, "main.qml"), "wb").write(mainqml)
open(os.path.join(pk, "img", "a.txt"), "w").write("merhaba")
a.send(29)
_, body = a.recv_type(127); r = R(body); n = r.u16()
cat = {}
for _ in range(n):
    i, nm, ds, ic, ver = r.str(), r.str(), r.str(), r.str(), r.str(); mn, mx = r.u16(), r.u16(); cat[i] = (nm, ic, ver, mx)
check("deneme" in cat and cat["deneme"][0] == "Deneme Etkinliği" and cat["deneme"][3] == 2, "activity catalogue (without server restart)")
a.send(30, s("deneme"))
_, body = b.recv_type(128); r = R(body)
act = r.u8(); aid = r.str(); r.str(); r.str(); ver = r.str(); entry = r.str(); host = r.str()
check(act == 1 and aid == "deneme" and host == a.name and entry == "main.qml", "activity started, announced to everyone")
a.recv_type(133)
b.send(30, s("deneme"))
_, body = b.recv_type(112)
check("aktif" in R(body).str(), "a second activity at the same time rejected")
a.send(37, s("soru") + s('{"no":1}'))
_, body = a.recv_type(132); r = R(body)
check(r.str() == "soru" and r.str() == '{"no":1}' and r.str() == a.name, "shared state spread to the participant")
b.send(31)
_, body = b.recv_type(133); r = R(body); n = r.u16()
snap = {r.str(): r.str() for _ in range(n)}
check(snap.get("soru") == '{"no":1}', "the joiner got the snapshot (state)")
b.send(36, s("cevap") + s("") + s('{"secim":2}'))
_, body = a.recv_type(131); r = R(body)
check(r.str() == b.name and r.str() == "cevap" and r.str() == '{"secim":2}', "instant event reached the host")
z.send(31)
_, body = z.recv_type(112)
check("dolu" in R(body).str(), "player limit (full)")
# file: notice + chunked download + digest
b.send(34, s("deneme"))
_, body = b.recv_type(130); r = R(body); r.str(); mver = r.str(); r.str(); n = r.u16()
files = {}
for _ in range(n): pth = r.str(); sz = r.u32(); files[pth] = (sz, r.str())
check(mver == ver and set(files) == {"activity.conf", "main.qml", "img/a.txt"}, "activity file list")
got = b""
while True:
    b.send(35, s("deneme") + s("main.qml") + struct.pack("<I", len(got)))
    _, body = b.recv_type(129); r = R(body); r.str(); r.str(); off = r.u32(); total = r.u32(); ln = r.u32()
    got += body[r.p:r.p + ln]
    if len(got) >= total: break
check(got == mainqml and hashlib.sha256(got).hexdigest() == files["main.qml"][1], f"activity file downloaded in chunks ({len(got)} B, SHA-256 correct)")
b.send(33)
_, body = b.recv_type(112)
check("bitirebilir" in R(body).str(), "a participant cannot end the activity")
a.send(32)
_, body = b.recv_type(128); r = R(body); r.u8(); r.str(); r.str(); r.str(); r.str(); r.str(); host = r.str()
check(host == b.name, "host role passed on when the host left")
b.send(33)
ended = False
for _ in range(4):
    _, body = a.recv_type(128)
    if R(body).u8() == 0: ended = True; break
check(ended, "the host ended the activity")
# persistent keys ("kalici/") are kept when the activity ends, come back when restarted
a.send(30, s("deneme"))
_, body = a.recv_type(133)
a.send(37, s("kalici/rekor") + s('{"ali":7}')); a.send(37, s("gecici") + s("1"))
a.recv_type(132); a.recv_type(132)
a.send(33)
a.send(30, s("deneme"))
for _ in range(6):
    t, body = a.recv_type((133,))
    break
r = R(body); n = r.u16(); snap = {r.str(): r.str() for _ in range(n)}
check(snap.get("kalici/rekor") == '{"ali":7}' and "gecici" not in snap, "persistent activity data came back after restart")
a.send(37, s("kalici/rekor") + s("")); a.recv_type(132)
a.send(33)
# upload a file to the activity + convert to presentation (if LibreOffice/pdftoppm present) + download + delete
import shutil, json as _json
a.send(30, s("deneme")); a.recv_type(133)
b.send(31); b.recv_type(133)
sample = os.environ.get("SMOKE_PPTX", "/tmp/sunum.pptx")
if os.path.exists(sample) and shutil.which("soffice") and shutil.which("pdftoppm"):
    data = open(sample, "rb").read()
    fa = a.file_conn()
    fa.send(202, s("sunum1") + s("Toplantı Sunumu.pptx") + struct.pack("<QI", len(data), 0) + s("#etkinlik") + s("slides"))
    _, body = fa.recv_type(203)
    for off in range(0, len(data), 200000):
        fa.send(205, s("sunum1") + struct.pack("<Q", off) + data[off:off + 200000])
    _, body = fa.recv_type(206); r = R(body); r.str(); docId = r.u64()
    doc = None
    end = time.time() + 120
    while time.time() < end:
        _, body = b.recv_type(132); r = R(body); k = r.str(); v = r.str()
        if k == "_dosya/%d" % docId and v:
            doc = _json.loads(v)
            if doc["status"] != "donusturuluyor": break
    check(doc and doc["status"] == "hazir" and len(doc["pages"]) >= 1 and doc["width"] == 1920,
          f"presentation converted to pages ({doc and len(doc['pages'])} pages, {doc and doc['width']}x{doc and doc['height']})")
    fb = b.file_conn()
    pg = doc["pages"][0]["id"]
    fb.send(208, struct.pack("<QQ", pg, 0))
    _, body = fb.recv_type(209); r = R(body); r.u64(); total = r.u64(); pname = r.str()
    got = b""
    while True:
        t, body = fb.recv()
        if t == 211: got += body[16:]
        elif t == 212: break
        elif t == 210: break
    check(len(got) == total and got[:2] == b"\xff\xd8", f"sayfa indirildi ({pname}, {len(got)} B)")
    a.send(37, s("_dosya/x") + s('"sahte"'))
    a.send(37, s("c/1/ali") + s("[1]")); a.send(37, s("c/2/ali") + s("[2]")); a.send(37, s("d") + s("1"))
    while True:
        _, body = a.recv_type(132); r = R(body)
        if r.str() == "d": break
    a.send(39, s("c/"))
    gone = set()
    while len(gone) < 2:
        _, body = a.recv_type(132); r = R(body); k = r.str(); v = r.str()
        if not v: gone.add(k)
        if k == "_dosya/x": break
    check(gone == {"c/1/ali", "c/2/ali"}, "state clearing by prefix (server owned _ keys are kept)")
    b.send(38, struct.pack("<Q", docId))
    _, body = b.recv_type(112)
    check("yükleyen" in R(body).str(), "a participant cannot delete somebody else's file")
    a.send(38, struct.pack("<Q", docId))
    while True:
        _, body = a.recv_type(132); r = R(body); k = r.str(); v = r.str()
        if k == "_dosya/%d" % docId: break
    check(v == "" and not os.path.exists(os.path.join(DATA, "activity-files", str(docId))), "activity file deleted (also on the server)")
    fb.send(208, struct.pack("<QQ", pg, 0))
    t, body = fb.recv_type(210)
    check(t == 210, "a deleted page can no longer be downloaded")
else:
    print("  --   presentation conversion test skipped (no soffice/pdftoppm or sample pptx)")
b.send(32); a.send(33)
# Pong also carries the server time (activity clock sync)
a.send(12, struct.pack("<Q", 5))
_, body = a.recv_type(111)
check(len(body) >= 16 and abs(struct.unpack_from("<Q", body, 8)[0] - time.time() * 1000) < 5000, "Pong carries the server time")

# ---- server name and icon (Settings > Servers)
# Since 15.2.1 only the Admin Panel (owner admin session) changes them; a normal user is refused.
# Uploading and downloading name/icon as owner: tests/server_admin.py.
a.send(26, s("Deneme Sunucu") + bytes([1]) + s("preset:3") + struct.pack("<I", 0))
_, body = a.recv_type(112)
check("Admin Panelinden" in R(body).str(), "a normal user cannot change the server name/icon")
y = Client("#sunucu")
check(not y.ok, "a user name starting with # rejected")

# ---- persistent accounts and device binding (v4)
x = Client(a.name, device=os.urandom(32))
check(not x.ok and "kayıtlı" in x.reason, "same name from another device rejected")
a.send(25, struct.pack("<I", 1) + s(""))
_, body = b.recv_type(122); r = R(body)
check(r.u32() == 1 and r.str() == "" and r.u32() == a.uid and r.str() == a.name, "typing notification delivered")
old_uid = a.uid
a2 = Client(a.name)                                  # reconnecting from the same device: the old session drops
check(a2.ok and a2.uid == old_uid, f"the same device reconnected, persistent id kept ({a2.uid})")
a2.send(13, struct.pack("<IQ", 1, 0))
_, body = a2.recv_type(107); r = R(body); r.u32(); r.u64(); r.u8(); n = r.u16()
mine = [x for x in (r.chat() for _ in range(n)) if x["name"] == a.name and not x["deleted"]]
check(mine and all(x["uid"] == a2.uid for x in mine), "old messages are bound to the persistent account id")
a = a2

b.t.close(); time.sleep(0.3)
_, body = a.recv_type(104)
check(struct.unpack_from("<I", body)[0] == b.uid, "leave notification (UserLeft)")

print("\nRESULT:", "ALL TESTS PASSED" if ok_all else "THERE ARE FAILED TESTS")
sys.exit(0 if ok_all else 1)
