#!/usr/bin/env python3
"""README screenshots: the real application, entirely synthetic data.

  python tools/readme_screenshots.py --exe <derleme>/client/Release/Sona.exe --qt-bin <Qt>/bin --ffmpeg-bin <vcpkg bin>

No window is opened (offscreen + software rendering), isolated profile, null audio, TELSIZ_NO_CAPTURE=1 (no screen/window
list or thumbnails), a real Sona Server in WSL on 127.0.0.1 only with temporary data
(SONA_WSL_SERVER = WSL path of the binary). No real screen, device or user settings are used.
"""
import argparse, hashlib, os, pathlib, shutil, struct, subprocess, sys, tempfile, threading, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
import client_harness as harness   # noqa: E402
from sona_client import connect      # noqa: E402

NAMES = ["Alex", "Sam", "Robin", "Kai", "Noor", "Mika", "Jules", "Ari"]
ROOMS = ["general", "game-night", "design", "music"]
LINES = ["Evening! Anyone up for a session?", "Sharing my screen in a moment.", "The picture looks sharp on my side.",
         "Moved the server to the new machine.", "Can you check the audio levels?", "Uploading the slides now.",
         "That worked, thanks.", "See you in the design room."]


class DemoServer(harness.WslServer):
    def conf(self):
        return super().conf().replace("server_name = IstemciTest", "server_name = Demo Server").replace(
            "channels = oda1,oda2,oda3,oda4", "channels = general,game-night,design,music")


def fake_users(port):
    """Synthetic v5 clients: connect, join a room, write messages. Connections stay open until the process ends."""
    def s(x):
        b = x.encode(); return struct.pack("<H", len(b)) + b

    class User:
        def __init__(self, name):
            self.t = connect("127.0.0.1", port); self.buf = b""
            self.send(1, struct.pack("<H", 5) + s("demo"))
            nonce = self.recv(100)[:32]
            proof = hashlib.sha256(nonce + hashlib.sha256(harness.PASS.encode()).digest()).digest()
            self.send(2, s(name) + proof + hashlib.sha256(("demo-" + name).encode()).digest())
            assert self.recv(101)[0] == 1, "login refused"

        def send(self, kind, payload):
            self.t.sendall(struct.pack("<IH", 2 + len(payload), kind) + payload)

        def recv(self, want):
            while True:
                while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
                    self.buf += self.t.recv(1 << 20)
                n, kind = struct.unpack_from("<IH", self.buf)
                body, self.buf = self.buf[6:4 + n], self.buf[4 + n:]
                if kind == want:
                    return body

        def drain(self):
            try:
                while self.t.recv(1 << 20):
                    pass
            except OSError:
                pass

    users = [User(n) for n in NAMES]
    for u in users:
        u.t.settimeout(None)
        threading.Thread(target=u.drain, daemon=True).start()
    for i, room in ((0, 1), (3, 2), (6, 3)):
        users[i].send(3, struct.pack("<I", room))
    for k, line in enumerate(LINES):
        users[k % len(users)].send(5, struct.pack("<I", 1) + s(line))
        time.sleep(0.15)
    return users


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--qt-bin", required=True)
    ap.add_argument("--ffmpeg-bin", required=True)
    ap.add_argument("--out", default=str(ROOT / "docs" / "assets"))
    a = ap.parse_args()
    port = harness.free_port()
    work = tempfile.mkdtemp(prefix="sona-demo-")
    server = DemoServer(work, port).start()
    ok = True
    users = fake_users(port)
    for name, ui, connect in (("screenshot-connect", "", False), ("screenshot-chat", "", True),
                              ("screenshot-settings", "settings:0", True)):
        profile = tempfile.mkdtemp(prefix="sona-shot-")
        os.makedirs(os.path.join(profile, "Telsiz"))
        with open(os.path.join(profile, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f:
            f.write("[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\nlanguage=en\n")
        png = os.path.join(a.out, name + ".png")
        env = {k: v for k, v in os.environ.items() if not k.startswith("TELSIZ_")}
        env.update({"TELSIZ_PROFILE_DIR": profile, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "TELSIZ_NO_CAPTURE": "1",
                    "TELSIZ_LINKPREVIEW_OFFLINE": "1", "QT_QPA_PLATFORM": "offscreen", "QT_QUICK_BACKEND": "software",
                    "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"),
                    "TELSIZ_SCREENSHOT": png, "TELSIZ_SCREENSHOT_DELAY": "4500",
                    "PATH": os.pathsep.join([a.qt_bin, a.ffmpeg_bin, env.get("PATH", "")])})
        if ui:
            env.update({"TELSIZ_UI": ui, "TELSIZ_UI_DELAY": "2500"})
        if connect:
            env["TELSIZ_AUTOCONNECT"] = "127.0.0.1:%d|Taylor|%s|%s" % (port, harness.PASS, server.fp)
        if os.path.exists(png):
            os.remove(png)
        try:
            subprocess.run([a.exe], env=env, timeout=60, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        finally:
            shutil.rmtree(profile, ignore_errors=True)
        print(name, "ok" if os.path.exists(png) else "ALINAMADI")
        ok = ok and os.path.exists(png)
    for u in users:
        u.t.close()
    server.stop()
    shutil.rmtree(work, ignore_errors=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
