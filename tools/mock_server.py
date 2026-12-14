#!/usr/bin/env python3
"""
Telsiz protocol test server (for development, NOT the real server).

  python3 tools/mock_server.py [--port 7777] [--password test] [--video]

- TCP control + UDP media on the same port
- 3 rooms, 2 fake users (one is "streaming")
- --video: sends real H.264 test video produced by ffmpeg to watching clients
- Voice/video/chat relay between real clients works (simple SFU)
- Empty user name + correct password: "name required" (AuthResult ok=0 + failCode 1); no TLS/CA (the mock is unencrypted)
"""
import argparse, asyncio, hashlib, os, struct, subprocess, threading, time

MSG = dict(Hello=1, Auth=2, JoinChannel=3, LeaveChannel=4, ChatSend=5, SetState=6, StreamStart=7,
           StreamStop=8, StreamSubscribe=9, StreamUnsubscribe=10, KeyframeRequest=11, Ping=12,
           RequestHistory=13, CreateChannel=14, DeleteChannel=15,
           Challenge=100, AuthResult=101, ServerState=102, UserJoined=103, UserLeft=104, UserUpdate=105,
           ChatMessage=106, ChatHistory=107, StreamStarted=108, StreamStopped=109, KeyframeNeeded=110,
           Pong=111, Error=112, ChannelAdded=113, ChannelRemoved=114)
UDP_HELLO, UDP_ACK, UDP_VOICE, UDP_SAUDIO, UDP_VIDEO, UDP_PING, UDP_PONG = 1, 2, 3, 4, 5, 6, 7
F_MUTED, F_DEAF, F_STREAM = 1, 2, 4
MAX_FRAG = 1200 - 22


def s(x): b = x.encode(); return struct.pack("<H", len(b)) + b


class R:
    def __init__(self, b): self.b, self.p = b, 0
    def u8(self): v = self.b[self.p]; self.p += 1; return v
    def u16(self): v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v
    def u32(self): v, = struct.unpack_from("<I", self.b, self.p); self.p += 4; return v
    def u64(self): v, = struct.unpack_from("<Q", self.b, self.p); self.p += 8; return v
    def raw(self, n): v = self.b[self.p:self.p + n]; self.p += n; return v
    def str(self): n = self.u16(); return self.raw(n).decode("utf-8", "replace")


class User:
    def __init__(self, uid, name):
        self.id, self.name, self.channel, self.flags = uid, name, 0, 0
        self.sw = self.sh = self.sfps = self.saudio = 0
        self.writer = None; self.udp = None; self.token = 0; self.subs = set()

    def pack(self):
        # protocol v4 user record (same as ui_synth_server.py): profile picture name + empty status text + 5 bytes
        return (struct.pack("<I", self.id) + s(self.name) + struct.pack("<IBHHBB", self.channel, self.flags,
                                                                        self.sw, self.sh, self.sfps, self.saudio)
                + s("") + s("") + struct.pack("<IB", 0, 0))


class Server:
    def __init__(self, a):
        self.a = a
        self.channels = {1: "genel", 2: "oyun-gecesi", 3: "müzik"}
        self.next_ch = 4
        self.users = {}
        self.next_uid = 100
        self.history = {c: [] for c in self.channels}
        self.msg_id = 1
        self.udp = None
        bot1 = User(1, "Ayşe"); bot1.channel = 1
        bot2 = User(2, "Mehmet"); bot2.channel = 1
        bot3 = User(3, "Zeynep"); bot3.flags = F_MUTED
        if a.video:
            bot2.flags |= F_STREAM; bot2.sw, bot2.sh, bot2.sfps = 1280, 720, 30
        for b in (bot1, bot2, bot3): self.users[b.id] = b
        now = int(time.time() * 1000)
        for i, (u, t) in enumerate([(bot1, "Selam millet! Akşam oyun var mı?"),
                                    (bot2, "Ben varım, ekranımı paylaşıyorum şimdi 🎮"),
                                    (bot1, "Harika. Link: https://example.com/turnuva"),
                                    (bot2, "@test hoş geldin!")]):
            self.add_history(1, u, t, now - (4 - i) * 60000)

    def add_history(self, ch, u, text, ts=None):
        e = dict(ch=ch, id=self.msg_id, uid=u.id, name=u.name, ts=ts or int(time.time() * 1000), text=text)
        self.msg_id += 1
        self.history.setdefault(ch, []).append(e)
        self.history[ch] = self.history[ch][-200:]
        return e

    @staticmethod
    def pack_chat(e):
        return struct.pack("<IQI", e["ch"], e["id"], e["uid"]) + s(e["name"]) + struct.pack("<Q", e["ts"]) + s(e["text"])

    def send(self, u, mtype, payload=b""):
        if u.writer is None: return
        u.writer.write(struct.pack("<IH", 2 + len(payload), MSG[mtype]) + payload)

    def broadcast(self, mtype, payload=b"", exclude=None):
        for u in list(self.users.values()):
            if u is not exclude: self.send(u, mtype, payload)

    async def handle(self, reader, writer):
        u = None
        nonce = os.urandom(32)
        try:
            while True:
                hdr = await reader.readexactly(6)
                ln, t = struct.unpack("<IH", hdr)
                body = await reader.readexactly(ln - 2)
                r = R(body)
                if t == MSG["Hello"]:
                    writer.write(struct.pack("<IH", 2 + 32 + 2 + 11, MSG["Challenge"]) + nonce + s("Test Sunucu"))
                elif t == MSG["Auth"]:
                    name = r.str(); proof = r.raw(32)
                    exp = hashlib.sha256(nonce + hashlib.sha256(self.a.password.encode()).digest()).digest()
                    def res(ok, reason, uid=0, tok=0, code=0):
                        p = struct.pack("<B", ok) + s(reason) + struct.pack("<IQH", uid, tok, 0) + (bytes([code]) if code else b"")
                        writer.write(struct.pack("<IH", 2 + len(p), MSG["AuthResult"]) + p)
                    if proof != exp: res(0, "Şifre yanlış"); await writer.drain(); return
                    if name == "": res(0, "Kullanıcı adı gerekli", code=1); await writer.drain(); return   # first login
                    if any(x.name.lower() == name.lower() for x in self.users.values()):
                        res(0, "Bu kullanıcı adı kullanımda"); await writer.drain(); return
                    u = User(self.next_uid, name); self.next_uid += 1
                    u.writer = writer; u.token = struct.unpack("<Q", os.urandom(8))[0]
                    res(1, "", u.id, u.token)
                    self.users[u.id] = u
                    st = struct.pack("<H", len(self.channels)) + b"".join(struct.pack("<I", i) + s(n) for i, n in self.channels.items())
                    st += struct.pack("<H", len(self.users)) + b"".join(x.pack() for x in self.users.values())
                    self.send(u, "ServerState", st)
                    self.broadcast("UserJoined", u.pack(), exclude=u)
                    print(f"+ {name} connected (id={u.id})")
                elif u is None:
                    return
                elif t == MSG["JoinChannel"]:
                    u.channel = r.u32(); self.broadcast("UserUpdate", u.pack())
                elif t == MSG["LeaveChannel"]:
                    u.channel = 0; self.broadcast("UserUpdate", u.pack())
                elif t == MSG["ChatSend"]:
                    ch = r.u32(); text = r.str()
                    if ch in self.channels and text.strip():
                        self.broadcast("ChatMessage", self.pack_chat(self.add_history(ch, u, text)))
                elif t == MSG["RequestHistory"]:
                    ch = r.u32(); h = self.history.get(ch, [])
                    self.send(u, "ChatHistory", struct.pack("<IH", ch, len(h)) + b"".join(self.pack_chat(e) for e in h))
                elif t == MSG["SetState"]:
                    f = r.u8(); u.flags = (u.flags & F_STREAM) | (f & (F_MUTED | F_DEAF)); self.broadcast("UserUpdate", u.pack())
                elif t == MSG["StreamStart"]:
                    u.sw, u.sh, u.sfps, u.saudio = r.u16(), r.u16(), r.u8(), r.u8(); u.flags |= F_STREAM
                    self.broadcast("StreamStarted", struct.pack("<IHHBB", u.id, u.sw, u.sh, u.sfps, u.saudio))
                    self.broadcast("UserUpdate", u.pack())
                elif t == MSG["StreamStop"]:
                    u.flags &= ~F_STREAM; self.broadcast("StreamStopped", struct.pack("<I", u.id)); self.broadcast("UserUpdate", u.pack())
                elif t == MSG["StreamSubscribe"]:
                    sid = r.u32(); src = self.users.get(sid)
                    if src: src.subs.add(u.id); self.send(src, "KeyframeNeeded")
                elif t == MSG["StreamUnsubscribe"]:
                    src = self.users.get(r.u32())
                    if src: src.subs.discard(u.id)
                elif t == MSG["KeyframeRequest"]:
                    src = self.users.get(r.u32())
                    if src: self.send(src, "KeyframeNeeded")
                    if src and src.id == 2: self.want_key = True
                elif t == MSG["Ping"]:
                    self.send(u, "Pong", struct.pack("<Q", r.u64()))
                elif t == MSG["CreateChannel"]:
                    name = r.str()[:32]; cid = self.next_ch; self.next_ch += 1
                    self.channels[cid] = name; self.history[cid] = []
                    self.broadcast("ChannelAdded", struct.pack("<I", cid) + s(name))
                elif t == MSG["DeleteChannel"]:
                    cid = r.u32()
                    if cid in self.channels and len(self.channels) > 1:
                        del self.channels[cid]; self.broadcast("ChannelRemoved", struct.pack("<I", cid))
                await writer.drain()
        except (asyncio.IncompleteReadError, ConnectionError):
            pass
        finally:
            if u:
                self.users.pop(u.id, None)
                for x in self.users.values(): x.subs.discard(u.id)
                self.broadcast("UserLeft", struct.pack("<I", u.id))
                print(f"- {u.name} left")
            writer.close()

    # ------------------------------------------------------------------ UDP
    def datagram(self, data, addr):
        if len(data) < 8 or data[0] != 0xA7: return
        t = data[1]; uid, = struct.unpack_from("<I", data, 4)
        u = self.users.get(uid)
        if t == UDP_HELLO and u and len(data) >= 16 and struct.unpack_from("<Q", data, 8)[0] == u.token:
            u.udp = addr; self.udp.sendto(bytes([0xA7, UDP_ACK, 0, 0]) + struct.pack("<I", 0), addr)
            return
        if not u or u.udp != addr: return
        if t == UDP_PING:
            self.udp.sendto(bytes([0xA7, UDP_PONG, 0, 0]) + data[4:], addr)
        elif t == UDP_VOICE:
            for x in self.users.values():
                if x is not u and x.udp and x.channel == u.channel and u.channel and not (x.flags & F_DEAF):
                    self.udp.sendto(data, x.udp)
        elif t in (UDP_VIDEO, UDP_SAUDIO):
            for sid in u.subs:
                x = self.users.get(sid)
                if x and x.udp: self.udp.sendto(data, x.udp)

    # ------------------------------------------------- ffmpeg test stream
    def video_thread(self, loop):
        self.want_key = True
        cmd = ["ffmpeg", "-loglevel", "error", "-re", "-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=30",
               "-c:v", "libx264", "-preset", "ultrafast", "-tune", "zerolatency", "-bf", "0", "-g", "30",
               "-pix_fmt", "yuv420p", "-x264-params", "aud=1:repeat-headers=1", "-b:v", "3M", "-f", "h264", "-"]
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE)
        import socket
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)  # the asyncio transport is not thread safe
        buf = b""; frame_id = 0
        while True:
            chunk = p.stdout.read(65536)
            if not chunk: break
            buf += chunk
            while True:
                i = buf.find(b"\x00\x00\x00\x01\x09", 1)
                if i < 0: break
                au, buf = buf[:i], buf[i:]
                key = b"\x00\x00\x00\x01\x67" in au[:64] or b"\x00\x00\x01\x65" in au
                frame_id += 1
                n = (len(au) + MAX_FRAG - 1) // MAX_FRAG
                bot = self.users.get(2)
                if not bot: continue
                for k in range(n):
                    part = au[k * MAX_FRAG:(k + 1) * MAX_FRAG]
                    pkt = bytes([0xA7, UDP_VIDEO, 0, 0]) + struct.pack("<IIHHBBI", 2, frame_id, k, n,
                                                                      1 if key else 0, 0, int(time.time() * 1000) & 0xFFFFFFFF) + part
                    for sid in list(bot.subs):
                        x = self.users.get(sid)
                        if x and x.udp: sock.sendto(pkt, x.udp)


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--password", default="test")
    ap.add_argument("--video", action="store_true")
    a = ap.parse_args()
    srv = Server(a)
    loop = asyncio.get_running_loop()

    class Proto(asyncio.DatagramProtocol):
        def connection_made(self, tr): srv.udp = tr
        def datagram_received(self, d, addr): srv.datagram(d, addr)

    await loop.create_datagram_endpoint(Proto, local_addr=("0.0.0.0", a.port))
    tcp = await asyncio.start_server(srv.handle, "0.0.0.0", a.port)
    if a.video:
        threading.Thread(target=srv.video_thread, args=(loop,), daemon=True).start()
    print(f"Test server :{a.port} (password: '{a.password}')")
    async with tcp:
        await tcp.serve_forever()


if __name__ == "__main__":
    asyncio.run(main())
