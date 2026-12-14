#!/usr/bin/env python3
"""server/install.sh end to end in an isolated prefix (Linux, no root, no system changes).

    python3 tests/install_setup.py <telsiz-server binary>

Covers: first-run questions, owner provisioning, administrator login, secrecy of passwords, file permissions,
the .sona connection file, repeated runs and an interrupted first run."""
import hashlib, json, os, pty, select, shutil, signal, socket, stat, struct, subprocess, sys, tempfile, time

from sona_client import Keys, connect

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.abspath(sys.argv[1])
SERVER_PW = "srv pass&|/\\ \"q\" $HOME"
ADMIN_PW = "adm 'x' \"y\" $(id) `z` \\n ;&|<> %s"
fails = []


def check(cond, msg):
    print(("  OK   " if cond else "  FAIL ") + msg, flush=True)
    if not cond:
        fails.append(msg)


def s(x):
    b = x.encode()
    return struct.pack("<H", len(b)) + b


def free_port():
    with socket.socket() as k:
        k.bind(("127.0.0.1", 0))
        return k.getsockname()[1]


def install(prefix, stdin="", env_extra=None, args=()):
    env = {k: v for k, v in os.environ.items() if not k.startswith(("SONA_", "SUDO_"))}
    env.update(SONA_ROOT=prefix, SONA_SKIP_SYSTEM="1", SONA_PREBUILT=BIN, HOME=os.path.join(prefix, "home"))
    env.update(env_extra or {})
    os.makedirs(env["HOME"], exist_ok=True)
    return subprocess.run(["bash", os.path.join(ROOT, "server", "install.sh"), *args], input=stdin, env=env,
                          capture_output=True, text=True, timeout=120, start_new_session=True)   # no controlling terminal


def access_password(prefix):
    for line in read(os.path.join(prefix, "etc", "telsiz", "server.conf")).decode().splitlines():
        if line.startswith("password = "):
            return line[len("password = "):]
    return ""


def install_on_terminal(prefix, answers, reply):
    """Runs the installer under a real pseudo terminal with stdout/stderr redirected to a log: returns (rc, screen, log)."""
    home = os.path.join(prefix, "home")
    os.makedirs(home, exist_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("SONA_", "SUDO_"))}
    env.update(SONA_ROOT=prefix, SONA_SKIP_SYSTEM="1", SONA_PREBUILT=BIN, HOME=home, SONA_ASSUME_TTY="1")
    answers_path, log_path = os.path.join(prefix, "answers"), os.path.join(prefix, "install.log")
    with open(answers_path, "w") as f:
        f.write("\n".join(answers) + "\n")
    pid, fd = pty.fork()
    if pid == 0:
        os.set_inheritable(os.dup(0), True)   # keep the terminal open after 0, 1 and 2 are redirected
        os.dup2(os.open(answers_path, os.O_RDONLY), 0)
        out = os.open(log_path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        os.dup2(out, 1)
        os.dup2(out, 2)
        os.execvpe("bash", ["bash", os.path.join(ROOT, "server", "install.sh")], env)
    screen, sent, deadline = b"", False, time.time() + 120
    while time.time() < deadline:
        if select.select([fd], [], [], 1)[0]:
            try:
                chunk = os.read(fd, 4096)
            except OSError:
                break
            if not chunk:
                break
            screen += chunk
            if not sent and b"[y/N]" in screen:
                os.write(fd, reply)
                sent = True
    else:
        os.kill(pid, signal.SIGKILL)
    status = os.waitpid(pid, 0)[1]
    os.close(fd)
    return os.waitstatus_to_exitcode(status), screen.decode(errors="replace"), read(log_path).decode(errors="replace")


def read(path):
    with open(path, "rb") as f:
        return f.read()


def mode(path):
    return stat.S_IMODE(os.stat(path).st_mode)


class Conn:
    def __init__(self, port):
        self.t, self.buf = connect("127.0.0.1", port), b""

    def send(self, t, p=b""):
        self.t.sendall(struct.pack("<IH", 2 + len(p), t) + p)

    def recv_type(self, want, timeout=15):
        end = time.time() + timeout
        while time.time() < end:
            while len(self.buf) < 6 or len(self.buf) < 4 + struct.unpack_from("<I", self.buf)[0]:
                self.t.settimeout(max(0.05, end - time.time()))
                d = self.t.recv(1 << 20)
                if not d:
                    raise ConnectionError("closed")
                self.buf += d
            ln, t = struct.unpack_from("<IH", self.buf)
            body, self.buf = self.buf[6:4 + ln], self.buf[4 + ln:]
            if t == want:
                return body
        raise TimeoutError(want)


def admin_login(port, user, admin, pw):
    """Signs in as a normal user, then tries the administration panel. Returns True if accepted."""
    c = Conn(port)
    try:
        c.send(1, struct.pack("<H", 5) + s("install-test"))
        body = c.recv_type(100)
        proof = hashlib.sha256(body[:32] + hashlib.sha256(SERVER_PW.encode()).digest()).digest()
        c.send(2, s(user) + proof + hashlib.sha256(("device-" + user).encode()).digest())
        assert c.recv_type(101)[0] == 1, "server access rejected"
        Keys(c.recv_type(134))
        c.send(ADMIN_LOGIN, s(admin) + s(pw))
        return c.recv_type(ADMIN_STATE)[0] == 1
    finally:
        c.t.close()


def protocol_id(name):
    """Message number from common/Protocol.h."""
    import re
    text = open(os.path.join(ROOT, "common", "Protocol.h"), encoding="utf-8").read()
    m = re.search(r"\b%s\s*=\s*(\d+)" % name, text)
    if not m:
        raise SystemExit("message id not found: " + name)
    return int(m.group(1))


ADMIN_LOGIN, ADMIN_STATE = protocol_id("AdminLogin"), protocol_id("AdminState")

work = tempfile.mkdtemp(prefix="sona-install-")
try:
    port = free_port()
    print("--- first run, interactive")
    p = os.path.join(work, "a")
    answers = "\n".join(["My ../Server", "203.0.113.7", str(port),
                         SERVER_PW, "different", SERVER_PW, SERVER_PW,   # one mismatch first
                         "1",
                         "bad name!", "admin",
                         "short", ADMIN_PW, "mismatch", ADMIN_PW, ADMIN_PW]) + "\n"
    r = install(p, answers, {"SONA_ASSUME_TTY": "1"})
    out = r.stdout + r.stderr
    check(r.returncode == 0, "setup succeeds" + ("" if r.returncode == 0 else ": " + out[-800:]))
    etc, data = os.path.join(p, "etc", "telsiz"), os.path.join(p, "var", "lib", "telsiz")
    conf, admins = os.path.join(etc, "server.conf"), os.path.join(data, "admins.tsv")
    check("Provisioning       : Successful" in out and "Administrator role : Owner" in out, "owner provisioning reported")
    check("passwords do not match" in out.lower(), "mismatch is reported")
    check(ADMIN_PW not in out and SERVER_PW not in out, "no password in the setup output")
    check(("password = " + SERVER_PW).encode() in read(conf) and mode(conf) == 0o640, "server password stored, mode 640")
    rec = read(admins)
    check(rec.startswith(b"admin\towner\t") and ADMIN_PW.encode() not in rec and b"\t32768\t8\t1\t" in rec,
          "owner record: scrypt 32768/8/1, no plain text")
    check(mode(admins) == 0o600 and mode(os.path.join(etc, "tls.key")) == 0o600, "admins.tsv and tls.key are 0600")
    check(os.listdir(os.path.join(data, "activities")) == ["cizim"], "only the drawing board is bundled")
    check(not os.path.exists(os.path.join(etc, ".setup-incomplete")), "setup marked complete")

    files = [f for f in os.listdir(os.path.join(p, "home")) if f.endswith(".sona")]
    check(files == ["My-Server.sona"], "connection file with a safe name: %s" % files)
    raw = read(os.path.join(p, "home", files[0])).decode()
    desc = json.loads(raw)
    fp = subprocess.run([BIN, "-c", conf, "--fingerprint"], capture_output=True, text=True, timeout=30).stdout
    check(desc["format"] == "sona-connection" and desc["version"] == 1 and desc["host"] == "203.0.113.7"
          and desc["port"] == port and desc["trust"] == "pin" and desc["fingerprint"] in fp, "connection file content")
    check(set(desc) == {"format", "version", "name", "host", "port", "trust", "fingerprint"}
          and ADMIN_PW not in raw and SERVER_PW not in raw and "admin" not in raw, "no secrets in the connection file")

    print("--- second run")
    before = [read(x) for x in (conf, admins, os.path.join(etc, "tls.crt"), os.path.join(etc, "tls.key"))]
    r = install(p)
    check(r.returncode == 0 and "owner account already exists" in r.stdout, "update keeps the owner")
    check(before == [read(x) for x in (conf, admins, os.path.join(etc, "tls.crt"), os.path.join(etc, "tls.key"))],
          "configuration, accounts and certificate unchanged")
    again = subprocess.run([BIN, "-c", conf, "--admin-add", "admin"], input=ADMIN_PW + "\n", capture_output=True,
                           text=True, timeout=60)
    check(again.returncode != 0 and read(admins) == before[1], "an existing administrator is not overwritten")

    print("--- administrator login")
    log = open(os.path.join(work, "server.log"), "w")
    srv = subprocess.Popen([BIN, "-c", conf], stdout=log, stderr=subprocess.STDOUT)
    try:
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
                break
            except OSError:
                time.sleep(0.1)
        check(admin_login(port, "alice", "admin", ADMIN_PW), "correct password is accepted")
        check(not admin_login(port, "bob", "admin", ADMIN_PW + "x"), "wrong password is rejected")
        check(not admin_login(port, "carol", "carol", SERVER_PW), "the server password gives no administrator access")
    finally:
        srv.send_signal(signal.SIGTERM)
        srv.wait(timeout=15)
    check(ADMIN_PW not in open(os.path.join(work, "server.log")).read(), "no password in the server log")

    print("--- non-interactive, interrupted first run")
    p = os.path.join(work, "b")
    r = install(p, args=["--non-interactive"], env_extra={"SONA_PUBLIC_ADDRESS": "sona.example.com"})
    check(r.returncode != 0 and "SONA_ADMIN_PASSWORD_FILE" in r.stderr and not os.path.exists(os.path.join(p, "etc", "telsiz", "server.conf")),
          "missing password file stops before anything is written")
    secret = os.path.join(work, "admin.secret")
    with open(secret, "w") as f:
        f.write(ADMIN_PW + "\n")
    env = {"SONA_PUBLIC_ADDRESS": "sona.example.com", "SONA_ADMIN_PASSWORD_FILE": secret, "SONA_ADMIN_USER": "root!"}
    r = install(p, env_extra=env)
    check(r.returncode != 0 and "invalid administrator name" in r.stderr, "invalid administrator name is rejected")
    env["SONA_ADMIN_USER"] = "root"
    r = install(p, env_extra=env)
    check(r.returncode == 0 and ADMIN_PW not in r.stdout + r.stderr, "non-interactive setup succeeds without echoing secrets")
    conf_b = os.path.join(p, "etc", "telsiz", "server.conf")
    admins_b = os.path.join(p, "var", "lib", "telsiz", "admins.tsv")
    os.remove(admins_b)                                             # as if it had stopped before the owner step
    open(os.path.join(p, "etc", "telsiz", ".setup-incomplete"), "w").close()
    keep = read(conf_b)
    r = install(p, env_extra={"SONA_ADMIN_PASSWORD_FILE": secret, "SONA_ADMIN_USER": "root"})
    check(r.returncode == 0 and read(conf_b) == keep and read(admins_b).startswith(b"root\towner"),
          "a rerun finishes the interrupted setup and keeps the configuration")
    print("--- generated access password")
    p = os.path.join(work, "c")
    env = {"SONA_PUBLIC_ADDRESS": "sona.example.com", "SONA_ADMIN_PASSWORD_FILE": secret, "SONA_ADMIN_USER": "root"}
    r = install(p, env_extra=env, args=["--non-interactive"])
    generated = access_password(p)
    check(r.returncode == 0 and len(generated) >= 16 and generated not in r.stdout + r.stderr and "sudo grep" in r.stdout,
          "non-interactive: generated password is not printed, retrieval is explained")
    name = [f for f in os.listdir(os.path.join(p, "home")) if f.endswith(".sona")]
    check(name and generated.encode() not in read(os.path.join(p, "home", name[0])), "connection file has no password")

    for label, reply, shown in (("accepted", b"y\n", 1), ("declined", b"n\n", 0)):
        p = os.path.join(work, "d-" + label)
        rc, screen, log = install_on_terminal(p, ["", "203.0.113.7", str(port), "", "1", "admin", ADMIN_PW, ADMIN_PW], reply)
        generated = access_password(p)
        check(rc == 0 and generated and "[y/N]" in screen and screen.count(generated) == shown and generated not in log,
              "terminal, %s: shown %d time(s), never in redirected output" % (label, shown))
        check(ADMIN_PW not in screen + log, "terminal, %s: administrator password is never shown" % label)

    print("--- change the server password")
    fake = os.path.join(work, "fakebin")
    os.makedirs(fake)
    with open(os.path.join(fake, "systemctl"), "w") as f:
        f.write("#!/bin/sh\nexit 0\n")
    os.chmod(os.path.join(fake, "systemctl"), 0o755)
    new_pw = "new access pw |&/1"
    env = {k: v for k, v in os.environ.items() if not k.startswith(("SONA_", "SUDO_"))}
    env.update(SONA_ROOT=p, SONA_SKIP_SYSTEM="1", PATH=fake + os.pathsep + env["PATH"])
    r = subprocess.run(["bash", os.path.join(ROOT, "server", "telsiz-admin.sh"), "password"], input=(new_pw + "\n") * 2,
                       env=env, capture_output=True, text=True, timeout=60, start_new_session=True)
    conf_d = os.path.join(p, "etc", "telsiz", "server.conf")
    check(r.returncode == 0 and access_password(p) == new_pw and mode(conf_d) == 0o640 and new_pw not in r.stdout + r.stderr,
          "password change keeps mode 640 and prints nothing secret")
    check(os.listdir(os.path.join(p, "etc", "telsiz")).count("server.conf") == 1
          and not [f for f in os.listdir(os.path.join(p, "etc", "telsiz")) if f.startswith("server.conf.")],
          "no extra copy of the configuration is left")

    bad = subprocess.run([BIN, "-c", conf_b, "--export-connection", "-", "--address", "a b/../c"], capture_output=True,
                         text=True, timeout=30)
    check(bad.returncode != 0, "an invalid address is rejected")
finally:
    shutil.rmtree(work, ignore_errors=True)

print("RESULT: %s" % ("ALL PASSED" if not fails else "%d FAILED" % len(fails)))
sys.exit(1 if fails else 0)
