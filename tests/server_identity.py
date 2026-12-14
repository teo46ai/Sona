#!/usr/bin/env python3
"""Identity policy and compatibility with existing accounts (it. 21.2). Starts the server itself (local, temporary data).

    python3 tests/server_identity.py <new telsiz-server> [old telsiz-server]

If the old binary is given, accounts with problematic names are opened with it FIRST, then the new server must accept
these accounts with the same data.
"""
import hashlib, os, shutil, socket, struct, subprocess, sys, tempfile, time
from sona_client import connect

PASS = "test-sifresi-1"
ok_all = True


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg)
    ok_all &= bool(cond)


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


class Client:
    def __init__(self, port, name, device=None):
        self.t = connect("127.0.0.1", port)
        self.buf = b""
        self.send(1, struct.pack("<H", 5) + s("identity"))
        body = self.recv(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + (device or hashlib.sha256(name.encode()).digest()))
        body = self.recv(101)
        self.ok = body[0] == 1
        n = struct.unpack_from("<H", body, 1)[0]
        self.reason = body[3:3 + n].decode()

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv(self, want):
        while True:
            while len(self.buf) >= 6:
                n, t = struct.unpack_from("<IH", self.buf)
                if len(self.buf) < 4 + n:
                    break
                body, self.buf = self.buf[6:4 + n], self.buf[4 + n:]
                if t == want:
                    return body
            d = self.t.recv(65536)
            if not d:
                raise EOFError(f"connection closed (expected {want})")
            self.buf += d

    def close(self):
        self.t.close()


def start(binary, work):
    k = socket.socket(); k.bind(("127.0.0.1", 0)); port = k.getsockname()[1]; k.close()
    conf = os.path.join(work, "server.conf")
    with open(conf, "w", encoding="utf-8") as f:
        f.write(f"server_name = Test\nport = {port}\nbind = 127.0.0.1\npassword = {PASS}\ndata_dir = {work}/data\n"
                "allow_channel_edit = true\nmax_channels = 20\nchannels = genel\n")
    if not os.path.exists(os.path.join(work, "tls.crt")):
        subprocess.run([binary, "-c", conf, "--gen-cert"], check=True, stdout=subprocess.DEVNULL, timeout=30)
    p = subprocess.Popen([binary, "-c", conf], stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    for _ in range(50):
        time.sleep(0.1)
        try:
            socket.create_connection(("127.0.0.1", port), 0.2).close()
            return p, port
        except OSError:
            pass
    p.kill()
    raise RuntimeError("server did not start")


def stop(p):
    p.terminate()
    try:
        p.wait(10)
    except subprocess.TimeoutExpired:
        p.kill()


def login(port, name, device=None):
    c = Client(port, name, device)
    result = (c.ok, c.reason)
    c.close()
    time.sleep(0.05)
    return result


# accounts opened by the old server that do NOT satisfy the new rule or look alike
OLD = ["eski‮ad", "Şule", "şule", "Zoë", "gizli​ad"]


def main():
    new = os.path.abspath(sys.argv[1])
    old = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else None
    work = tempfile.mkdtemp(prefix="sona-identity-")
    try:
        if old:
            p, port = start(old, work)
            for name in OLD:
                check(login(port, name)[0], f"old server created the account: {name!r}")
            stop(p)
        p, port = start(new, work)
        try:
            if old:
                for name in OLD:
                    ok, why = login(port, name)
                    check(ok, f"existing account signs in to the new server: {name!r} {why}")
                for name, what in (("ŞULE", "upper/lower case"), ("Zoë", "NFC form")):
                    ok, why = login(port, name)
                    check(not ok, f"new account similar to an existing name rejected ({what}): {why}")
            for name in ("Ali Veli", "Владимир", "محمد", "می‌خواهم", "क्‍ष", "தமிழ்", "王小明", "ali👨‍👩‍👧",
                         "José"):
                ok, why = login(port, name)
                check(ok, f"valid name: {name!r} {why}")
            for name in ("ab‮cd", "a⁦b", "al​i", "ali‌", "Ali V", "xㅤ", "﻿x"):
                ok, why = login(port, name)
                check(not ok and "görünmez" in why, f"reddedildi: {name!r}")
            check(not login(port, "Владимир", b"x" * 32)[0], "another device cannot take the same name")
            for name, what in (("JOSÉ", "NFC/NFD + capital letter"), ("аli Veli", "Kiril а")):
                ok, why = login(port, name)
                check(not ok and "benzeyen" in why, f"similar name rejected ({what})")

            c = Client(port, "odaci")
            c.send(14, s("kötü‮oda"))
            why = c.recv(112)
            check("görünmez" in why[2:].decode(), "room name with direction characters rejected")
            c.send(14, s("💬 می‌شود"))
            check(b"\xd9\x85" in c.recv(113), "multilingual room name accepted")
            text = "sohbet ‮ serbest ​ metin"
            c.send(5, struct.pack("<I", 1) + s(text))
            check(text.encode() in c.recv(106), "the name rule is not applied to chat text")
            c.close()
        finally:
            stop(p)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("DONE" if ok_all else "FAILED")
    return 0 if ok_all else 1


if __name__ == "__main__":
    sys.exit(main())
