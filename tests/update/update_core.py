#!/usr/bin/env python3
"""Update core: version order, signature, policy (downgrade/replay/freeze), safe archive."""
import json
import pathlib
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import zipfile

from common import NOW, check, done, make_release, rel

PROBE = sys.argv[1]
WORK = pathlib.Path(tempfile.mkdtemp(prefix="sona-upd-core-"))


def probe(*args):
    return subprocess.run([PROBE, *map(str, args)], capture_output=True, text=True, timeout=30).stdout.strip()


key = rel.new_key()
KEY_ID, PUB = rel.pub_line(key, "test-1").split()
other = rel.new_key()
FILES = {"Sona.exe": "MZ-fake", "data/a.txt": "a" * 100}


def verdict(r, version="2.13.0", seq=1, seen=0, failed=0, beta=False, manual=False, platform="windows",
            now=None, pub=PUB):
    return probe("check", KEY_ID, pub, r["manifest"], r["sig"], platform, version, seq, seen, failed,
                 int(beta), int(manual), int(now or time.time()))


def release(name, version="2.13.1", sequence=2, **kw):
    kw.setdefault("key", key)
    return make_release(WORK / name, FILES, version, sequence, **kw)


print("version order")
for a, b, want in [("2.10.0", "2.9.0", "1"), ("1.0.0-alpha", "1.0.0", "-1"), ("1.0.0-alpha.2", "1.0.0-alpha.10", "-1"),
                   ("1.0.0-rc.1", "1.0.0-beta.9", "1"), ("1.0.0+a", "1.0.0+b", "0"), ("1.0", "1.0.0", "invalid"),
                   ("01.0.0", "1.0.0", "invalid")]:
    check(f"semver {a} ~ {b}", probe("semver", a, b) == want, probe("semver", a, b))

print("imza ve politika")
new = release("new")
check("new version", verdict(new) == "available", verdict(new))
check("same version", verdict(new, version="2.13.1", seq=2) == "up-to-date")
check("old sequence", verdict(new, seq=5) == "up-to-date")
check("old version with a high sequence", verdict(new, version="2.14.0") == "downgrade")
check("replayed old manifest", verdict(new, seen=9) == "replayed")
check("a failed version is not offered automatically", verdict(new, failed=2) == "failed-before")
check("a failed version can be tried by hand", verdict(new, failed=2, manual=True) == "available")
check("expired", verdict(new, now=time.time() + 40 * 86400) == "expired")
check("wrong platform", verdict(new, platform="linux") == "wrong-platform")
beta = release("beta", version="2.14.0-beta.1", channel="beta")
check("beta not in the stable channel", verdict(beta) == "channel")
check("beta kanalda", verdict(beta, beta=True) == "available")
check("wrong product", verdict(release("prod", edit=lambda m: m.update(product="baska"))) == "wrong-product")
check("updater too old", verdict(release("mu", edit=lambda m: m.update(min_updater=2))) == "updater-too-old")

check("wrong key", verdict(release("wk", key=other)) == "error bad-signature")
check("key id mismatch", verdict(release("kid", key_id="test-2")) == "error key-id-mismatch")
tampered = release("tamper")
raw = tampered["manifest"].read_bytes()
tampered["manifest"].write_bytes(raw.replace(b'"2.13.1"', b'"2.13.2"'))
check("modified manifest", verdict(tampered) == "error bad-signature")
tampered["manifest"].write_bytes(raw + b" ")
check("manifest with one byte added", verdict(tampered) == "error bad-signature")
tampered["manifest"].write_bytes(raw)
tampered["sig"].write_text("AAAA\n")
check("broken signature format", verdict(tampered) == "error bad-signature-format")


def signed_raw(name, raw):
    d = WORK / name
    d.mkdir()
    (d / "m.json").write_bytes(raw)
    (d / "m.sig").write_text(rel.sign_raw(key, raw))
    return {"manifest": d / "m.json", "sig": d / "m.sig"}


text = new["manifest"].read_text("utf-8")
check("duplicate key", verdict(signed_raw("dup", text.replace('"sequence": 2', '"sequence": 2,"sequence": 3')
                                              .encode())) == "error bad-json")
check("fractional number", verdict(signed_raw("frac", text.replace('"sequence": 2', '"sequence": 2.5').encode()))
      == "error bad-json")
check("unknown critical extension", verdict(release("crit", edit=lambda m: m.update(critical=["x"])))
      == "error unknown-critical")
check("unknown field is ignored", verdict(release("extra", edit=lambda m: m.update(files_v2=[]))) == "available")
check("unsafe package name", verdict(release("name", edit=lambda m: m["package"].update(name="../x.zip")))
      == "error bad-field")

print("yollar")
for p, ok in [("a/b.txt", 1), ("../a", 0), ("a/../b", 0), ("/a", 0), ("C:/a", 0), ("a:b", 0), ("a\\b", 0),
              ("con", 0), ("x/NUL.txt", 0), ("com1.log", 0), ("a.", 0), ("a ", 0), ("PROGRA~1/a", 0), ("türkçe.txt", 1)]:
    check(f"yol {p!r}", probe("path", p) == str(ok), probe("path", p))

print("archive")


def extract(r, name):
    dest = WORK / "x" / name
    return probe("extract", KEY_ID, PUB, r["manifest"], r["sig"], r["zip"], dest), dest


out, dest = extract(new, "ok")
check("valid package extracts", out == "none" and (dest / "data/a.txt").read_text() == "a" * 100, out)
broken = release("hash")
data = bytearray(broken["zip"].read_bytes())
data[len(data) // 2] ^= 1
broken["zip"].write_bytes(data)
check("modified package", extract(broken, "hash")[0] == "hash-mismatch")
broken["zip"].write_bytes(data[:-10])
check("half package", extract(broken, "half")[0] == "size-mismatch")


def evil(name, mutate, file_count=None):
    """Add a bad entry to a valid package, then sign with the CORRECT digest (signed but malicious archive)."""
    d = WORK / name
    d.mkdir()
    z = d / "Sona-2.13.1-Windows-x64.zip"
    shutil.copy(new["zip"], z)
    with zipfile.ZipFile(z, "a", zipfile.ZIP_DEFLATED) as f:
        mutate(f)

    def edit(m):
        m["package"]["file_count"] = file_count or 10

    return make_release(d, FILES, "2.13.1", 2, key, zip_path=z, edit=edit)


def add(entry, content=b"x", attr=None):
    def f(z):
        info = zipfile.ZipInfo(entry)
        info.compress_type = zipfile.ZIP_DEFLATED
        if attr is not None:
            info.external_attr = attr
        z.writestr(info, content)
    return f


for label, mutate, want in [
    ("yol gezintisi", add("Sona/../evil.txt"), "unsafe-entry"),
    ("mutlak yol", add("/evil.txt"), "unsafe-entry"),
    ("outside the root", add("evil.txt"), "unsafe-entry"),
    ("alternate data stream", add("Sona/a.txt:ads"), "unsafe-entry"),
    ("reserved name", add("Sona/CON"), "unsafe-entry"),
    ("symlink", add("Sona/link", b"C:/Windows", attr=(stat.S_IFLNK | 0o777) << 16), "unsafe-entry"),
    ("yinelenen girdi", add("Sona/data/a.txt"), "unsafe-entry"),
    ("upper/lower case collision", add("Sona/DATA/A.TXT"), "unsafe-entry"),
    ("file/folder collision", add("Sona/data"), "unsafe-entry"),
    ("zip bomb", add("Sona/bomb.bin", bytes(4 * 1024 * 1024)), "too-big"),
    ("file not in the list", add("Sona/extra.dll"), "list-mismatch"),
]:
    out, dest = extract(evil(label.replace(" ", "_").replace("/", "_"), mutate), label.replace(" ", "_").replace("/", "_"))
    check(label, out == want, out)
check("no stray files", not list(WORK.rglob("evil.txt")))
small = release("small", edit=lambda m: m["package"].update(installed_size=10))
check("declared size exceeded", extract(small, "small")[0] == "too-big")
huge = release("huge", edit=lambda m: m["package"].update(installed_size=1400 * 1024 * 1024))
free = shutil.disk_usage(WORK).free
if free < 1400 * 1024 * 1024:
    check("yetersiz disk", extract(huge, "huge")[0] == "no-space")
wrong = release("ver", edit=lambda m: m.update(version="2.13.2"))
check("manifest/package version mismatch", extract(wrong, "ver")[0] == "list-mismatch")

shutil.rmtree(WORK, ignore_errors=True)
done()
