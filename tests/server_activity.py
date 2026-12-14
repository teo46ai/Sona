#!/usr/bin/env python3
"""Server behaviour test of activities (Plugin SDK). Starts the server itself, 127.0.0.1 only, synthetic data.

    python3 tests/server_activity.py <telsiz-server> <port> <work_dir> [--storage file|sqlite]
"""
import hashlib, os, shutil, signal, socket, struct, subprocess, sys, time
from sona_client import connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), os.path.abspath(sys.argv[3])
STORAGE = sys.argv[sys.argv.index("--storage") + 1] if "--storage" in sys.argv else "file"
HOST, PASS = "127.0.0.1", "testpass"
DATA = os.path.join(WORK, "data")
ok_all = True

# client -> server
LIST, START, JOIN, LEAVE, STOP, MANIFEST_REQ, FILE_REQ, SEND, SET = 29, 30, 31, 32, 33, 34, 35, 36, 37
CLEAR_PREFIX = 39
# server -> client
ERROR, CATALOG, STATUS, CHUNK, MANIFEST, EVENT, STATEKEY, SNAPSHOT = 112, 127, 128, 129, 130, 131, 132, 133


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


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


class Client:
    def __init__(self, name):
        self.name, self.buf = name, b""
        self.t = connect(HOST, PORT)
        self.send(1, struct.pack("<H", 5) + s("activity-test"))
        body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + hashlib.sha256(("cihaz-" + name).encode()).digest())
        assert R(self.recv_type(101)).u8() == 1, "login rejected:" + name
        self.drain()

    def send(self, t, p=b""): self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv(self, timeout=5):
        self.t.settimeout(timeout)
        while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
            d = self.t.recv(1 << 20)
            if not d:
                raise ConnectionError("connection closed")
            self.buf += d
        ln, t = struct.unpack_from("<IH", self.buf)
        body, self.buf = self.buf[6:4 + ln], self.buf[4 + ln:]
        return t, body

    def recv_type(self, want, timeout=5):
        end = time.time() + timeout
        while time.time() < end:
            t, b = self.recv(max(0.05, end - time.time()))
            if t == want:
                return b
        raise TimeoutError(want)

    def drain(self, quiet=0.3):
        """quiet saniye boyunca ileti gelmeyene kadar oku."""
        out = []
        while True:
            try:
                out.append(self.recv(quiet))
            except socket.timeout:
                return out

    def close(self): self.t.close()


def status(body):
    r = R(body)
    d = dict(active=r.u8(), id=r.str(), name=r.str(), icon=r.str(), version=r.str(), entry=r.str(),
             host=r.str(), starter=r.str(), started=r.u64(), max=r.u16())
    d["parts"] = [r.str() for _ in range(r.u16())]
    return d


def snapshot(body):
    r = R(body)
    return {r.str(): r.str() for _ in range(r.u16())}


def of_type(msgs, t): return [b for k, b in msgs if k == t]


def start_server(allow="*"):
    conf = os.path.join(WORK, "server.conf")
    with open(conf, "w") as f:
        f.write(f"server_name = ActTest\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 32\n"
                f"history_size = 50\nmax_channels = 8\nfile_quota_mb = 64\nmax_file_mb = 8\ndata_dir = {DATA}\n"
                f"channels = genel\nactivities_allow = {allow}\n" + ("storage = sqlite\n" if STORAGE == "sqlite" else ""))
    log = open(os.path.join(WORK, "server.log"), "a")
    ensure_cert(BIN, conf)
    p = subprocess.Popen([BIN, "-c", conf], stdout=log, stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            socket.create_connection((HOST, PORT), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.1)
    raise SystemExit("server did not start")


def stop_server(p):
    p.send_signal(signal.SIGTERM)
    p.wait(timeout=10)


def make_pkg(pid, conf, files):
    d = os.path.join(DATA, "activities", pid)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "activity.conf"), "w") as f:
        f.write(conf)
    for name, data in files.items():
        os.makedirs(os.path.dirname(os.path.join(d, name)), exist_ok=True)
        with open(os.path.join(d, name), "wb") as f:
            f.write(data)
    return d


def catalog(c):
    time.sleep(1.1)                       # ActivityList 1/s per session
    c.send(LIST)
    r = R(c.recv_type(CATALOG))
    out = {}
    for _ in range(r.u16()):
        i, nm, ds, ic, ver = r.str(), r.str(), r.str(), r.str(), r.str()
        out[i] = dict(name=nm, version=ver, min=r.u16(), max=r.u16())
    return out


def main():
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(DATA)
    qml = b"import QtQuick\nItem {}\n"
    make_pkg("demo", "name = Demo\nmax_players = 3\n", {"main.qml": qml, "veri/a.json": b"[1]"})
    make_pkg("v4", "name = V4\napi = 4\nsdk = 4\nversion = 1.2.0\nauthor = X\nmin_host = 2.13.0\n"
                   "capabilities = state, events\n", {"main.qml": qml})
    make_pkg("Buyuk_Harf", "name = Kotu\n", {"main.qml": qml})
    make_pkg("girissiz", "name = Girissiz\nentry = yok.qml\n", {"main.qml": qml})
    srv = start_server()
    try:
        a, b, c, d = Client("Ali"), Client("Banu"), Client("Cem"), Client("Derya")

        cat = catalog(a)
        check("demo" in cat and cat["demo"]["max"] == 3, "catalogue: a valid package is listed")
        check("v4" in cat, "catalogue: new manifest keys (version/author/capabilities) are ignored by the server")
        check("Buyuk_Harf" not in cat and "girissiz" not in cat, "catalogue: invalid id / missing entry is not listed")

        # paket indirme: yol denetimi
        a.send(MANIFEST_REQ, s("demo"))
        r = R(a.recv_type(MANIFEST))
        r.str(); r.str(); r.str()
        names = set()
        for _ in range(r.u16()):
            names.add(r.str()); r.u32(); r.str()
        check(names == {"activity.conf", "main.qml", "veri/a.json"}, "manifest file list")
        for bad in ("../server.conf", "/etc/passwd", "..\\x", "veri/../main.qml"):
            a.send(FILE_REQ, s("demo") + s(bad) + struct.pack("<I", 0))
        a.send(FILE_REQ, s("../..") + s("server.conf") + struct.pack("<I", 0))
        check(not of_type(a.drain(), CHUNK), "FileReq: no chunk for path traversal or an invalid id")

        # start / join / membership
        a.send(START, s("demo"))
        st = status(a.recv_type(STATUS))
        check(st["host"] == "Ali" and st["starter"] == "Ali" and st["parts"] == ["Ali"], "starter = host = first participant")
        a.drain(); b.drain(); c.drain()

        c.send(SET, s("x") + s("1")); c.send(SEND, s("olay") + s("") + s("1"))
        check(not of_type(a.drain(), STATEKEY) and not of_type(a.drain(0.1), EVENT), "set/send from a non-participant is dropped")

        a.send(SET, s("slayt") + s("3")); a.drain()
        b.send(JOIN)
        check(snapshot(b.recv_type(SNAPSHOT)).get("slayt") == "3", "a late joiner gets the snapshot")
        b.drain(); a.drain()
        c.send(JOIN); c.drain(); a.drain(); b.drain()
        d.send(JOIN)
        check("dolu" in R(d.recv_type(ERROR)).str(), "exceeding max_players is rejected")

        b.send(SEND, s("ozel") + s("cem") + s("42"))
        got_c, got_a = of_type(c.drain(), EVENT), of_type(a.drain(), EVENT)
        check(len(got_c) == 1 and not got_a, "targeted send goes only to the target (name case-insensitive)")
        r = R(got_c[0])
        check(r.str() == "Banu", "the server sets the sender identity in events (cannot be forged)")
        b.send(SEND, s("ozel") + s("Derya") + s("1"))
        check(not of_type(d.drain(), EVENT), "targeted send to a non-participant is not delivered")

        b.send(SET, s("_dosya/9") + s("{}"))
        check(not of_type(a.drain(), STATEKEY), "a client cannot write a server key with the '_' prefix")
        b.send(SET, s("k") + s("x" * 60001))
        check(not of_type(a.drain(), STATEKEY), "a value larger than 60,000 bytes is dropped")
        b.send(SET, s("a" * 129) + s("1"))
        check(not of_type(a.drain(), STATEKEY), "a 129 character key is dropped")

        # last writer wins (server order)
        b.send(SET, s("yaris") + s('"b"')); time.sleep(0.05); c.send(SET, s("yaris") + s('"c"'))
        vals = [R(m) for m in of_type(a.drain(), STATEKEY)]
        last = [(r.str(), r.str()) for r in vals][-1]
        check(last == ("yaris", '"c"'), "concurrent writes: last writer in server processing order wins")

        # event storm: 60/s per person
        time.sleep(1.2)
        for i in range(90):
            b.send(SEND, s("f") + s("") + s(str(i)))
        n = len(of_type(a.drain(0.6), EVENT))
        check(60 <= n < 90, f"rate limit applies in an event storm (90 sent, {n} arrived)")
        c.drain(); b.drain()

        # total state limit (2 MiB)
        time.sleep(1.2)
        for i in range(36):
            b.send(SET, s(f"buyuk{i}") + s("y" * 59000))
        errs = [R(m).str() for m in of_type(b.drain(0.6), ERROR)]
        check(any("dolu" in e for e in errs), "'full' error at the 2 MiB state limit")
        a.drain(); c.drain()
        time.sleep(1.2)
        b.send(CLEAR_PREFIX, s("buyuk")); a.drain(); b.drain(); c.drain()

        # permission: a participant cannot stop
        b.send(STOP)
        check("bitirebilir" in R(b.recv_type(ERROR)).str(), "an ordinary participant cannot end the activity")

        # connection drop: host handover, the reconnecting one gets a snapshot
        a.close()
        st = status(of_type(b.drain(0.8), STATUS)[-1])
        check(st["host"] == "Banu" and "Ali" not in st["parts"], "the next participant replaces a disconnected host")
        a = Client("Ali")
        a.send(JOIN)
        check(snapshot(a.recv_type(SNAPSHOT)).get("slayt") == "3", "a reconnecting participant gets the state of the same session")
        a.drain(); b.drain(); c.drain()

        # persistent key
        a.send(SET, s("kalici/rekor") + s("7")); a.drain()
        b.send(STOP); a.drain(); b.drain(); c.drain()
        tsv = os.path.join(DATA, "activity-data", "demo.tsv")
        check(os.path.exists(tsv), "a kalici/ key is written under activity-data/ when the session ends")
        a.send(START, s("v4"))
        check(snapshot(a.recv_type(SNAPSHOT)) == {}, "another activity does not see this data")
        a.send(STOP); a.drain(); b.drain()

        # persistence across restart
        for cl in (a, b, c, d):
            cl.close()
        stop_server(srv)
        srv = start_server()
        a = Client("Ali")
        a.send(START, s("demo"))
        check(snapshot(a.recv_type(SNAPSHOT)).get("kalici/rekor") == "7", "persistent data survives a server restart")

        # fix 1: persistent data that cannot be written while the session ends is not lost
        tmp = os.path.join(DATA, "activity-data", "demo.tsv.tmp")
        os.makedirs(os.path.join(tmp, "engel"))        # temporary file cannot be opened (full folder) -> write fails
        a.send(SET, s("kalici/rekor") + s("8")); a.drain()
        a.send(STOP); a.drain()
        with open(tsv) as f:
            check("\t7\n" in f.read(), "the old file is not damaged when a write fails")
        a.send(START, s("demo"))
        check(snapshot(a.recv_type(SNAPSHOT)).get("kalici/rekor") == "8", "unwritten data comes from memory in a new session")
        a.send(STOP); a.drain()
        shutil.rmtree(tmp)
        for _ in range(80):
            with open(tsv) as f:
                if "\t8\n" in f.read():
                    break
            time.sleep(0.1)
        with open(tsv) as f:
            check("\t8\n" in f.read(), "pending data is written when the disk recovers")

        # fix 3: a departed starter cannot end the session
        b = Client("Banu")
        a.send(START, s("demo")); a.drain(); b.drain()
        b.send(JOIN); b.drain(); a.drain()
        a.send(LEAVE); a.drain(); b.drain()
        a.send(STOP)
        check("bitirebilir" in R(a.recv_type(ERROR)).str(), "a starter who left cannot end the activity")
        b.send(STOP)
        check(status(b.recv_type(STATUS))["active"] == 0, "the new host can end it")
        b.close()

        # fix 2: a package with an unreadable subfolder is not published half
        if os.geteuid() != 0:
            d_ = make_pkg("yarim", "name = Yarim\n", {"main.qml": qml, "kapali/x.txt": b"1"})
            os.chmod(os.path.join(d_, "kapali"), 0)
            try:
                check("yarim" not in catalog(a), "a package with a traversal error is rejected")
            finally:
                os.chmod(os.path.join(d_, "kapali"), 0o755)
        a.close()

        # iteration 15.2 C: activities_allow — a package not listed is invisible, cannot be started or downloaded; its folder is not deleted
        stop_server(srv)
        srv = start_server("demo, v4")
        a = Client("Ali")
        cat = catalog(a)
        check("demo" in cat and "v4" in cat and "yarim" not in cat, f"allowlist: only allowed packages are listed ({sorted(cat)})")
        make_pkg("gizli", "name = Gizli\n", {"main.qml": qml})
        time.sleep(1.2)   # list rate limit (1/s)
        check("gizli" not in catalog(a), "allowlist: a disallowed package added later does not appear")
        a.send(START, s("gizli"))
        check("etkin değil" in R(a.recv_type(ERROR)).str(), "allowlist: a disallowed activity cannot be started")
        a.send(MANIFEST_REQ, s("gizli"))
        check("bulunamadı" in R(a.recv_type(ERROR)).str(), "allowlist: the file list of a disallowed package cannot be downloaded")
        a.send(FILE_REQ, s("gizli") + s("main.qml") + struct.pack("<I", 0))
        a.send(START, s("demo"))
        check(snapshot(a.recv_type(SNAPSHOT)) is not None, "allowlist: an allowed activity starts")
        a.send(STOP); a.drain()
        check(os.path.isdir(os.path.join(DATA, "activities", "gizli")), "allowlist: the folder of a disallowed package was not deleted")
        a.close()
        stop_server(srv)
        srv = start_server("")   # empty value = no package (safe side)
        a = Client("Ali")
        check(len(catalog(a)) == 0, "allowlist: an empty list offers no package")
        a.close()
    finally:
        if srv.poll() is None:
            stop_server(srv)
    print("RESULT:", "ACTIVITY TESTS PASSED" if ok_all else "FAILED", f"(storage={STORAGE})")
    sys.exit(0 if ok_all else 1)


main()
