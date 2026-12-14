#!/usr/bin/env python3
"""Real Sona.exe + local GitHub imitation (127.0.0.1 only). Isolated profile, offscreen, silent audio backend.

If it is not a test key build only the "fail closed" scenario runs (no request must be made).
If SONA_SHOT_DIR is given the TR/EN screenshot of the update page (offscreen window) is saved.
"""
import argparse
import ctypes
import ctypes.wintypes as wt
import http.server
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading
import time

from common import check, done, make_release, rel, write_tree

ap = argparse.ArgumentParser()
ap.add_argument("--exe", required=True)
ap.add_argument("--updater", required=True)
ap.add_argument("--keys", required=True)
ap.add_argument("--app", help="fake exe for the crashing new version (default: from the tests next to the updater)")
args = ap.parse_args()
EXE, UPDATER = pathlib.Path(args.exe), pathlib.Path(args.updater)
APP = pathlib.Path(args.app) if args.app else EXE.parent / "update_fixture_app.exe"
TEST_BUILD = (pathlib.Path(args.keys) / "test.pem").exists()
WORK = pathlib.Path(tempfile.mkdtemp(prefix="sona-upd-cli-"))


class Server:
    def __init__(self):
        self.mode, self.files, self.requests = "none", {}, []
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def send(self, code, body=b"", headers=()):
                self.send_response(code)
                for k, v in headers:
                    self.send_header(k, v)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                outer.requests.append((self.path, {k.lower(): v for k, v in self.headers.items()}))
                m = outer.mode
                if m == "hang":
                    time.sleep(8)
                    return
                if m == "ratelimit":
                    return self.send(403, b"{}", [("Retry-After", "7200"), ("x-ratelimit-remaining", "0")])
                if self.path.startswith("/repos/test/sona/releases"):
                    if m == "none":
                        return self.send(404, b"{}")
                    if self.headers.get("If-None-Match") == '"v1"':
                        return self.send(304)
                    assets = [{"name": n, "browser_download_url": f"{outer.url}/dl/{n}"} for n in outer.files]
                    release = {"draft": False, "html_url": outer.url + "/page", "assets": assets}
                    return self.send(200, json.dumps(release).encode(), [("ETag", '"v1"')])
                name = self.path.rsplit("/", 1)[-1]
                if name in outer.files:
                    body = outer.files[name]
                    if m == "truncated" and name.endswith(".zip"):
                        self.send_response(200)
                        self.send_header("Content-Length", str(len(body)))
                        self.end_headers()
                        self.wfile.write(body[: len(body) // 2])
                        self.wfile.flush()
                        self.close_connection = True
                        return
                    return self.send(200, body)
                self.send(404)

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.httpd.daemon_threads = True
        self.url = f"http://127.0.0.1:{self.httpd.server_address[1]}"
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def serve(self, release, mode="ok"):
        self.mode, self.requests = mode, []
        self.files = {p.name: p.read_bytes() for p in (release["manifest"], release["sig"], release["zip"])}


SERVER = Server()
PROCS = []


def processes_under(folder):
    """Only processes running from this test's temporary install folder."""
    k = ctypes.WinDLL("kernel32")
    k.OpenProcess.restype = wt.HANDLE
    pids = (wt.DWORD * 4096)()
    used = wt.DWORD()
    ctypes.WinDLL("psapi").EnumProcesses(pids, ctypes.sizeof(pids), ctypes.byref(used))
    found = []
    for pid in pids[: used.value // 4]:
        h = k.OpenProcess(0x1000 | 0x0001, False, pid)
        if not h:
            continue
        buf = ctypes.create_unicode_buffer(1024)
        n = wt.DWORD(1024)
        if k.QueryFullProcessImageNameW(wt.HANDLE(h), 0, buf, ctypes.byref(n)) and \
                buf.value.lower().startswith(str(folder).lower() + "\\"):
            found.append((pid, h, pathlib.Path(buf.value).name))
        else:
            k.CloseHandle(wt.HANDLE(h))
    return found


def kill_under(folder):
    k = ctypes.WinDLL("kernel32")
    for _, h, _ in processes_under(folder):
        k.TerminateProcess(wt.HANDLE(h), 1)
        k.CloseHandle(wt.HANDLE(h))
    time.sleep(0.5)


class Case:
    def __init__(self, name, ini=None):
        self.root = WORK / name
        self.install = write_tree(self.root / "Sona", {"Sona.exe": EXE, "SonaUpdater.exe": UPDATER,
                                                       "marker.txt": "eski"})
        rel.write_file_list(self.install, "2.13.0", 1)
        for dll in EXE.parent.glob("*.dll"):
            shutil.copy(dll, self.install)
        self.profile = self.root / "profile"
        (self.profile / "Telsiz").mkdir(parents=True)
        self.ini = self.profile / "Telsiz" / "Telsiz.ini"
        lines = {"language": "tr", "testSentinel": "korunmali", **(ini or {})}
        self.ini.write_text("[ui]\n" + "".join(f"{k}={v}\n" for k, v in lines.items()) +
                            "[update]\nautoDownload=true\n", encoding="utf-8")
        self.log = self.root / "stderr.log"
        self.env = dict(os.environ, TELSIZ_PROFILE_DIR=str(self.profile), TELSIZ_NULL_AUDIO="1",
                        QT_QPA_PLATFORM="offscreen", QT_QPA_FONTDIR="C:/Windows/Fonts", QT_FORCE_STDERR_LOGGING="1", SONA_UPDATE_TEST_API=SERVER.url,
                        SONA_UPDATE_TEST_DELAY="1", SONA_UPDATE_TEST_TIMEOUT="3",
                        SONA_UPDATE_TEST_UPDATER_ARGS="--quiet --test-no-runonce --test-health-timeout=25")

    def start(self, **env):
        p = subprocess.Popen([str(self.install / "Sona.exe")], env=dict(self.env, **env), stdout=subprocess.DEVNULL,
                             stderr=open(self.log, "ab"))
        PROCS.append(p)
        return p

    def wait(self, cond, seconds=20):
        end = time.time() + seconds
        while time.time() < end:
            if cond():
                return True
            time.sleep(0.2)
        return False

    def text(self):
        return self.log.read_text("utf-8", "replace") if self.log.exists() else ""

    def journal(self):
        f = self.install / ".sona-update" / "journal.json"
        return f.read_text("utf-8") if f.exists() else ""

    def stop(self):
        kill_under(self.install)


FILES = {"Sona.exe": EXE, "SonaUpdater.exe": UPDATER, "marker.txt": "yeni"}


NEXT = 1000   # offered sequence: independent of the product's own SONA_RELEASE_SEQUENCE


def release_for(name, **kw):
    kw.setdefault("key", KEY)
    files = kw.pop("files", FILES)
    return make_release(WORK / "rel" / name, files, "9.0.0", NEXT, **kw)


# State numbers: UpdateManager::State
CHECKING, UPTODATE, AVAILABLE, DOWNLOADING, VERIFYING, READY, INSTALLING, ERROR = range(2, 10)


def state(n):
    return f"update: state {n}"


try:
    if not TEST_BUILD:
        c = Case("closed")
        SERVER.mode = "none"
        c.start()
        time.sleep(8)
        check("fail-closed: no request at all without a trust root", not SERVER.requests, SERVER.requests[:1])
        c.stop()
    else:
        KEY = rel.load_key(pathlib.Path(args.keys) / "test.pem")
        good = release_for("good")

        print("no release / up to date")
        c = Case("none")
        SERVER.mode, SERVER.requests = "none", []
        c.start()
        check("no update", c.wait(lambda: state(UPTODATE) in c.text()), c.text()[-400:])
        headers = SERVER.requests[0][1] if SERVER.requests else {}
        check("User-Agent, no credentials", headers.get("user-agent", "").startswith("Sona-Updater/")
              and "authorization" not in headers and "cookie" not in headers
              and headers.get("accept-language") == "en", headers)
        c.stop()

        print("verified download and ETag")
        c = Case("ready", {"testExtra": "1"})
        SERVER.serve(good)
        c.start(SONA_UPDATE_TEST_REPEAT="3")
        check("signed release downloaded and verified", c.wait(lambda: state(READY) in c.text()), c.text()[-600:])
        check("package in staging, installation unchanged", (c.install / ".sona-update" / "package.zip").exists()
              and (c.install / "marker.txt").read_text() == "eski")
        check("no installation without consent", state(INSTALLING) not in c.text())
        c.stop()
        c = Case("etag", {})
        c.ini.write_text("[ui]\nlanguage=tr\n", encoding="utf-8")
        SERVER.serve(good)
        c.start(SONA_UPDATE_TEST_REPEAT="2")
        check("If-None-Match for 304", c.wait(lambda: any(h.get("if-none-match") == '"v1"'
                                                         for _, h in SERVER.requests)), len(SERVER.requests))
        check("version still valid after 304", c.wait(lambda: c.text().count("-> available") >= 2, 10))
        c.stop()

        print("reddedilenler")
        bad = release_for("badsig", key=rel.new_key())
        c = Case("badsig")
        SERVER.serve(bad)
        c.start()
        check("an invalid signature is not offered", c.wait(lambda: state(UPTODATE) in c.text())
              and state(AVAILABLE) not in c.text() and "bad-signature" in c.text(), c.text()[-400:])
        check("the package was never requested", not any(p.endswith(".zip") for p, _ in SERVER.requests))
        c.stop()

        for mode, want in (("ratelimit", "rate-limit"), ("hang", "timeout")):
            c = Case(mode)
            SERVER.serve(good, mode)
            c.start()
            check(f"{mode}: silent error", c.wait(lambda: f"({want})" in c.text(), 20) and state(ERROR) not in c.text(),
                  c.text()[-400:])
            time.sleep(2)
            check(f"{mode}: no continuous retrying", len(SERVER.requests) == 1, len(SERVER.requests))
            c.stop()

        c = Case("truncated")
        SERVER.serve(good, "truncated")
        c.start()
        check("a half download fails", c.wait(lambda: state(ERROR) in c.text()), c.text()[-400:])
        staging = c.install / ".sona-update"
        check("half file cleaned up", not list(staging.glob("package.zip*")), list(staging.glob("*")))
        c.stop()

        print("end to end: download → updater → new version → health confirmation")
        c = Case("e2e")
        SERVER.serve(good)
        first = c.start(SONA_UPDATE_TEST_INSTALL="1")
        check("old Sona exited normally", c.wait(lambda: first.poll() == 0, 40), first.poll())
        SERVER.mode = "none"
        check("installation committed", c.wait(lambda: '"COMMITTED"' in c.journal(), 50), c.journal()[:200])
        check("new files installed", (c.install / "marker.txt").read_text() == "yeni")
        check("user settings kept", "testSentinel=korunmali" in c.ini.read_text("utf-8"))
        running = [n for _, _, n in processes_under(c.install)]
        check("new Sona running", "Sona.exe" in running, running)
        again = c.start()
        check("single instance: a second start exits immediately", c.wait(lambda: again.poll() == 0, 15), again.poll())
        c.stop()

        if APP.exists():
            print("new version does not start: rollback and no loop")
            crash = release_for("crash", files={"Sona.exe": APP, "SonaUpdater.exe": UPDATER, "marker.txt": "yeni",
                                                "behavior.txt": "crash"})
            c = Case("rollback")
            SERVER.serve(crash)
            c.start(SONA_UPDATE_TEST_INSTALL="1")
            check("rolled back", c.wait(lambda: '"ROLLED_BACK"' in c.journal(), 50), c.journal()[:200])
            check("old files", (c.install / "marker.txt").read_text() == "eski"
                  and (c.install / "Sona.exe").stat().st_size == EXE.stat().st_size)
            check("failed sequence recorded",
                  c.wait(lambda: f"failedSequence={NEXT}" in c.ini.read_text("utf-8"), 30), c.ini.read_text("utf-8"))
            c.stop()
            c.log.unlink(missing_ok=True)
            SERVER.serve(crash)
            c.start(SONA_UPDATE_TEST_INSTALL="1")
            # checked recently: the automatic check is postponed
            time.sleep(5)
            check("no reinstall loop", state(INSTALLING) not in c.text(), c.text()[-300:])
            c.stop()

        shots = os.environ.get("SONA_SHOT_DIR")
        if shots:
            for lang in ("tr", "en"):
                c = Case("shot" + lang, {"language": lang})
                SERVER.serve(good)
                out = pathlib.Path(shots) / f"update-{lang}.png"
                p = c.start(TELSIZ_UI="settings:6", TELSIZ_UI_DELAY="4000", TELSIZ_SCREENSHOT=str(out),
                            TELSIZ_SCREENSHOT_DELAY="7000")
                check(f"screenshot {lang}", c.wait(lambda: p.poll() is not None, 25) and out.exists())
                c.stop()
finally:
    kill_under(WORK)
    for p in PROCS:
        if p.poll() is None:
            p.kill()
    SERVER.httpd.shutdown()
    time.sleep(1)
    shutil.rmtree(WORK, ignore_errors=True)
done()
