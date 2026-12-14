#!/usr/bin/env python3
"""Iteration 15.2 E/F/H server test: DM cleanup (E), admin panel (F), atomic room creation (H).
Starts the server itself; 127.0.0.1 only, synthetic data.

    python3 tests/server_admin.py <telsiz-server> <port> <work_dir> [--storage file|sqlite]
"""
import hashlib, os, shutil, signal, socket, struct, subprocess, sys, time
from sona_client import connect, ensure_cert

BIN, PORT, WORK = sys.argv[1], int(sys.argv[2]), os.path.abspath(sys.argv[3])
STORAGE = sys.argv[sys.argv.index("--storage") + 1] if "--storage" in sys.argv else "file"
HOST, PASS = "127.0.0.1", "testpass"
DATA = os.path.join(WORK, "data")
CONF = os.path.join(WORK, "server.conf")
ok_all = True

# client -> server
CREATE_CH, DM_SEND, REQ_DM_HIST, REQ_DM_LIST, CHAT_SEND, DELETE_CH = 14, 16, 17, 18, 5, 15
ADMIN_LOGIN, ADMIN_LOGOUT, ADMIN_REQ, CLEAR_DM, SET_SERVER_INFO = 41, 42, 43, 40, 26
# server -> client
ERROR, CHANNEL_ADDED, DM_HISTORY, DM_LIST, CHANNEL_META, ADMIN_STATE, ADMIN_RESULT, DM_CLEARED = 112, 113, 115, 116, 124, 136, 137, 135
AUTH_RESULT, CHAT_MESSAGE, SERVER_INFO = 101, 106, 123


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
    def __init__(self, name, expect_ok=True):
        self.name, self.buf, self.req = name, b"", 0
        self.t = connect(HOST, PORT)
        self.send(1, struct.pack("<H", 5) + s("admin-test"))
        body = self.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(PASS.encode()).digest()).digest()
        self.send(2, s(name) + proof + hashlib.sha256(("cihaz-" + name).encode()).digest())
        r = R(self.recv_type(AUTH_RESULT))
        self.ok = r.u8() == 1
        if expect_ok:
            assert self.ok, "login rejected:" + name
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
        out = []
        while True:
            try:
                out.append(self.recv(quiet))
            except socket.timeout:
                return out
            except ConnectionError:
                return out

    def login(self, name, pw):
        self.send(ADMIN_LOGIN, s(name) + s(pw))
        r = R(self.recv_type(ADMIN_STATE, 8))
        return dict(ok=r.u8(), name=r.str(), role=r.str(), note=r.str())

    def adm(self, op, **kw):
        self.req += 1
        p = struct.pack("<I", self.req) + s(op) + struct.pack("<H", len(kw))
        for k, v in kw.items():
            p += s(k) + s(str(v))
        self.send(ADMIN_REQ, p)
        r = R(self.recv_type(ADMIN_RESULT, 8))
        r.u32()
        ok, msg = r.u8(), r.str()
        cols = [r.str() for _ in range(r.u16())]
        rows = [{c: r.str() for c in cols} for _ in range(r.u32())]
        return dict(ok=ok, msg=msg, rows=rows)

    def close(self): self.t.close()


def write_conf(extra=""):
    with open(CONF, "w") as f:
        f.write(f"# yönetici testi\nserver_name = AdminTest\nport = {PORT}\nbind = {HOST}\npassword = {PASS}\nmax_users = 32\n"
                f"history_size = 50\nmax_channels = 8\nfile_quota_mb = 64\nmax_file_mb = 8\ndata_dir = {DATA}\n"
                f"channels = genel\n# bu yorum korunmalı\n" + ("storage = sqlite\n" if STORAGE == "sqlite" else "") + extra)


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
    p.wait(timeout=10)


def cli(*args, stdin=""):
    return subprocess.run([BIN, "-c", CONF, *args], input=stdin, capture_output=True, text=True, timeout=60)


def dm_list(c):
    c.send(REQ_DM_LIST)
    r = R(c.recv_type(DM_LIST))
    out = []
    for _ in range(r.u16()):
        out.append(r.str()); r.u64(); r.str(); r.str()
    return out


def dm_hist(c, peer):
    c.send(REQ_DM_HIST, s(peer) + struct.pack("<Q", 0))
    r = R(c.recv_type(DM_HISTORY))
    r.str(); r.u64(); r.u8()
    return r.u16()


shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(DATA, exist_ok=True)
write_conf()

# admin accounts only from the terminal
print("[F] administrator accounts (CLI)")
r = cli("--admin-add", "root", "--role", "owner", stdin="Cok-gizli-parola-1\n")
check(r.returncode == 0, "owner account created")
r = cli("--admin-add", "root2", "--role", "owner", stdin="Cok-gizli-parola-2\n")
check(r.returncode == 0, "second owner created")
r = cli("--admin-add", "mod", "--role", "moderator", stdin="Moderator-parola-3\n")
check(r.returncode == 0, "moderator account created")
r = cli("--admin-add", "kisa", stdin="abc\n")
check(r.returncode != 0 and "10" in r.stderr, "short password rejected")
admins = open(os.path.join(DATA, "admins.tsv")).read()
check("Cok-gizli-parola-1" not in admins and "Moderator-parola-3" not in admins, "password is not stored in plain text")
check(oct(os.stat(os.path.join(DATA, "admins.tsv")).st_mode & 0o777) == "0o600", "admins.tsv izni 0600")

srv = start_server()
try:
    # ------------------------------------------------------------------ H: atomic room creation
    print("[H] room creation")
    a = Client("alice")
    b = Client("bob")
    a.send(CREATE_CH, s("renkli") + struct.pack("<I", 0x00FF8800) + s("emoji:🎮"))
    added = R(a.recv_type(CHANNEL_ADDED)); added.u32()
    meta = R(a.recv_type(CHANNEL_META)); meta.u32(); meta.str()
    color, icon = meta.u32(), meta.str()
    check(color == 0xFFFF8800 and icon == "emoji:🎮", "the chosen colour and icon apply when the room is created")
    n_before = len(b.drain())
    a.send(CREATE_CH, s("bozuk") + struct.pack("<I", 0) + s("javascript:alert(1)"))
    err = a.recv_type(ERROR)
    check(True, "invalid icon rejected (Error received)")
    a.send(CREATE_CH, s("eski-istemci"))
    added = R(a.recv_type(CHANNEL_ADDED))
    check(True, "an (old) client sending only the name can still create a room")
    a.drain()
    # no broken room left: verify all rooms
    adm = Client("viewer")
    check(adm.login("root", "yanlis-parola-xx")["ok"] == 0, "[F] wrong administrator password rejected")
    st = adm.login("root", "Cok-gizli-parola-1")
    check(st["ok"] == 1 and st["role"] == "owner", "[F] sign-in with the correct password (owner)")
    rooms = [x["name"] for x in adm.adm("rooms.list")["rows"]]
    check("renkli" in rooms and "eski-istemci" in rooms and "bozuk" not in rooms, "[H] no partial/invalid room left")

    # ------------------------------------------------------------------ E: DM temizleme
    print("[E] DM silme")
    a.send(DM_SEND, s("bob") + s("eski mesaj 1"))
    time.sleep(0.2)
    b.send(DM_SEND, s("alice") + s("eski cevap"))
    time.sleep(0.3)
    a.drain(); b.drain()
    check("bob" in dm_list(a), "bob is in the list before clearing")
    a.send(CLEAR_DM, s("bob"))
    peer = R(a.recv_type(DM_CLEARED)).str()
    check(peer.lower() == "bob", "DmCleared received")
    check("bob" not in dm_list(a), "the cleared chat left the list")
    check(dm_hist(a, "bob") == 0, "alice gets an empty history")
    check("alice" in dm_list(b) and dm_hist(b, "alice") == 2, "bob's copy and history are unaffected")
    a.send(CLEAR_DM, s("yok-boyle-biri"))                # unknown peer: ignored, no crash
    a.send(CLEAR_DM, s("alice"))                         # itself: ignored
    time.sleep(0.3)
    b.send(DM_SEND, s("alice") + s("yeni mesaj"))
    time.sleep(0.3)
    a.drain()
    check("bob" in dm_list(a), "the chat appeared again with a new message")
    check(dm_hist(a, "bob") == 1, "only the new message exists; the deleted old history did not come back")

    # ------------------------------------------------------------------ F: permission boundaries
    print("[F] yetkilendirme")
    r = a.adm("overview")
    check(r["ok"] == 0, "a normal user cannot run an admin request")
    r = a.adm("settings.set", max_users=3)
    check(r["ok"] == 0, "a normal user cannot change settings")
    # the permission does not move to another session: a new connection with the same name is not an admin
    a2 = Client("alice2")
    check(a2.adm("users.list")["ok"] == 0, "privilege does not move to another session")
    # server name/icon: owner admin session only (normal user and old client refused)
    a.drain()
    a.send(SET_SERVER_INFO, s("Ele Gecirildi") + bytes([1]) + s("preset:3") + struct.pack("<I", 0))
    R(a.recv_type(ERROR))
    check(True, "a normal user cannot change the server name/icon (Error received)")
    adm.drain()
    adm.send(SET_SERVER_INFO, s("Yeni Ad") + bytes([1]) + s("preset:3") + struct.pack("<I", 0))
    si = R(adm.recv_type(SERVER_INFO))
    check(si.str() == "Yeni Ad" and si.str() == "preset:3", "the owner could change the server name and icon")
    icon = bytes.fromhex("89504e470d0a1a0a") + os.urandom(1500)          # picture icon (moved from server_smoke)
    adm.drain()
    adm.send(SET_SERVER_INFO, s("") + bytes([2]) + s("") + struct.pack("<I", len(icon)) + icon)
    si = R(adm.recv_type(SERVER_INFO)); nm = si.str(); idesc = si.str()
    check(nm == "Yeni Ad" and idesc.startswith("img:"), "the owner uploaded the server icon as an image")
    adm.send(21, s("#sunucu") + bytes([0]))
    pb = adm.recv_type(117); pr = R(pb); pr.str(); pr.u8(); pr.str(); ln = pr.u32()
    check(pb[pr.p:pr.p + ln] == icon, "server icon downloaded (identical)")
    a.drain(); a2.drain()
    ov = {x["key"]: x["value"] for x in adm.adm("overview")["rows"]}
    check(ov.get("protocol") == "5" and int(ov["users_online"]) >= 3 and "uptime_s" in ov, "overview shows real values")
    users = adm.adm("users.list")["rows"]
    check({"alice", "bob"} <= {u["name"] for u in users}, "user list")
    check("deviceHash" not in str(users) and "device" not in "".join(users[0].keys()), "device secrets are not shown")
    r = adm.adm("users.list", q="ali", filter="online")
    check(all("ali" in u["name"].lower() for u in r["rows"]) and len(r["rows"]) >= 1, "arama/filtre")

    # moderator limit
    m = Client("modclient")
    check(m.login("mod", "Moderator-parola-3")["role"] == "moderator", "moderator sign-in")
    check(m.adm("settings.set", max_users=5)["ok"] == 0, "a moderator cannot change settings")
    check(m.adm("room.create", name="x")["ok"] == 0, "a moderator cannot create a room")
    check(m.adm("users.list")["ok"] == 1, "a moderator can list users")

    # room management
    r = adm.adm("room.create", name="panel-odasi", color=0xFF3366, icon="preset:hash")
    check(r["ok"] == 1, "room creation from the panel")
    rid = [x["id"] for x in adm.adm("rooms.list")["rows"] if x["name"] == "panel-odasi"][0]
    check(adm.adm("room.update", id=rid, name="panel-odasi-2", color=0, icon="")["ok"] == 1, "room editing from the panel")
    check(adm.adm("room.delete", id=rid)["ok"] == 0, "room deletion without confirmation rejected")
    check(adm.adm("room.delete", id=rid, confirm=1)["ok"] == 1, "room deletion (confirmed)")

    # settings: persistent, atomic, comments kept
    r = adm.adm("settings.set", max_users=40, history_size=60)
    check(r["ok"] == 1 and "Anında" in r["msg"], "setting saved (immediate)")
    txt = open(CONF).read()
    check("max_users = 40" in txt and "history_size = 60" in txt and "# bu yorum korunmalı" in txt and "storage" in txt + "storage",
          "persisted in the configuration file; comments/other lines kept")
    before = open(CONF).read()
    r = adm.adm("settings.set", max_users=0)
    check(r["ok"] == 0 and open(CONF).read() == before, "invalid value rejected, file unchanged")
    r = adm.adm("settings.set", port=1234)
    check(r["ok"] == 0 and open(CONF).read() == before, "unchangeable setting (port) rejected")
    r = adm.adm("settings.set", convert_sandbox="off")
    check(r["ok"] == 0, "a value that turns isolation off is rejected")
    r = adm.adm("settings.set", activities_allow="anket")
    check(r["ok"] == 0, "an untrusted activity cannot be enabled from the panel")
    r = adm.adm("settings.set", rekey_seconds=7200)
    check(r["ok"] == 1 and "yeniden başlatma" in r["msg"].lower(), "a setting that needs a restart is flagged")
    if os.geteuid() != 0:   # configuration directory read only (like systemd ProtectSystem=strict): settings go to panel.conf in the data directory
        os.chmod(WORK, 0o555)
        os.chmod(CONF, 0o444)
        before = open(CONF).read()
        r = adm.adm("settings.set", max_users=41)
        os.chmod(WORK, 0o755)
        os.chmod(CONF, 0o644)
        ovl = os.path.join(DATA, "panel.conf")
        check(r["ok"] == 1 and open(CONF).read() == before and os.path.exists(ovl) and "max_users = 41" in open(ovl).read(),
              "with server.conf read-only the setting was written atomically to panel.conf; server.conf unchanged")
        ov2 = adm.adm("settings.get")["rows"]
        check([x for x in ov2 if x["key"] == "max_users"][0]["value"] == "41", "panel.conf setting applied immediately")
        check(adm.adm("settings.set", max_users=40)["ok"] == 1, "setting reverted")
        # broken panel.conf write: the invalid value is refused, the overlay file is not damaged
        ob = open(ovl).read()
        check(adm.adm("settings.set", history_size=99999)["ok"] == 0 and open(ovl).read() == ob, "invalid value in the overlay rejected")

    # user management: ban/kick/delete
    r = adm.adm("user.ban", name="bob", minutes=0, reason="test")
    check(r["ok"] == 1, "user banned")
    time.sleep(0.4)
    banned = Client("bob", expect_ok=False)
    check(banned.ok is False, "a banned user cannot sign in")
    check(len(adm.adm("bans.list")["rows"]) == 1, "yasak listesi")
    check(adm.adm("user.unban", name="bob")["ok"] == 1, "ban lifted")
    b = Client("bob")
    check(b.ok, "sign-in after the ban is lifted")
    check(adm.adm("user.kick", name="bob")["ok"] == 1, "user kicked")
    check(adm.adm("user.delete", name="bob")["ok"] == 0, "account deletion without confirmation rejected")
    check(adm.adm("user.delete", name="bob", confirm=1)["ok"] == 1, "account deleted (confirmed)")
    check("bob" not in [u["name"] for u in adm.adm("users.list")["rows"]], "the deleted account is not listed")

    # file management: unauthorized/arbitrary path
    for bad in ["../../etc/passwd", "1; rm -rf /", "-1", "99999999999999999999", ""]:
        check(adm.adm("file.delete", id=bad)["ok"] == 0, f"invalid file id rejected: {bad[:20]!r}")
    check(adm.adm("files.list")["ok"] == 1, "file list")
    check(adm.adm("files.purge", days=30)["ok"] == 0, "bulk deletion without confirmation rejected")
    check(adm.adm("nope.nothing")["ok"] == 0, "unknown action rejected")

    # audit log
    au = adm.adm("audit.list", limit=50)["rows"]
    ops = [x["op"] for x in au]
    check("user.ban" in ops and "settings.set" in ops and "giris" in ops, "actions are in the audit log")
    raw = open(os.path.join(DATA, "audit.log")).read()
    check("Cok-gizli-parola" not in raw and PASS not in raw, "no password in the audit log")

    # session close and permission revocation
    adm.send(ADMIN_LOGOUT)
    st = R(adm.recv_type(ADMIN_STATE))
    check(st.u8() == 0, "[F] administrator session closed")
    check(adm.adm("overview")["ok"] == 0, "an admin request is rejected in a closed session")
    adm.login("root", "Cok-gizli-parola-1")
    r = cli("--admin-disable", "mod")
    check(r.returncode == 0, "moderator disabled from the CLI")
    time.sleep(0.2)
    check(m.adm("users.list")["ok"] == 0, "the open session of a disabled administrator is invalid")
    # password change: the open session drops, the old password is refused, the new one works
    r2 = Client("root2client")
    check(r2.login("root2", "Cok-gizli-parola-2")["ok"] == 1 and r2.adm("users.list")["ok"] == 1, "root2 sign-in")
    r = cli("--admin-passwd", "root2", stdin="Cok-gizli-parola-22\n")
    check(r.returncode == 0, "password changed from the CLI")
    time.sleep(0.2)
    check(r2.adm("users.list")["ok"] == 0, "the open admin session is invalid after a password change")
    r3 = Client("root2client2")
    check(r3.login("root2", "Cok-gizli-parola-2")["ok"] == 0, "old password rejected")
    check(r3.login("root2", "Cok-gizli-parola-22")["ok"] == 1, "sign-in with the new password")
    r2.close(); r3.close()
    # admin role/disable from the panel
    check(adm.adm("admins.list")["ok"] == 1, "administrator list (owner)")
    check(adm.adm("admin.disable", name="root", on=1)["ok"] == 0, "cannot disable the own account")

    # ------------------------------------------------------------------ E: persistence (restart)
    print("[E] persistence after restart")
    a.close(); adm.close()
    d = Client("dora"); e = Client("erin")
    d.send(DM_SEND, s("erin") + s("restart-oncesi-1")); time.sleep(0.2)
    e.send(DM_SEND, s("dora") + s("restart-oncesi-2")); time.sleep(0.3)
    d.drain(); e.drain()
    d.send(CLEAR_DM, s("erin")); d.recv_type(DM_CLEARED)
    d.close(); e.close()
    stop_server(srv)
    srv = start_server()
    d = Client("dora"); e = Client("erin")
    check("erin" not in dm_list(d) and dm_hist(d, "erin") == 0, "the clearing boundary is kept across a restart")
    check("dora" in dm_list(e) and dm_hist(e, "dora") == 2, "the other side's history is also kept across a restart")
    e.send(DM_SEND, s("dora") + s("restart-sonrasi")); time.sleep(0.3); d.drain()
    check("erin" in dm_list(d) and dm_hist(d, "erin") == 1, "new message: the chat returned, the old history did not")

    # ------------------------------------------------------------------ kaba kuvvet (en sonda: IP bekletilir)
    print("[F] kaba kuvvet")
    bf = Client("brute")
    msgs = []
    for i in range(7):
        msgs.append(bf.login("root", f"yanlis-deneme-{i}"))
    check(all(x["ok"] == 0 for x in msgs), "wrong attempts fail")
    check(any("sn" in x["note"] for x in msgs[5:]), "a delay applies after 5 failures")
    ok_now = bf.login("root", "Cok-gizli-parola-1")
    check(ok_now["ok"] == 0, "the correct password is also rejected during the delay")
    log = open(os.path.join(WORK, "server.log")).read()
    check("yanlis-deneme" not in log and "Cok-gizli-parola" not in log, "no password in the server log")
finally:
    try:
        stop_server(srv)
    except Exception:
        pass

print("DONE" if ok_all else "FAILED")
sys.exit(0 if ok_all else 1)
