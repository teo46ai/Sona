#!/usr/bin/env python3
"""SonaUpdater end to end (fake application): install, health, interruption, recovery, rollback, protection rules."""
import argparse
import os
import pathlib
import shutil
import stat
import subprocess
import sys
import threading
import tempfile
import time

from common import check, done, make_release, rel, write_tree

ap = argparse.ArgumentParser()
ap.add_argument("--updater", required=True)
ap.add_argument("--app", required=True)
ap.add_argument("--keys", required=True)
args = ap.parse_args()
if not (pathlib.Path(args.keys) / "test.pem").exists():
    print("SKIPPED: not a test-key build (-DTELSIZ_UPDATE_TEST_KEYS=ON)")
    sys.exit(77)

KEY = rel.load_key(pathlib.Path(args.keys) / "test.pem")
APP, UPDATER = pathlib.Path(args.app), pathlib.Path(args.updater)
WORK = pathlib.Path(tempfile.mkdtemp(prefix="sona-upd-e2e-"))
TOKEN = "0123456789abcdef" * 2

OLD = {"Sona.exe": APP, "SonaUpdater.exe": UPDATER, "behavior.txt": "healthy", "data/a.txt": "eski",
       "data/old.txt": "yalnız eskide"}
NEW = {"Sona.exe": APP, "SonaUpdater.exe": UPDATER, "behavior.txt": "healthy", "data/a.txt": "yeni",
       "data/new.txt": "yalnız yenide", "plugins/x/y.txt": "yeni klasör"}


def snapshot(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in sorted(root.rglob("*"))
            if p.is_file() and p.relative_to(root).parts[0] != ".sona-update"}


def setup(name, new=NEW, sequence=2, version="2.13.1", edit=None):
    """Installed old version + signed new version in staging."""
    install = write_tree(WORK / name / "Sona", OLD)
    rel.write_file_list(install, "2.13.0", 1)
    (install / "user.txt").write_text("kullanıcının dosyası")
    (install / "data" / "mine.txt").write_text("kullanıcının dosyası")
    r = make_release(WORK / name / "rel", new, version, sequence, KEY, edit=edit)
    staging = install / ".sona-update"
    (staging / "run").mkdir(parents=True)
    shutil.copy(r["zip"], staging / "package.zip")
    shutil.copy(r["manifest"], staging / "manifest.json")
    shutil.copy(r["sig"], staging / "manifest.sig")
    shutil.copy(UPDATER, staging / "run" / "SonaUpdater.exe")
    return install, staging


def run(staging, *extra, mode="--install", wait_parent=True):
    cmd = [str(staging / "run" / "SonaUpdater.exe"), mode, "--staging", str(staging), "--quiet",
           "--test-no-runonce", "--test-health-timeout=6"]
    parent = None
    if mode == "--install":
        parent = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(%s)" % (1 if wait_parent else 30)])
        cmd += ["--parent-pid", str(parent.pid), "--token", TOKEN, "--lang", "tr"]
    try:
        return subprocess.run(cmd + list(extra), timeout=60).returncode
    finally:
        if parent:
            parent.kill()
            parent.wait()


def launches(staging):
    time.sleep(0.5)
    f = staging / "launched.log"
    return f.read_text("utf-8", "replace") if f.exists() else ""


def state(staging):
    f = staging / "journal.json"
    return f.read_text("utf-8") if f.exists() else ""


print("successful update")
install, staging = setup("ok")
before = snapshot(install)
rc = run(staging)
after = snapshot(install)
check("exit 0", rc == 0, rc)
check("new files", after.get("data/a.txt") == b"yeni" and "data/new.txt" in after and "plugins/x/y.txt" in after)
check("a file of the old version only was removed", "data/old.txt" not in after)
check("user files are kept", after.get("user.txt") == before["user.txt"] and "data/mine.txt" in after)
check("health argument", "--update-health=" + TOKEN in launches(staging))
check("COMMITTED", '"COMMITTED"' in state(staging))
check("staging temizlendi", not (staging / "package.zip").exists() and not (staging / "backup").exists()
      and not (staging / "new").exists())


print("journal briefly held open by another reader (antivirus, indexer)")
install, staging = setup("held")
(staging / "journal.json").write_text('{"state":"COMMITTED","version":"2.13.0","sequence":1,"attempts":0,'
                                      '"old":[],"new":[]}', encoding="utf-8")
held = open(staging / "journal.json", "rb")   # no delete sharing: the replace fails until this is closed
release = threading.Timer(3, held.close)
release.start()
rc = run(staging)
release.join()
check("held journal: installed after a retry", rc == 0 and '"COMMITTED"' in state(staging)
      and snapshot(install).get("data/a.txt") == b"yeni", rc)


def expect_rollback(name, label, behavior):
    install, staging = setup(name, new=dict(NEW, **{"behavior.txt": behavior}))
    before = snapshot(install)
    rc = run(staging)
    check(f"{label}: rolled back", rc == 3 and snapshot(install) == before, rc)
    check(f"{label}: the old version was informed", "--update-rolledback=2" in launches(staging))
    check(f"{label}: ROLLED_BACK", '"ROLLED_BACK"' in state(staging))
    check(f"{label}: --recover again does not loop", run(staging, mode="--recover") == 0 and snapshot(install) == before)


print("new version does not start")
expect_rollback("crash", "crash", "crash")
expect_rollback("hang", "health timeout", "hang")

print("process interrupted during installation")
for n in (0, 2, 5, 6, 8, 11):
    install, staging = setup(f"cut{n}")
    before = snapshot(install)
    rc = run(staging, f"--test-crash-after={n}")
    cut = snapshot(install)
    rc2 = run(staging, mode="--recover")
    check(f"interrupted at move {n}. → recovery", rc == 99 and rc2 == 3 and snapshot(install) == before,
          f"rc={rc} rc2={rc2} changed={cut != before}")

print("interrupted during rollback too")
install, staging = setup("cut2", new=dict(NEW, **{"behavior.txt": "crash"}))
before = snapshot(install)
run(staging, "--test-crash-after=14")
run(staging, "--test-crash-after=3", mode="--recover")
rc = run(staging, mode="--recover")
check("old version after two interruptions", snapshot(install) == before and rc in (0, 3), rc)


def expect_refused(label, name, mutate=None, **kw):
    install, staging = setup(name, **kw)
    if mutate:
        mutate(install, staging)
    before = snapshot(install)
    rc = run(staging)
    check(label, rc == 2 and snapshot(install) == before, rc)
    return install, staging


print("reddedilen durumlar")
expect_refused("lower sequence (downgrade)", "down", sequence=1, version="2.13.1")
expect_refused("old version number", "older", version="2.12.0")
expect_refused("expired", "exp", edit=lambda m: m.update(expires="2001-01-01T00:00:00Z"))
expect_refused("bozuk imza", "sig",
               lambda i, s: (s / "manifest.sig").write_text(rel.sign_raw(rel.new_key(), (s / "manifest.json").read_bytes())))
expect_refused("modified package", "pkg",
               lambda i, s: (s / "package.zip").write_bytes((s / "package.zip").read_bytes()[:-1] + b"Z"))
expect_refused("conflict with a user file", "clash",
               lambda i, s: (i / "data" / "new.txt").write_text("benim"))


def junction(install, staging):
    outside = install.parent / "outside"
    outside.mkdir()
    (install / "plugins").mkdir()
    subprocess.run(["cmd", "/c", "mklink", "/J", str(install / "plugins" / "x"), str(outside)], check=True,
                   capture_output=True, timeout=20)


install, _ = expect_refused("hedefte junction", "junction", junction)
check("nothing written outside the junction", not list((install.parent / "outside").iterdir()))


def read_only(install, staging):
    os.chmod(install / "data" / "a.txt", stat.S_IREAD)


install, _ = expect_refused("read-only file", "ro", read_only)
os.chmod(install / "data" / "a.txt", stat.S_IREAD | stat.S_IWRITE)


def running(install, staging):
    (install / "behavior.txt").write_text("hang")
    RUNNING.append(subprocess.Popen([str(install / "Sona.exe")]))
    time.sleep(1)


RUNNING = []
_, staging = expect_refused("another copy running: not installed, not killed", "running", running)
check("the running copy was not touched", RUNNING[-1].poll() is None)
RUNNING[-1].kill()
RUNNING[-1].wait()

time.sleep(1)
shutil.rmtree(WORK, ignore_errors=True)
done()
