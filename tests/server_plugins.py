#!/usr/bin/env python3
"""Iteration 15.2.2 F: upload, install, enable/disable, update, remove plugins (activity packages) from the Admin Panel.
Starts the server itself; 127.0.0.1 only, synthetic packages. Malicious archives (Zip Slip, symbolic link,
executable, zip bomb, CRC/size mismatch, encrypted entry, duplicate path, SDK incompatibility) must be refused.

    python3 tests/server_plugins.py <telsiz-server> <port> <work_dir> [--storage file|sqlite]
"""
import hashlib, io, os, re, shutil, signal, socket, struct, subprocess, sys, time, zipfile
from sona_client import connect, ensure_cert, Keys

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), os.path.abspath(sys.argv[3])
STORAGE = sys.argv[sys.argv.index("--storage") + 1] if "--storage" in sys.argv else "file"
HOST, PASS = "127.0.0.1", "testpass"
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DATA = os.path.join(WORK, "data")
ACT = os.path.join(DATA, "activities")
CONF = os.path.join(WORK, "server.conf")
OWNER_PW, MOD_PW = "Cok-gizli-parola-1", "Moderator-parola-3"
ADMIN_LOGIN, ADMIN_REQ, ADMIN_STATE, ADMIN_RESULT = 41, 43, 136, 137
ACT_LIST, ACT_START, ACT_CATALOG, ERROR = 29, 30, 127, 112
ok_all = True


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


def check(cond, msg):
    global ok_all
    print(("  OK   " if cond else "  FAIL") + msg, flush=True)
    ok_all &= bool(cond)


class R:
    def __init__(self, b): self.b, self.p = b, 0
    def u8(self): v = self.b[self.p]; self.p += 1; return v
    def u16(self): v, = struct.unpack_from("<H", self.b, self.p); self.p += 2; return v
    def u32(self): v, = struct.unpack_from("<I", self.b, self.p); self.p += 4; return v
    def u64(self): v, = struct.unpack_from("<Q", self.b, self.p); self.p += 8; return v
    def str(self): n = self.u16(); v = self.b[self.p:self.p + n].decode(errors="replace"); self.p += n; return v


class Conn:
    def __init__(self):
        self.t = connect(HOST, PORT)
        self.buf = b""

    def send(self, t, p=b""): self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv(self, timeout=5):
        self.t.settimeout(timeout)
        while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
            d = self.t.recv(1 << 20)
            if not d: raise ConnectionError("connection closed")
            self.buf += d
        ln, t = struct.unpack_from("<IH", self.buf)
        body, self.buf = self.buf[6:4 + ln], self.buf[4 + ln:]
        return t, body

    def recv_type(self, want, timeout=5):
        want = want if isinstance(want, tuple) else (want,)
        end = time.time() + timeout
        while time.time() < end:
            try:
                t, b = self.recv(max(0.05, end - time.time()))
            except socket.timeout:
                break
            if t in want: return t, b
        raise TimeoutError(str(want))

    def close(self):
        try: self.t.close()
        except OSError: pass


class Client(Conn):
    def __init__(self, name):
        super().__init__()
        self.req = 0
        self.send(1, struct.pack("<H", 5) + s("plugin-test"))
        _, body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + hashlib.sha256(("cihaz-" + name).encode()).digest())
        r = R(self.recv_type(101)[1])
        assert r.u8() == 1, "login rejected"
        r.str(); self.uid = r.u32(); r.u64()
        self.keys = Keys(self.recv_type(134)[1])

    def admin_login(self, name, pw):
        self.send(ADMIN_LOGIN, s(name) + s(pw))
        r = R(self.recv_type(ADMIN_STATE, 10)[1])
        return r.u8() == 1

    def adm(self, op, **kw):
        self.req += 1
        p = struct.pack("<I", self.req) + s(op) + struct.pack("<H", len(kw))
        for k, v in kw.items(): p += s(k) + s(str(v))
        self.send(ADMIN_REQ, p)
        r = R(self.recv_type(ADMIN_RESULT, 15)[1])
        r.u32()
        ok, msg = r.u8(), r.str()
        cols = [r.str() for _ in range(r.u16())]
        rows = [{c: r.str() for c in cols} for _ in range(r.u32())]
        return dict(ok=ok, msg=msg, rows=rows)

    def file_conn(self):
        f = Conn()
        f.send(214, struct.pack("<I", self.uid) + self.keys.file_token)
        f.recv_type(201)
        return f

    def catalog(self):
        time.sleep(1.1)   # the server answers a catalog request once per second per session
        self.send(ACT_LIST)
        r = R(self.recv_type(ACT_CATALOG)[1])
        out = {}
        for _ in range(r.u16()):
            i, n, d, ic, v = r.str(), r.str(), r.str(), r.str(), r.str(); r.u16(); r.u16()
            out[i] = v
        return out


def upload(c, name, data, key=None):
    """#plugin upload; returns (type, message): 206 done / 204 refused."""
    key = key or hashlib.sha1((name + str(time.time())).encode()).hexdigest()[:16]
    f = c.file_conn()
    try:
        f.send(202, s(key) + s(name) + struct.pack("<Q", len(data)) + struct.pack("<I", 0) + s("#eklenti") + s(""))
        t, b = f.recv_type((203, 204))
        r = R(b); r.str()
        if t == 204: return 204, r.str()
        off = r.u64()
        while off < len(data):
            piece = data[off:off + 256 * 1024]
            f.send(205, s(key) + struct.pack("<Q", off) + piece)
            off += len(piece)
        t, b = f.recv_type((206, 204), 20)
        r = R(b); r.str()
        return t, (str(r.u64()) if t == 206 else r.str())
    finally:
        f.close()


def staged(c, want=("ready", "failed"), timeout=15):
    end = time.time() + timeout
    while time.time() < end:
        r = c.adm("act.staged")
        if r["ok"] and r["rows"] and r["rows"][0]["state"] in want: return r["rows"][0]
        time.sleep(0.1)
    return None


def acts(c):
    return {r["id"]: r for r in c.adm("act.list")["rows"]}


CONF_TXT = "name = Örnek Etkinlik\ndescription = Test paketi\nicon = grid\nentry = main.qml\napi = 4\nversion = {ver}\nauthor = Test Yazar\n"


def make_zip(files, method=zipfile.ZIP_DEFLATED, raw=None):
    """files: [(name, bytes)]; raw: [(ZipInfo, bytes)] extra entries (with attributes)."""
    bio = io.BytesIO()
    with zipfile.ZipFile(bio, "w", method) as z:
        for n, d in files: z.writestr(n, d)
        for zi, d in raw or []: z.writestr(zi, d)
    return bio.getvalue()


def good_pkg(root="ornek", ver="1.0.0", qml=b"import QtQuick\nItem { }\n", method=zipfile.ZIP_DEFLATED, extra=()):
    files = [(f"{root}/activity.conf", CONF_TXT.format(ver=ver).encode()), (f"{root}/main.qml", qml),
             (f"{root}/img/logo.png", b"\x89PNG\r\n\x1a\n" + os.urandom(2000)), (f"{root}/data/x.json", b'{"a": 1}' * 200)]
    return make_zip(list(files) + list(extra), method)


def write_conf():
    with open(CONF, "w") as f:
        f.write(f"server_name = PluginTest\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 32\n"
                f"file_quota_mb = 256\nmax_file_mb = 64\ndata_dir = {DATA}\nchannels = genel\n"
                f"activities_allow = cizim, sunum\n" + ("storage = sqlite\n" if STORAGE == "sqlite" else ""))


def start_server():
    log = open(os.path.join(WORK, "server.log"), "a")
    ensure_cert(BIN, CONF)
    p = subprocess.Popen([BIN, "-c", CONF], stdout=log, stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            socket.create_connection((HOST, PORT), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.1)
    raise SystemExit("server did not start")


def stop_server(p):
    p.send_signal(signal.SIGTERM)
    p.wait(timeout=15)


def cli(*args, stdin=""):
    return subprocess.run([BIN, "-c", CONF, *args], input=stdin, capture_output=True, text=True, timeout=60)


# ------------------------------------------------------------------------------------------------ kurulum
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(ACT, exist_ok=True)
for d in ("cizim", "sunum"):   # default packages as install.sh does
    shutil.copytree(os.path.join(ROOT, "server", "activities" if d == "cizim" else os.path.join("optional", "presentation"), d), os.path.join(ACT, d))
write_conf()
check(cli("--admin-add", "root", "--role", "owner", stdin=OWNER_PW + "\n").returncode == 0, "owner account")
check(cli("--admin-add", "mod", "--role", "moderator", stdin=MOD_PW + "\n").returncode == 0, "moderator account")

# is the SDK version the same in client and server
api_client = re.search(r"kActivityApiVersion = (\d+)", open(os.path.join(ROOT, "client/src/app/ActivityManager.h"), encoding="utf-8").read())
api_server = re.search(r"kKnownActivityApi = (\d+)", open(os.path.join(ROOT, "server/src/PluginPackage.h"), encoding="utf-8").read())
check(api_client and api_server and api_client.group(1) == api_server.group(1), "client/server activity API version equal")

srv = start_server()
try:
    sfx = str(int(time.time()) % 100000)
    own = Client("Sahip" + sfx)
    check(own.admin_login("root", OWNER_PW), "owner admin session")
    mod = Client("Mod" + sfx)
    check(mod.admin_login("mod", MOD_PW), "moderator admin session")
    usr = Client("Kullanici" + sfx)

    print("[yetki]")
    t, m = upload(usr, "ornek.zip", good_pkg())
    check(t == 204 and "owner" in m, f"a non-administrator cannot upload ({m})")
    t, m = upload(mod, "ornek.zip", good_pkg())
    check(t == 204 and "owner" in m, "a moderator cannot upload")
    check(not mod.adm("act.install", confirm=1)["ok"], "a moderator cannot install")
    check(not mod.adm("act.enable", id="cizim")["ok"], "a moderator cannot enable or disable")
    check(not mod.adm("act.remove", id="cizim", confirm=1)["ok"], "a moderator cannot remove")

    print("[valid package: upload, validate, install (disabled), enable]")
    t, m = upload(own, "ornek.zip", good_pkg())
    check(t == 206, f"upload completed ({m})")
    st = staged(own)
    check(st and st["state"] == "ready", f"validated ({st and st['error']})")
    v1 = st["version"] if st else ""
    check(st and st["id"] == "ornek" and st["files"] == "4" and st["label"] == "1.0.0" and st["author"] == "Test Yazar"
          and st["api"] == "4" and re.fullmatch(r"[0-9a-f]{16}", v1) and st["update"] == "0", "summary: id, files, version, author, api, content digest")
    check(not os.path.exists(os.path.join(ACT, "ornek")), "not installed before confirmation")
    check(not own.adm("act.install")["ok"], "unconfirmed install rejected")
    r = own.adm("act.install", confirm=1)
    check(r["ok"] and "kapalı" in r["msg"], f"kuruldu ({r['msg']})")
    a = acts(own)
    check("ornek" in a and a["ornek"]["allowed"] == "0" and a["ornek"]["trusted"] == "1" and a["ornek"]["origin"] == "uploaded"
          and a["ornek"]["installed_by"] == "root" and a["ornek"]["version"] == v1, "in the list: disabled, trusted, uploaded, installer")
    check("ornek" not in usr.catalog(), "a disabled package is not in the catalogue")
    usr.send(ACT_START, s("ornek"))
    _, b = usr.recv_type(ERROR)
    check("etkin değil" in R(b).str(), "a disabled package cannot be started")
    r = own.adm("act.enable", id="ornek")
    check(r["ok"], f"enabled ({r['msg']})")
    cat = usr.catalog()
    check(cat.get("ornek") == v1, "enabled package in the catalogue, same content digest (client trust is bound to it)")
    check("ornek" in open(CONF).read(), "enabled list written to server.conf")

    print("[update: same id, new version]")
    t, m = upload(own, "ornek.zip", good_pkg(ver="1.1.0", qml=b"import QtQuick\nItem { width: 2 }\n", method=zipfile.ZIP_STORED))
    st = staged(own)
    check(st and st["state"] == "ready" and st["update"] == "1" and st["old_version"] == v1 and st["old_label"] == "1.0.0"
          and st["label"] == "1.1.0", "update summary: old/new version (uncompressed ZIP)")
    v2 = st["version"] if st else ""
    check(v2 and v2 != v1, "new content digest differs (the client asks for trust again)")
    r = own.adm("act.install", confirm=1)
    check(r["ok"] and "Güncellendi" in r["msg"], "updated")
    a = acts(own)
    check(a["ornek"]["version"] == v2 and a["ornek"]["label"] == "1.1.0" and a["ornek"]["allowed"] == "0", "new version installed and DISABLED again")
    own.adm("act.enable", id="ornek")

    print("[a failed update keeps the old package]")
    t, m = upload(own, "ornek.zip", make_zip([("ornek/activity.conf", b"name=x\n"), ("ornek/../../kacak.qml", b"x"), ("ornek/main.qml", b"x")]))
    st = staged(own)
    check(st and st["state"] == "failed" and "Güvensiz" in st["error"], f"path traversal rejected ({st and st['error']})")
    a = acts(own)
    check(a["ornek"]["version"] == v2 and a["ornek"]["allowed"] == "1", "old package and its enabled state kept")
    check(not os.path.exists(os.path.join(DATA, "kacak.qml")) and not os.path.exists(os.path.join(WORK, "kacak.qml")), "no file written outside")

    print("[malicious / broken packages]")
    symlink = zipfile.ZipInfo("kotu/link.qml"); symlink.create_system = 3; symlink.external_attr = (0o120777 << 16)
    big = zipfile.ZipInfo("kotu/buyuk.json"); big.compress_type = zipfile.ZIP_DEFLATED
    base = [("kotu/activity.conf", CONF_TXT.format(ver="1").encode()), ("kotu/main.qml", b"import QtQuick\nItem {}\n")]
    cases = [
        ("mutlak yol", make_zip(base + [("/etc/kotu.qml", b"x")]), "Güvensiz"),
        ("backslash", make_zip(base + [("kotu\\x.qml", b"x")]), "Güvensiz"),
        ("symbolic link", make_zip(base, raw=[(symlink, b"/etc/passwd")]), "Sembolik"),
        ("DLL", make_zip(base + [("kotu/x.dll", b"MZ")]), "İzin verilmeyen"),
        ("EXE", make_zip(base + [("kotu/a.exe", b"MZ")]), "İzin verilmeyen"),
        ("SO", make_zip(base + [("kotu/lib.so", b"\x7fELF")]), "İzin verilmeyen"),
        ("shell script", make_zip(base + [("kotu/run.sh", b"#!/bin/sh\n")]), "İzin verilmeyen"),
        ("file over 8 MB", make_zip(base, raw=[(big, b"\0" * (9 << 20))]), "8 MB"),
        ("too many files", make_zip(base + [(f"kotu/d/{i}.json", b"{}") for i in range(300)]), "en çok"),
        ("yinelenen yol (harf)", make_zip(base + [("kotu/A.qml", b"x"), ("kotu/a.qml", b"y")]), "Yinelenen"),
        ("no activity.conf", make_zip([("kotu/main.qml", b"x")]), "activity.conf"),
        ("no entry file", make_zip([("kotu/activity.conf", b"entry = yok.qml\n"), ("kotu/main.qml", b"x")]), "Giriş dosyası"),
        ("SDK uyumsuz", make_zip([("kotu/activity.conf", b"api = 99\n"), ("kotu/main.qml", b"x")]), "SDK uyumsuz"),
        ("invalid id", make_zip([("Kotu Ad/activity.conf", b"x=1\n"), ("Kotu Ad/main.qml", b"x")]), "Geçersiz etkinlik kimliği"),
        ("not a ZIP", b"not an archive at all" * 10, "ZIP"),
        ("truncated archive", good_pkg(root="kotu")[:-40], "merkez dizini"),
    ]
    # declared size small, real data large (decompression bomb): lower usize in the central directory to 10
    z = bytearray(good_pkg(root="kotu"))
    cd = z.rfind(b"PK\x01\x02kotu/data/x.json"[:4])
    i = z.find(b"PK\x01\x02")
    while i >= 0:
        nlen = struct.unpack_from("<H", z, i + 28)[0]
        if z[i + 46:i + 46 + nlen] == b"kotu/data/x.json": struct.pack_into("<I", z, i + 24, 10)
        i = z.find(b"PK\x01\x02", i + 4)
    cases.append(("declared size exceeded", bytes(z), "boyutu aşıyor"))
    # CRC mismatch (a byte of uncompressed data is corrupted)
    z = bytearray(good_pkg(root="kotu", method=zipfile.ZIP_STORED))
    j = z.find(b'{"a": 1}')
    z[j] ^= 0xFF
    cases.append(("CRC mismatch", bytes(z), "CRC"))
    # encrypted entry flag
    z = bytearray(good_pkg(root="kotu"))
    i = z.find(b"PK\x01\x02")
    struct.pack_into("<H", z, i + 8, struct.unpack_from("<H", z, i + 8)[0] | 1)
    cases.append(("encrypted entry", bytes(z), "Şifreli"))
    for label, data, want in cases:
        t, m = upload(own, "kotu.zip", data)
        if t == 204:
            check(False, f"{label}: transfer rejected ({m})")
            continue
        st = staged(own)
        check(st and st["state"] == "failed" and want in st["error"], f"{label}: reddedildi ({st and st['error'][:90]})")
    check(not os.path.exists(os.path.join(ACT, "kotu")), "no bad package was installed")
    check(not own.adm("act.install", confirm=1)["ok"], "a failed stage cannot be installed")
    leftovers = [n for n in os.listdir(os.path.join(ACT, ".staging")) if n.startswith("pkg-")] if os.path.isdir(os.path.join(ACT, ".staging")) else []
    check(not leftovers, f"no half-extracted folder left ({leftovers})")

    print("[transfer cancel]")
    f = own.file_conn()
    data = good_pkg(root="iptal")
    f.send(202, s("iptal1") + s("iptal.zip") + struct.pack("<Q", len(data)) + struct.pack("<I", 0) + s("#eklenti") + s(""))
    f.recv_type((203, 204))
    f.send(205, s("iptal1") + struct.pack("<Q", 0) + data[:100])
    f.close()
    time.sleep(0.5)
    check(not os.path.exists(os.path.join(ACT, "iptal")) and own.adm("overview")["ok"], "an interrupted upload was not installed, server running")

    print("[removal: data kept, tombstone]")
    os.makedirs(os.path.join(DATA, "activity-data"), exist_ok=True)
    with open(os.path.join(DATA, "activity-data", "ornek.tsv"), "w") as fh: fh.write("rekor\t5\n")
    check(not own.adm("act.remove", id="ornek")["ok"], "unconfirmed removal rejected")
    r = own.adm("act.remove", id="cizim", confirm=1)
    check(not r["ok"] and "Varsayılan" in r["msg"], "the default activity cannot be removed")
    r = own.adm("act.remove", id="ornek", confirm=1)
    check(r["ok"] and "korundu" in r["msg"], f"removed ({r['msg']})")
    check(not os.path.exists(os.path.join(ACT, "ornek")), "package folder deleted")
    check(os.path.exists(os.path.join(DATA, "activity-data", "ornek.tsv")), "stored data kept")
    check("ornek" not in acts(own) and "ornek" not in usr.catalog(), "not in the list or the catalogue")
    check("ornek" not in open(CONF).read().split("activities_allow")[1].split("\n")[0], "removed from the enabled list")

    print("[disable persistence + restart + install.sh-like copy]")
    r = own.adm("act.disable", id="sunum")
    check(r["ok"], "sunum disabled")
    for c in (own, mod, usr): c.close()
finally:
    stop_server(srv)

# install.sh does not copy a folder that does not ship with the package; a folder put back by hand must still stay hidden by the tombstone
shutil.copytree(os.path.join(ROOT, "server", "activities", "cizim"), os.path.join(ACT, "ornek"))
srv = start_server()
try:
    own = Client("Sahip2" + sfx)
    check(own.admin_login("root", OWNER_PW), "owner after restart")
    a = acts(own)
    check("ornek" not in a, "the removed package did not come back after restart/copy")
    check(a.get("sunum", {}).get("allowed") == "0" and a.get("cizim", {}).get("allowed") == "1", "enabled/disabled state persisted")
    shutil.rmtree(os.path.join(ACT, "ornek"))
    t, m = upload(own, "ornek.zip", good_pkg(ver="2.0.0"))
    st = staged(own)
    r = own.adm("act.install", confirm=1)
    check(st and st["state"] == "ready" and r["ok"] and "ornek" in acts(own), "the same id could be installed again (tombstone cleared)")
    check(own.adm("act.enable", id="sunum")["ok"], "sunum enabled again")
    own.close()
finally:
    stop_server(srv)

print(("PLUGIN MANAGEMENT TEST PASSED" if ok_all else "PLUGIN MANAGEMENT TEST FAILED") + f" ({STORAGE})")
sys.exit(0 if ok_all else 1)
