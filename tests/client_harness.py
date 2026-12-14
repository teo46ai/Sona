#!/usr/bin/env python3
"""Common rig for client reliability tests (it. 17 completion). Windows Python.

- WslServer: the REAL server in WSL (telsiz-server, v5 TLS+AEAD), 127.0.0.1 only, temporary data directory, log on the Windows side.
- FaultProxy: local TCP+UDP proxy on Windows; connection cut / UDP black hole / server unreachable modes (does not touch the real network:
  only this test's own local sockets).
- SonaApp: real Sona.exe, offscreen, null audio, isolated profile, TELSIZ_MULTI=1 (does not touch a running Sona); UiMetrics JSONL.
- Observer: synthetic protocol v5 observer client (same handshake as tests/sona_client.py) — reads user list flags.
No real screen/microphone/mouse/keyboard is used. Only processes started by this rig are terminated.
"""
import hashlib
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
QT_BIN = os.environ.get("SONA_QT_BIN", r"C:\Qt\6.8.3\msvc2022_64\bin")   # Qt bin directory; set SONA_QT_BIN on another machine
WSL_SERVER = os.environ.get("SONA_WSL_SERVER", "$HOME/.cache/sona-it17/build-release/telsiz-server")   # expands in the WSL shell
PASS = "testpass"


def wsl(cmd, timeout=60):
    return subprocess.run(["wsl.exe", "-d", "Ubuntu", "--", "bash", "-c", cmd], capture_output=True, text=True,
                          timeout=timeout, encoding="utf-8", errors="replace")


def to_wsl_path(p):
    p = os.path.abspath(p).replace("\\", "/")
    return "/mnt/" + p[0].lower() + p[2:]


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class WslServer:
    def __init__(self, work, port, rooms=4, extra=""):
        self.work, self.port, self.rooms, self.extra = work, port, rooms, extra
        self.proc = None
        self.pid = None
        self.fp = None
        self.log = os.path.join(work, "server.log")
        os.makedirs(work, exist_ok=True)
        self.wdata = f"/tmp/sona-cli-{port}"

    def conf(self):
        chans = ",".join(f"room{i}" for i in range(1, self.rooms + 1))
        return (f"server_name = IstemciTest\nport = {self.port}\nbind = 127.0.0.1\npassword = {PASS}\nmax_users = 64\n"
                f"history_size = 200\nallow_channel_edit = true\nmax_channels = 20\nfile_quota_mb = 128\nmax_file_mb = 32\n"
                f"data_dir = {self.wdata}\nchannels = {chans}\nactivities_allow = *\nstats_interval = 5\n{self.extra}")

    def start(self, fresh=True):
        if fresh:
            wsl(f"rm -rf {self.wdata}; mkdir -p {self.wdata}/activities/deneme")
            wsl(f"printf 'name = Deneme\\nmax_players = 4\\n' > {self.wdata}/activities/deneme/activity.conf; "
                f"printf 'import QtQuick\\nRectangle {{ color: \"red\" }}\\n' > {self.wdata}/activities/deneme/main.qml")
        confp = os.path.join(self.work, "server.conf")
        open(confp, "w", newline="\n").write(self.conf())
        wc = to_wsl_path(confp)
        if not os.path.exists(os.path.join(self.work, "tls.crt")):
            wsl(f"cd {to_wsl_path(self.work)} && {WSL_SERVER} -c {wc} --gen-cert >/dev/null 2>&1")
        logf = open(self.log, "ab")
        self.proc = subprocess.Popen(["wsl.exe", "-d", "Ubuntu", "--", "bash", "-c",
                                      f"echo $$ > {self.wdata}.pid; exec {WSL_SERVER} -c {wc}"], stdout=logf, stderr=subprocess.STDOUT)
        end = time.time() + 20
        while time.time() < end:
            try:
                socket.create_connection(("127.0.0.1", self.port), timeout=0.3).close()
                break
            except OSError:
                time.sleep(0.2)
        else:
            raise RuntimeError("server did not start")
        self.pid = wsl(f"cat {self.wdata}.pid").stdout.strip()
        m = re.findall(r"SPKI SHA-256\): ([0-9a-f]{64})", open(self.log, encoding="utf-8", errors="replace").read())
        self.fp = m[-1] if m else None
        return self

    def kill(self, sig="KILL"):
        if self.pid:
            wsl(f"kill -{sig} {self.pid}")
        if self.proc:
            try:
                self.proc.wait(timeout=15)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        self.proc = None

    def stop(self):
        self.kill("TERM")
        wsl(f"rm -rf {self.wdata} {self.wdata}.pid")

    def log_text(self):
        return open(self.log, encoding="utf-8", errors="replace").read()


class FaultProxy:
    """TCP+UDP forwarder: client -> 127.0.0.1:listen -> 127.0.0.1:target. Modes: pass | udp_drop | down (TCP and UDP closed)."""

    def __init__(self, target_port, listen_port=0):
        self.target = target_port
        self.mode = "pass"
        self.tcp = socket.socket()
        self.tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.tcp.bind(("127.0.0.1", listen_port))
        self.tcp.listen(64)
        self.port = self.tcp.getsockname()[1]
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind(("127.0.0.1", self.port))
        self.conns = []
        self.clients = {}           # client UDP address -> socket going to the server
        self.stop_ev = threading.Event()
        self.udp_up = self.udp_down = 0
        threading.Thread(target=self._accept, daemon=True).start()
        threading.Thread(target=self._udp_loop, daemon=True).start()

    def set_mode(self, mode):
        self.mode = mode
        if mode == "down":
            self.cut_tcp()

    def cut_tcp(self):
        for a, b in self.conns:
            for s in (a, b):
                try:
                    s.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
                s.close()
        self.conns.clear()

    def _accept(self):
        while not self.stop_ev.is_set():
            try:
                c, _ = self.tcp.accept()
            except OSError:
                return
            if self.mode == "down":
                c.close()
                continue
            try:
                s = socket.create_connection(("127.0.0.1", self.target), timeout=3)
            except OSError:
                c.close()
                continue
            self.conns.append((c, s))
            for a, b in ((c, s), (s, c)):
                threading.Thread(target=self._pipe, args=(a, b), daemon=True).start()

    def _pipe(self, a, b):
        try:
            while True:
                d = a.recv(65536)
                if not d:
                    break
                b.sendall(d)
        except OSError:
            pass
        for s in (a, b):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def _udp_loop(self):
        self.udp.settimeout(0.2)
        while not self.stop_ev.is_set():
            try:
                d, addr = self.udp.recvfrom(65536)
            except socket.timeout:
                continue
            except OSError:
                return
            if self.mode != "pass":
                continue
            up = self.clients.get(addr)
            if up is None:
                up = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                up.bind(("127.0.0.1", 0))
                self.clients[addr] = up
                threading.Thread(target=self._udp_back, args=(up, addr), daemon=True).start()
            self.udp_up += 1
            up.sendto(d, ("127.0.0.1", self.target))

    def _udp_back(self, up, addr):
        up.settimeout(0.2)
        while not self.stop_ev.is_set():
            try:
                d, _ = up.recvfrom(65536)
            except socket.timeout:
                continue
            except OSError:
                return
            if self.mode == "pass":
                self.udp_down += 1
                self.udp.sendto(d, addr)

    def close(self):
        self.stop_ev.set()
        self.cut_tcp()
        for s in [self.tcp, self.udp] + list(self.clients.values()):
            try:
                s.close()
            except OSError:
                pass


class SonaApp:
    def __init__(self, exe, work, host_port, user, fp, steps="", extra_env=None, autojoin=0):
        self.exe, self.work = exe, work
        self.prof = tempfile.mkdtemp(prefix="sona-cli-", dir=work)
        self.metrics = os.path.join(work, f"metrics-{user}.jsonl")
        self.logf = os.path.join(work, f"app-{user}.log")
        env = dict(os.environ)
        env["PATH"] = QT_BIN + os.pathsep + env.get("PATH", "")
        env.update({"TELSIZ_PROFILE_DIR": self.prof, "TELSIZ_MULTI": "1", "TELSIZ_NULL_AUDIO": "1", "QT_QPA_PLATFORM": "offscreen",
                    "QT_QPA_FONTDIR": os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"), "QT_FORCE_STDERR_LOGGING": "1",
                    "QT_QPA_PLATFORM_PLUGIN_PATH": QT_BIN.replace("bin", "plugins\\platforms"),
                    "TELSIZ_ADAPTIVE": "off", "TELSIZ_HEALING": "shadow",
                    "TELSIZ_AUTOCONNECT": f"{host_port}|{user}|{PASS}|{fp}"})
        if autojoin:
            env["TELSIZ_AUTOJOIN"] = str(autojoin)
        if steps:
            env["TELSIZ_UI_METRICS"] = self.metrics
            env["TELSIZ_UI_BENCH"] = steps
        if extra_env:
            env.update(extra_env)
        self.env = env
        self.p = None

    def start(self):
        self.out = open(self.logf, "wb")
        self.p = subprocess.Popen([self.exe], env=self.env, stdout=self.out, stderr=subprocess.STDOUT)
        return self

    def alive(self):
        return self.p is not None and self.p.poll() is None

    def kill(self):
        if self.p and self.p.poll() is None:
            self.p.kill()
            try:
                self.p.wait(timeout=15)
            except subprocess.TimeoutExpired:
                pass
        self.out.close()
        shutil.rmtree(self.prof, ignore_errors=True)

    def log(self):
        try:
            return open(self.logf, encoding="utf-8", errors="replace").read()
        except OSError:
            return ""


# ---------------------------------------------------------------- v5 observer (user list)
def s16(x):
    b = x.encode() if isinstance(x, str) else x
    return struct.pack("<H", len(b)) + b


class _R:
    def __init__(self, b):
        self.b, self.p = b, 0

    def u8(self):
        v = self.b[self.p]; self.p += 1; return v

    def u16(self):
        v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v

    def u32(self):
        v, = struct.unpack_from("<I", self.b, self.p); self.p += 4; return v

    def str(self):
        n = self.u16(); v = self.b[self.p:self.p + n].decode("utf-8", "replace"); self.p += n; return v

    def user(self):
        u = {"id": self.u32(), "name": self.str(), "ch": self.u32(), "flags": self.u8()}
        self.u16(); self.u16(); self.u8(); self.u8(); self.str(); self.str(); self.u32(); self.u8()
        u["muted"], u["deaf"], u["streaming"] = bool(u["flags"] & 1), bool(u["flags"] & 2), bool(u["flags"] & 4)
        return u


class Observer:
    """Synthetic v5 client (TCP/control only): follows the user list and event times. Background reader thread."""

    def __init__(self, port, name="gozlemci"):
        from sona_client import connect
        self.t = connect("127.0.0.1", port)
        self.users = {}
        self.events = []        # (time, "join"|"left"|"update", user name, detail)
        self.lock = threading.Lock()
        self.alive = True
        self.buf = b""
        self.send(1, struct.pack("<H", 5) + s16("gozlemci"))
        t, body = self._recv()
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s16(name) + proof + hashlib.sha256(("obs-" + name).encode()).digest())
        while True:
            t, body = self._recv()
            if t == 101:
                break
        assert body[0] == 1, "observer login rejected"
        rr = _R(body); rr.u8(); rr.str(); self.uid = rr.u32()
        threading.Thread(target=self._loop, daemon=True).start()

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def _recv(self):
        while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
            d = self.t.recv(1 << 20)
            if not d:
                raise ConnectionError("closed")
            self.buf += d
        ln, t = struct.unpack_from("<IH", self.buf)
        body = self.buf[6:4 + ln]
        self.buf = self.buf[4 + ln:]
        return t, body

    def _loop(self):
        self.t.settimeout(None)
        last_ping = time.time()
        try:
            self.t.settimeout(1.0)
            while self.alive:
                try:
                    t, b = self._recv()
                except (socket.timeout, TimeoutError):
                    t = None
                if time.time() - last_ping > 5:
                    self.send(12, struct.pack("<Q", int(time.time() * 1000))); last_ping = time.time()
                if t is not None:
                    self._on(t, b)
        except Exception as e:
            self.alive = False
            self.events.append((time.time(), "obs-error", "", repr(e)))

    def _on(self, t, b):
        now = time.time()
        with self.lock:
            if t == 102:
                r = _R(b)
                for _ in range(r.u16()):
                    r.u32(); r.str()
                self.users = {}
                for _ in range(r.u16()):
                    u = r.user(); self.users[u["id"]] = u
            elif t == 103:
                u = _R(b).user(); self.users[u["id"]] = u; self.events.append((now, "join", u["name"], u))
            elif t == 105:
                u = _R(b).user(); self.users[u["id"]] = u; self.events.append((now, "update", u["name"], u))
            elif t == 104:
                uid = _R(b).u32(); u = self.users.pop(uid, None)
                self.events.append((now, "left", u["name"] if u else str(uid), u))

    def by_name(self, name):
        with self.lock:
            for u in self.users.values():
                if u["name"] == name:
                    return dict(u)
        return None

    def n_events(self):
        with self.lock:
            return len(self.events)

    def close(self):
        self.alive = False
        try:
            self.t.close()
        except OSError:
            pass


def wait_for(pred, timeout, step=0.2):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return None
