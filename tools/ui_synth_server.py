#!/usr/bin/env python3
"""
Interface load server (development/benchmark, NOT the real server) — protocol v4 subset.

  python tools/ui_synth_server.py --port 17790 --history 10000 --users 200 --channels 50

TCP control connection only (no UDP/media). Loads the client's interface layer with synthetic data:
- ServerState: N rooms, M online users (a third in voice rooms), optional broadcaster
- ChatHistory: --history messages in one page to room 1 (u16 limit: 65535); 20 each to the others
- --flood R: after --at seconds, for --dur seconds, R messages per second to room 1
- --churn R: in the same window R user state changes per second (mute/deafen; UserUpdate)
- --typing R: R "typing" notices per second (TypingInfo)
- --img-avatars: users with picture avatars ("img:<rev>"); answers RequestProfileImage with a 64x64 PNG
- --avatar-change R: the avatar revision of R users changes per second (profile picture change)
- --links K: every Kth message carries a YouTube link (id: synth + 6 digit message no; preview cache tests)
The shared limits of the real server (common/Protocol.h) are kept: frame ≤ 4 MiB, name ≤ 32 bytes.
"""
import argparse, asyncio, hashlib, os, random, struct, time, zlib

MSG = dict(Hello=1, Auth=2, JoinChannel=3, LeaveChannel=4, ChatSend=5, SetState=6, Ping=12, RequestHistory=13,
           RequestProfileImage=21, Typing=25, MarkRead=28,
           Challenge=100, AuthResult=101, ServerState=102, UserJoined=103, UserLeft=104, UserUpdate=105,
           ChatMessage=106, ChatHistory=107, StreamStarted=108, Pong=111, ProfileImage=117, TypingInfo=122)
F_MUTED, F_DEAF, F_STREAM = 1, 2, 4
MAX_FRAME = 4 << 20

WORDS = ("selam akşam oyun var mı ekran paylaşıyorum şimdi harika bağlantı bakalım tamam olur yarın toplantı "
         "sunucu ses görüntü kalite gecikme düşük yüksek güncelleme sürüm test deneme mesaj dosya resim").split()


def s(x):
    b = x.encode()[:0xFFFF]
    return struct.pack("<H", len(b)) + b


class R:
    def __init__(self, b): self.b, self.p = b, 0
    def u8(self): v = self.b[self.p]; self.p += 1; return v
    def u16(self): v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v
    def u32(self): v, = struct.unpack_from("<I", self.b, self.p); self.p += 4; return v
    def u64(self): v, = struct.unpack_from("<Q", self.b, self.p); self.p += 8; return v
    def raw(self, n): v = self.b[self.p:self.p + n]; self.p += n; return v
    def str(self): n = self.u16(); return self.raw(n).decode("utf-8", "replace")


def png(w, h, rgb):
    """Compressed single colour PNG (needs no PIL)."""
    raw = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def link_id(n):
    """Deterministic id in the YouTube video id format (11 characters)."""
    return ("synth" + f"{n:06d}")[:11]


class User:
    def __init__(self, uid, name):
        self.id, self.name, self.channel, self.flags = uid, name, 0, 0
        self.sw = self.sh = self.sfps = self.saudio = 0
        self.avatar = ""
        self.writer = None

    def pack(self):
        return (struct.pack("<I", self.id) + s(self.name) + struct.pack("<IBHHBB", self.channel, self.flags, self.sw, self.sh,
                                                                        self.sfps, self.saudio)
                + s(self.avatar) + s("") + struct.pack("<IB", 0, 0))


MIXED = [
    "Türkçe: Şeker İğne · English: Hello · Deutsch: Größe · Français: Été",
    "Español: ¿Qué tal? · Italiano: Città · Português: Ação · Nederlands: Coöperatie",
    "Русский: Привет · Українська: Ґрунт · Polski: Zażółć · Čeština: Příliš",
    "Română: Țară și · Svenska: Räksmörgås · Ελληνικά: Καλημέρα",
    "简体中文测试 · 繁體中文測試 · 日本語のテキスト · 한국어 텍스트",
    "हिन्दी क्षि त्र · বাংলা ভাষা · ภาษาไทยสวัสดี",
    "مرحبا بالعالم 123 (test)",
    "اردو زبان ٹھیک ہے · فارسی می‌شود",
    "שלום עולם — Sona 2.13",
    "Indonesia: Selamat · Tiếng Việt đẹp · Azərbaycanca ğ x q",
    "Հայերեն · ქართული · தமிழ் · తెలుగు · ગુજરાતી · አማርኛ · ភាសាខ្មែរ",
    "Emoji: 👨\u200d👩\u200d👧 👍🏽 ❤️ 🇹🇷 é 𝔘𝔫𝔦",
]


class Server:
    def __init__(self, a):
        self.a = a
        self.rng = random.Random(a.seed)
        self.channels = {i: (f"oda-{i}" if i > 1 else "genel") for i in range(1, a.channels + 1)}
        self.users = {}
        self.msg_id = 1
        self.avrev = {}
        nvoice = max(1, min(a.channels, 8))
        for i in range(a.users):
            u = User(1000 + i, f"kullanici{i:04d}")
            if i % 3 == 0: u.channel = 1 + (i // 3) % nvoice
            if i % 7 == 0: u.flags |= F_MUTED
            if a.img_avatars: u.avatar = "img:1"
            elif i % 2 == 0: u.avatar = f"preset:{i % 12}"
            self.users[u.id] = u
        if a.stream_user and self.users:
            st = next(iter(self.users.values()))
            st.flags |= F_STREAM; st.sw, st.sh, st.sfps = 1920, 1080, 60; st.channel = 1
        self.bots = [u for u in self.users.values()]
        now = a.base_time or int(time.time() * 1000)
        self.history = {}
        for ch in self.channels:
            if a.mixed and ch == 1:   # 30 languages + emoji/combining marks: font fallback, bidi and line check
                self.history[ch] = [self.entry(ch, self.pick_bot(), t, now - (len(MIXED) - k) * 60000) for k, t in enumerate(MIXED)]
                continue
            n = a.history if ch == 1 else 20
            # timestamps: spread over the last n minutes (10 min steps so day separators appear too)
            self.history[ch] = [self.entry(ch, self.pick_bot(), self.text(), now - (n - k) * 600000) for k in range(n)]
        self.clients = []

    def pick_bot(self):
        return self.bots[self.rng.randrange(len(self.bots))] if self.bots else User(1, "bot")

    def text(self):
        n = self.rng.choice((3, 6, 10, 18, 40))
        t = " ".join(self.rng.choice(WORDS) for _ in range(n))
        if self.a.links and (self.msg_id % self.a.links == 0):
            return t + " https://www.youtube.com/watch?v=" + link_id(self.msg_id)
        if self.rng.random() < 0.08: t += " https://example.com/" + str(self.rng.randrange(1000))
        return t

    def entry(self, ch, u, text, ts):
        e = dict(ch=ch, id=self.msg_id, uid=u.id, name=u.name, ts=ts, text=text, fid=0, fname="", fsize=0)
        if self.a.file_every and self.msg_id % self.a.file_every == 0:
            e.update(fid=900000 + self.msg_id, fname=f"rapor-{self.msg_id}.pdf", fsize=12345 + self.msg_id)
        self.msg_id += 1
        return e

    @staticmethod
    def pack_chat(e):
        return (struct.pack("<IQI", e["ch"], e["id"], e["uid"]) + s(e["name"]) + struct.pack("<Q", e["ts"]) + s(e["text"])
                + s(e.get("to", "")) + struct.pack("<Q", e["fid"]) + s(e["fname"]) + struct.pack("<QBB", e["fsize"], 1 if e["fid"] else 0, 0))

    def send(self, w, mtype, payload=b""):
        if w is None or w.is_closing(): return
        frame = struct.pack("<IH", 2 + len(payload), MSG[mtype]) + payload
        assert len(frame) - 4 <= MAX_FRAME, "frame limit exceeded"
        w.write(frame)

    def broadcast(self, mtype, payload=b""):
        for w in list(self.clients): self.send(w, mtype, payload)

    async def handle(self, reader, writer):
        nonce = os.urandom(32)
        me = None
        try:
            while True:
                hdr = await reader.readexactly(6)
                ln, t = struct.unpack("<IH", hdr)
                body = await reader.readexactly(ln - 2)
                r = R(body)
                if t == MSG["Hello"]:
                    self.send(writer, "Challenge", nonce + s("Sentetik Sunucu"))
                elif t == MSG["Auth"]:
                    name = r.str(); proof = r.raw(32)
                    exp = hashlib.sha256(nonce + hashlib.sha256(self.a.password.encode()).digest()).digest()
                    if proof != exp:
                        self.send(writer, "AuthResult", struct.pack("<B", 0) + s("Şifre yanlış") + struct.pack("<IQH", 0, 0, 0))
                        await writer.drain(); return
                    me = User(1, name)
                    self.send(writer, "AuthResult", struct.pack("<B", 1) + s("") + struct.pack("<IQH", me.id, 1, 0))
                    st = struct.pack("<H", len(self.channels)) + b"".join(struct.pack("<I", i) + s(n) for i, n in self.channels.items())
                    allu = [me] + list(self.users.values())
                    st += struct.pack("<H", len(allu)) + b"".join(x.pack() for x in allu)
                    self.send(writer, "ServerState", st)
                    self.clients.append(writer)
                    # --dms N: private messages from N different people (channel 0, recipient = the connecting user) → sidebar DM section
                    for i, u in enumerate(list(self.users.values())[:self.a.dms]):
                        e = self.entry(0, u, f"merhaba {i}", int(time.time() * 1000) - (self.a.dms - i) * 1000)
                        e["to"] = name
                        self.send(writer, "ChatMessage", self.pack_chat(e))
                    if self.a.stream_user:
                        su = next(iter(self.users.values()))
                        self.send(writer, "StreamStarted", struct.pack("<IHHBB", su.id, su.sw, su.sh, su.sfps, 0))
                    print(f"+ {name} connected", flush=True)
                    asyncio.get_running_loop().create_task(self.load(writer))
                elif me is None:
                    return
                elif t == MSG["RequestHistory"]:
                    ch = r.u32(); before = r.u64()
                    h = self.history.get(ch, []) if before == 0 else []
                    self.send(writer, "ChatHistory", struct.pack("<IQBH", ch, before, 0, len(h)) + b"".join(self.pack_chat(e) for e in h))
                elif t == MSG["ChatSend"]:
                    ch = r.u32(); text = r.str()
                    if ch in self.channels and text.strip():
                        e = self.entry(ch, me, text, int(time.time() * 1000))
                        self.history[ch].append(e)
                        self.broadcast("ChatMessage", self.pack_chat(e))
                elif t == MSG["JoinChannel"]:
                    me.channel = r.u32(); self.send(writer, "UserUpdate", me.pack())
                elif t == MSG["LeaveChannel"]:
                    me.channel = 0; self.send(writer, "UserUpdate", me.pack())
                elif t == MSG["RequestProfileImage"]:
                    who = r.str(); kind = r.u8()
                    u = next((x for x in self.users.values() if x.name == who), None)
                    if u and u.avatar.startswith("img:") and kind == 0:
                        h = zlib.crc32(who.encode())
                        img = png(64, 64, ((h >> 16) & 255, (h >> 8) & 255, h & 255))
                        self.send(writer, "ProfileImage", s(who) + struct.pack("<B", kind) + s(u.avatar) + struct.pack("<I", len(img)) + img)
                elif t == MSG["Ping"]:
                    self.send(writer, "Pong", struct.pack("<QQ", r.u64(), int(time.time() * 1000)))
                await writer.drain()
        except (asyncio.IncompleteReadError, ConnectionError):
            pass
        finally:
            if writer in self.clients: self.clients.remove(writer)
            writer.close()

    async def load(self, writer):
        """Load window: after --at seconds, for --dur seconds, message/state/typing/avatar events."""
        a = self.a
        if not (a.flood or a.churn or a.typing or a.avatar_change): return
        await asyncio.sleep(a.at)
        end = time.monotonic() + a.dur
        tick = 0.05
        acc = dict(flood=0.0, churn=0.0, typing=0.0, avatar=0.0)
        while time.monotonic() < end and not writer.is_closing():
            acc["flood"] += a.flood * tick; acc["churn"] += a.churn * tick
            acc["typing"] += a.typing * tick; acc["avatar"] += a.avatar_change * tick
            while acc["flood"] >= 1:
                acc["flood"] -= 1
                e = self.entry(1, self.pick_bot(), self.text(), int(time.time() * 1000))
                self.history[1].append(e)
                self.send(writer, "ChatMessage", self.pack_chat(e))
            while acc["churn"] >= 1:
                acc["churn"] -= 1
                u = self.pick_bot(); u.flags ^= F_MUTED if self.rng.random() < 0.7 else F_DEAF
                self.send(writer, "UserUpdate", u.pack())
            while acc["typing"] >= 1:
                acc["typing"] -= 1
                u = self.pick_bot()
                self.send(writer, "TypingInfo", struct.pack("<I", 1) + s("") + struct.pack("<I", u.id) + s(u.name))
            while acc["avatar"] >= 1:
                acc["avatar"] -= 1
                u = self.pick_bot()
                if u.avatar.startswith("img:"):
                    self.avrev[u.id] = self.avrev.get(u.id, 1) + 1
                    u.avatar = f"img:{self.avrev[u.id]}"
                else:
                    u.avatar = f"preset:{self.rng.randrange(12)}"
                self.send(writer, "UserUpdate", u.pack())
            try:
                await writer.drain()
            except ConnectionError:
                return
            await asyncio.sleep(tick)


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=17790)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--password", default="test")
    ap.add_argument("--channels", type=int, default=3)
    ap.add_argument("--users", type=int, default=10)
    ap.add_argument("--history", type=int, default=100)
    ap.add_argument("--file-every", type=int, default=0, help="every Kth message carries a file attachment (0 = none)")
    ap.add_argument("--links", type=int, default=0, help="every Kth message carries a YouTube link (0 = none)")
    ap.add_argument("--dms", type=int, default=0, help="direct messages from N people on connect (DM list)")
    ap.add_argument("--img-avatars", action="store_true")
    ap.add_argument("--mixed", action="store_true", help="fixed mixed-language history in room 1")
    ap.add_argument("--stream-user", action="store_true")
    ap.add_argument("--flood", type=float, default=0)
    ap.add_argument("--churn", type=float, default=0)
    ap.add_argument("--typing", type=float, default=0)
    ap.add_argument("--avatar-change", type=float, default=0)
    ap.add_argument("--at", type=float, default=5)
    ap.add_argument("--dur", type=float, default=10)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--base-time", type=int, default=0, help="fixed epoch ms for history timestamps (screenshot comparison)")
    a = ap.parse_args()
    if a.history > 65535: ap.error("--history at most 65535 (u16)")
    srv = Server(a)
    tcp = await asyncio.start_server(srv.handle, a.host, a.port)
    print(f"Synthetic server {a.host}:{a.port} (password '{a.password}', rooms {a.channels}, users {a.users}, history {a.history})", flush=True)
    async with tcp:
        await tcp.serve_forever()


if __name__ == "__main__":
    asyncio.run(main())
