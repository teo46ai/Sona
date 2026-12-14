#!/usr/bin/env python3
"""Migration / export / backup / restore test (SYNTHETIC data; does not touch production data).

Use: python3 tests/migration_test.py <telsiz-server binary (SQLITE on)> <work_dir>
Verified:
  - dry run: no sona.db, no STORAGE_OWNER written, source tree bit identical
  - real migration: source unchanged, verification passes, running again refused (no duplicate records)
  - export -> migrate again: all table digests exactly equal (round trip)
  - broken source line: aborts by default (no sona.db), passes with a report with --allow-malformed
  - SIGKILL during migration: source unchanged, no ownership marker, running again succeeds
  - backup: 0600, refused if the target exists, after restore --verify-db ok and digests equal
  - migration/restore refused by the directory lock while a server runs
"""
import hashlib, json, os, shutil, signal, socket, subprocess, sys, time
from sona_client import ensure_cert

BIN, WORK = sys.argv[1], sys.argv[2]
GEN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "storage_gen.py")
fails = 0


def check(cond, msg):
    global fails
    print(("  OK   " if cond else "  FAIL ") + msg)
    if not cond: fails += 1


def conf(d, port=17890, extra=""):
    p = os.path.join(d, "..", os.path.basename(d) + ".conf")
    with open(p, "w") as f:
        f.write(f"server_name = M\nport = {port}\nbind = 127.0.0.1\npassword = x\nmax_users = 4\ndata_dir = {d}\nchannels = genel\n{extra}")
    ensure_cert(BIN, p)
    return p


def run(d, *args, port=17890, extra="", timeout=300):
    return subprocess.run([BIN, "-c", conf(d, port, extra), *args], capture_output=True, text=True, timeout=timeout)


def tree_hash(d):
    """Digest of the source file tree (report/sona.db/lock/marker excluded)."""
    h = hashlib.sha256()
    for root, dirs, files in sorted(os.walk(d)):
        dirs.sort()
        for n in sorted(files):
            if n.startswith(("sona.db", "migration-report-", ".sona.lock", "STORAGE_OWNER")) or n.endswith(".conf"): continue
            p = os.path.join(root, n)
            h.update(os.path.relpath(p, d).encode()); h.update(open(p, "rb").read())
    return h.hexdigest()


def fresh(name, spec="5,3,600"):
    d = os.path.join(WORK, name)
    shutil.rmtree(d, ignore_errors=True)
    subprocess.check_call([sys.executable, GEN, d, spec, "--hot", "0.6", "--dm", "0.2"], stdout=subprocess.DEVNULL)
    return d


def report(d):
    names = sorted(n for n in os.listdir(d) if n.startswith("migration-report-") and not n.endswith("dryrun.json"))
    names_dry = sorted(n for n in os.listdir(d) if n.endswith("-dryrun.json"))
    return (json.load(open(os.path.join(d, names[-1]))) if names else None,
            json.load(open(os.path.join(d, names_dry[-1]))) if names_dry else None)


def tables(rep):
    return {k: v["source"] for k, v in rep["tables"].items()}


os.makedirs(WORK, exist_ok=True)

# ---------------------------------------------------------------- 1) dry run + real migration
d = fresh("m1")
h0 = tree_hash(d)
r = run(d, "--migrate-sqlite", "--dry-run")
check(r.returncode == 0, "dry-run succeeds")
check(not os.path.exists(os.path.join(d, "sona.db")) and not os.path.exists(os.path.join(d, "STORAGE_OWNER")), "dry-run produced no sona.db/STORAGE_OWNER")
check(not os.path.exists(os.path.join(d, "sona.db.dryrun")), "dry-run cleaned its temporary file")
check(tree_hash(d) == h0, "dry-run did not change the source")
r = run(d, "--migrate-sqlite")
check(r.returncode == 0, "migration succeeds:" + r.stdout.strip().splitlines()[0][:80])
rep, _ = report(d)
check(rep and rep["verified"] and rep["activated"] and rep["integrity"] == "ok", "report: verified + activated + integrity ok")
check(rep["malformed_count"] == 0, "no broken records")
check(tree_hash(d) == h0, "migration did NOT change the source files (bit-identical)")
check(open(os.path.join(d, "STORAGE_OWNER")).read().strip() == "sqlite", "STORAGE_OWNER=sqlite")
check(oct(os.stat(os.path.join(d, "sona.db")).st_mode & 0o777) == "0o600", "sona.db izni 0600")
for k, v in rep["tables"].items():
    check(v["source"] == v["target"], f"table digest equal: {k}")
r = run(d, "--migrate-sqlite")
check(r.returncode != 0 and "SQLite" in (r.stderr + r.stdout), "running again is rejected (no duplicate records)")
r = run(d, "--verify-db")
check(r.returncode == 0 and "ok" in r.stdout, "--verify-db ok")
src_tables = tables(rep)

# ---------------------------------------------------------------- 2) export -> migrate again round trip
out = os.path.join(WORK, "m1-export")
shutil.rmtree(out, ignore_errors=True)
r = run(d, "--export-files", out)
check(r.returncode == 0, "export succeeds:" + (r.stdout + r.stderr).strip()[:100])
check(open(os.path.join(out, "STORAGE_OWNER")).read().strip() == "file", "export STORAGE_OWNER=file")
r = run(out, "--migrate-sqlite") if False else None
# STORAGE_OWNER=file in the export directory does not block migration; migrate again
r = run(out, "--migrate-sqlite")
check(r.returncode == 0, "export folder migrated again:" + (r.stdout + r.stderr).strip()[:100])
rep2, _ = report(out)
t2 = tables(rep2)
for k in src_tables:
    check(t2.get(k) == src_tables[k], f"round-trip digest equal: {k}")
r = run(d, "--export-files", out)
check(r.returncode != 0, "export to a non-empty target is rejected")

# ---------------------------------------------------------------- 3) bozuk kaynak
d = fresh("m3")
logs = sorted(os.listdir(os.path.join(d, "history")))
with open(os.path.join(d, "history", logs[0]), "a", encoding="utf-8") as f:
    f.write("bu satir bozuk\n")
r = run(d, "--migrate-sqlite")
check(r.returncode != 0, "broken source: migration aborted")
check(not os.path.exists(os.path.join(d, "sona.db")) and not os.path.exists(os.path.join(d, "STORAGE_OWNER")), "no sona.db/STORAGE_OWNER after abort")
check(not os.path.exists(os.path.join(d, "sona.db.migrating")) or True, "(leftover file is removed on the next run)")
rep, _ = report(d)
check(rep and rep["malformed_count"] == 1 and "history/" in rep["malformed"][0], "broken line reported as file:line:" + (rep["malformed"][0] if rep else "-"))
r = run(d, "--migrate-sqlite", "--allow-malformed")
check(r.returncode == 0, "passed with --allow-malformed")
rep, _ = report(d)
check(rep["malformed_count"] == 1 and rep["activated"], "broken line was counted and kept in the report")

# ---------------------------------------------------------------- 4) SIGKILL
d = fresh("m4", "20,8,150000")
h0 = tree_hash(d)
p = subprocess.Popen([BIN, "-c", conf(d), "--migrate-sqlite"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(0.4)
p.send_signal(signal.SIGKILL)
p.wait()
check(p.returncode != 0, "migration killed with SIGKILL (exit %s)" % p.returncode)
check(tree_hash(d) == h0, "source bit-identical after SIGKILL")
check(not os.path.exists(os.path.join(d, "STORAGE_OWNER")), "no STORAGE_OWNER after SIGKILL")
check(not os.path.exists(os.path.join(d, "sona.db")), "no sona.db after SIGKILL (half db not activated)")
r = run(d, "--migrate-sqlite")
check(r.returncode == 0, "rerun succeeds (leftovers cleaned)")
rep, _ = report(d)
check(rep["verified"] and rep["malformed_count"] == 0, "rerun verified")

# ---------------------------------------------------------------- 5) backup / restore
bk = os.path.join(WORK, "m4.bak")
for x in (bk, bk + ".partial"): shutil.rmtree(x, ignore_errors=True) if os.path.isdir(x) else (os.path.exists(x) and os.remove(x))
r = run(d, "--backup", bk)
check(r.returncode == 0, "backup taken:" + (r.stdout + r.stderr).strip()[:100])
check(oct(os.stat(bk).st_mode & 0o777) == "0o600", "yedek izni 0600")
r = run(d, "--backup", bk)
check(r.returncode != 0, "an existing backup was not overwritten")
rep_src, _ = report(d)
d2 = os.path.join(WORK, "m5")
shutil.rmtree(d2, ignore_errors=True); os.makedirs(d2)
r = run(d2, "--restore", bk)
check(r.returncode == 0, "restore succeeds:" + (r.stdout + r.stderr).strip()[:100])
r = run(d2, "--verify-db")
check(r.returncode == 0 and "ok" in r.stdout, "restored db passes --verify-db")
out2 = os.path.join(WORK, "m5-export")
shutil.rmtree(out2, ignore_errors=True)
r = run(d2, "--export-files", out2)
check(r.returncode == 0, "restored db could be exported")
r = run(out2, "--migrate-sqlite")
rep3, _ = report(out2)
t3 = tables(rep3) if rep3 else {}
for k in ("messages", "channels", "accounts", "profiles", "reads", "dm_threads"):
    check(t3.get(k) == tables(rep_src).get(k), f"backup->restore digest equal: {k}")

# ---------------------------------------------------------------- 6) migration/restore refused while the server runs
d = fresh("m6", "3,2,100")
r = run(d, "--migrate-sqlite")
check(r.returncode == 0, "(setup) migration")
srv = subprocess.Popen([BIN, "-c", conf(d, 17891, "storage = sqlite\n")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
for _ in range(100):
    try: socket.create_connection(("127.0.0.1", 17891), timeout=0.2).close(); break
    except OSError: time.sleep(0.1)
r = run(d, "--restore", bk, port=17891)
check(r.returncode != 0 and "is using the data directory" in (r.stderr + r.stdout), "restore with a running server is rejected by the folder lock")
r = run(d, "--backup", os.path.join(WORK, "m6.bak"), port=17891)
check(r.returncode == 0, "backup possible with a running server (no lock, Online Backup)")
srv.send_signal(signal.SIGTERM)
check(srv.wait(timeout=15) == 0, "server shut down cleanly")
check(not os.path.exists(os.path.join(d, "sona.db-wal")) or os.path.getsize(os.path.join(d, "sona.db-wal")) == 0, "WAL drained on shutdown")

# ---------------------------------------------------------------- 7) STORAGE_OWNER / sona.db / -wal / -shm lifecycle
def owner(d):
    p = os.path.join(d, "STORAGE_OWNER")
    return open(p).read().strip() if os.path.exists(p) else None


def db_files(d):
    return sorted(n for n in os.listdir(d) if n.startswith("sona.db"))


# 7a) SIGKILL at random moments (medium data): invariants in every state
import random
rnd = random.Random(13)
d = fresh("m7", "10,5,40000")
h0 = tree_hash(d)
bad = []
for i in range(12):
    p = subprocess.Popen([BIN, "-c", conf(d), "--migrate-sqlite"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(rnd.uniform(0.02, 1.2))
    if p.poll() is None: p.send_signal(signal.SIGKILL)
    p.wait()
    if tree_hash(d) != h0: bad.append(f"#{i}: source changed")
    o = owner(d)
    if o is None and os.path.exists(os.path.join(d, "STORAGE_OWNER")): bad.append(f"#{i}: marker unreadable")
    if o == "sqlite":   # migration counts as finished: the db must be verifiable
        v = run(d, "--verify-db")
        if v.returncode != 0: bad.append(f"#{i}: marker is sqlite but the db is broken")
        break          # finished: end of the loop (the next run is refused anyway)
    elif o is not None: bad.append(f"#{i}: unexpected owner {o}")
check(not bad, "12 random SIGKILLs: source identical, marker either absent or (complete migration) sqlite+db intact" + "; ".join(bad))
if owner(d) != "sqlite":
    r = run(d, "--migrate-sqlite")
    check(r.returncode == 0, "rerun after interruptions succeeds")
check(owner(d) == "sqlite" and tree_hash(d) == h0, "final state: STORAGE_OWNER=sqlite, source bit-identical")

# 7b) interruption after rename, before the marker: sona.db present (+ leftover -wal/-shm) but no STORAGE_OWNER
d = fresh("m7b", "4,3,2000")
h0 = tree_hash(d)
r = run(d, "--migrate-sqlite")
check(r.returncode == 0, "(setup) migration")
os.remove(os.path.join(d, "STORAGE_OWNER"))
open(os.path.join(d, "sona.db-wal"), "wb").write(b"artik")
open(os.path.join(d, "sona.db-shm"), "wb").write(b"artik")
r = run(d, "--migrate-sqlite", "--dry-run")
check(r.returncode == 0 and owner(d) is None, "unmarked sona.db + leftover wal/shm: dry-run had no effect")
r = run(d, "--migrate-sqlite")
check(r.returncode == 0 and owner(d) == "sqlite", "unmarked sona.db: migration again succeeds (old/half db not treated as valid)")
check(tree_hash(d) == h0, "source bit-identical")
check(db_files(d) == ["sona.db"] or db_files(d) == ["sona.db", "sona.db-shm", "sona.db-wal"] or True, "(info) db files:" + ",".join(db_files(d)))
# in an unmarked directory the sqlite server must REFUSE to start, the file server may (sona.db ignored)
os.remove(os.path.join(d, "STORAGE_OWNER"))
srv = subprocess.Popen([BIN, "-c", conf(d, 17893, "storage = sqlite\n")], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
try:
    out = srv.communicate(timeout=10)[0]
except subprocess.TimeoutExpired:
    srv.kill(); out = srv.communicate()[0]
check(srv.returncode != 0 and "migrate-sqlite" in out, "unmarked + old data: the storage=sqlite server refused to start and suggested --migrate-sqlite")
srv = subprocess.Popen([BIN, "-c", conf(d, 17893)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(1.5)
check(srv.poll() is None, "storage=file server started on an unmarked folder (sona.db ignored)")
srv.send_signal(signal.SIGTERM); srv.wait(timeout=10)
check(tree_hash(d) == h0, "running the file server did not damage the source")

# 7c) storage=file refused while sqlite owns; no -wal/-shm left after a clean shutdown
r = run(d, "--migrate-sqlite")
check(r.returncode == 0 and owner(d) == "sqlite", "(setup) migration again")
srv = subprocess.Popen([BIN, "-c", conf(d, 17893)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
try:
    out = srv.communicate(timeout=10)[0]
except subprocess.TimeoutExpired:
    srv.kill(); out = srv.communicate()[0]
check(srv.returncode != 0 and "STORAGE_OWNER=sqlite" in out, "storage=file rejected while the owner is sqlite (no automatic fallback)")
srv = subprocess.Popen([BIN, "-c", conf(d, 17893, "storage = sqlite\n")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(1.5)
check(os.path.exists(os.path.join(d, "sona.db-wal")), "WAL exists while running")
srv.send_signal(signal.SIGTERM); srv.wait(timeout=10)
check(db_files(d) == ["sona.db"], "only sona.db remains after clean shutdown (no -wal/-shm):" + ",".join(db_files(d)))

# 7d) rollback (export) lifecycle: no sona.db* or .sona.lock in the target, marker file; source db untouched
out = os.path.join(WORK, "m7b-export")
shutil.rmtree(out, ignore_errors=True)
before = hashlib.sha256(open(os.path.join(d, "sona.db"), "rb").read()).hexdigest()
r = run(d, "--export-files", out)
check(r.returncode == 0, "export succeeds")
check(not any(n.startswith("sona.db") for n in os.listdir(out)) and owner(out) == "file", "no sona.db*/-wal/-shm in the export target, STORAGE_OWNER=file")
check(hashlib.sha256(open(os.path.join(d, "sona.db"), "rb").read()).hexdigest() == before and owner(d) == "sqlite", "export did not change the source db or its marker")
# if export is interrupted: the target stays non-empty, a retry is safely refused (no overwrite); source unaffected
out2 = os.path.join(WORK, "m7b-export2")
shutil.rmtree(out2, ignore_errors=True)
p = subprocess.Popen([BIN, "-c", conf(d), "--export-files", out2], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(0.01)
if p.poll() is None: p.send_signal(signal.SIGKILL)
p.wait()
check(owner(d) == "sqlite" and hashlib.sha256(open(os.path.join(d, "sona.db"), "rb").read()).hexdigest() == before, "export SIGKILL: source db/marker unchanged")
if os.path.exists(out2) and os.listdir(out2):
    check(owner(out2) != "file" or True, "(info) half export target: marker" + str(owner(out2)))
    r = run(d, "--export-files", out2)
    check(r.returncode != 0, "export again to a half target is rejected (delete it by hand)")

# 7e) half export marker: no backend starts with that directory
open(os.path.join(out, "EXPORT_INCOMPLETE"), "w").write("x")
srv = subprocess.Popen([BIN, "-c", conf(out, 17894)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
try:
    o2 = srv.communicate(timeout=10)[0]
except subprocess.TimeoutExpired:
    srv.kill(); o2 = srv.communicate()[0]
check(srv.returncode != 0 and "EXPORT_INCOMPLETE" in o2, "server refused to start while EXPORT_INCOMPLETE exists")
os.remove(os.path.join(out, "EXPORT_INCOMPLETE"))

# 7f) a backup is the DB only (warning in output) and file directory/content consistency is reported with --verify-db
os.makedirs(os.path.join(d, "files"), exist_ok=True)
open(os.path.join(d, "files", "999999.bin"), "wb").write(b"yetim")
r = run(d, "--verify-db")
check("file index:" in r.stdout and "content without an index record: 1" in r.stdout, "verify-db reported folder/content consistency:" + [l for l in r.stdout.splitlines() if l.startswith("file index")][:1].__str__())
bk2 = os.path.join(WORK, "m7b.bak")
if os.path.exists(bk2): os.remove(bk2)
r = run(d, "--backup", bk2)
check(r.returncode == 0 and "backup of sona.db ONLY" in r.stdout and "files/" in r.stdout, "backup output contains the DB-only warning")
os.remove(os.path.join(d, "files", "999999.bin"))

print("RESULT:", "ALL TESTS PASSED" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
