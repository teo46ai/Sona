#!/usr/bin/env python3
"""Sona update release tool: key generation, package list, ZIP, manifest, signing, verification.

  keygen    --out <file OUTSIDE the repository> --id <id>   password protected ECDSA P-256 private key
  pubkey    --key <file> --id <id>                          public key line to embed into the build
  test-keys --out <folder>                                  TEST only (no password, in the build folder)
  package   --root <folder> --version V --sequence N --out <zip>
  manifest  --zip <zip> ... --key <file> --out-dir <folder>   manifest + signature
  verify    --pub <dosya> <manifest> <imza> [zip]

Required package: cryptography. The private key and password are never printed.
"""
import argparse
import base64
import datetime as dt
import getpass
import hashlib
import json
import pathlib
import sys
import zipfile

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

REPO = pathlib.Path(__file__).resolve().parent.parent
CONTEXT = b"SONA-UPDATE-MANIFEST-V1\0"
PRODUCT = "sona-desktop"
FILES_NAME = "sona-files.json"


def new_key():
    return ec.generate_private_key(ec.SECP256R1())


def pub_line(key, key_id):
    n = key.public_key().public_numbers()
    return f"{key_id} {n.x.to_bytes(32, 'big').hex()}{n.y.to_bytes(32, 'big').hex()}"


def load_key(path, password=None):
    data = pathlib.Path(path).read_bytes()
    if b"ENCRYPTED" in data and password is None:
        password = getpass.getpass("Private key password: ").encode()
    return serialization.load_pem_private_key(data, password)


def save_key(key, path, password):
    enc = serialization.BestAvailableEncryption(password) if password else serialization.NoEncryption()
    with open(path, "xb") as f:
        f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, enc))


def sign_raw(key, raw: bytes) -> str:
    r, s = utils.decode_dss_signature(key.sign(CONTEXT + raw, ec.ECDSA(hashes.SHA256())))
    return base64.b64encode(r.to_bytes(32, "big") + s.to_bytes(32, "big")).decode()


def verify_raw(pub_hex: str, raw: bytes, sig_b64: str) -> bool:
    nums = ec.EllipticCurvePublicNumbers(int(pub_hex[:64], 16), int(pub_hex[64:], 16), ec.SECP256R1())
    sig = base64.b64decode(sig_b64.strip(), validate=True)
    if len(sig) != 64:
        return False
    der = utils.encode_dss_signature(int.from_bytes(sig[:32], "big"), int.from_bytes(sig[32:], "big"))
    try:
        nums.public_key().verify(der, CONTEXT + raw, ec.ECDSA(hashes.SHA256()))
        return True
    except InvalidSignature:
        return False


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_file_list(root, version, sequence):
    """Writes all files under root into sona-files.json (except itself)."""
    root = pathlib.Path(root)
    files = []
    for p in sorted(root.rglob("*")):
        rel = p.relative_to(root).as_posix()
        if p.is_symlink():
            raise SystemExit(f"links are not allowed in the package: {rel}")
        if not p.is_file() or rel == FILES_NAME:
            continue
        if rel.split("/")[0] == ".sona-update":
            raise SystemExit("a .sona-update folder is not allowed in the package")
        files.append({"path": rel, "size": p.stat().st_size, "sha256": sha256_file(p)})
    doc = {"schema": 1, "product": PRODUCT, "version": version, "sequence": sequence, "files": files}
    (root / FILES_NAME).write_text(json.dumps(doc, indent=1), encoding="utf-8", newline="\n")
    return files


def package(root, version, sequence, out):
    root = pathlib.Path(root)
    write_file_list(root, version, sequence)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p in sorted(root.rglob("*")):
            if p.is_file():
                z.write(p, "Sona/" + p.relative_to(root).as_posix())


def build_manifest(zip_path, *, channel, key_id, platform="windows", arch="x64", notes_tr="", notes_en="",
                   expires_days=180, protocol=5, min_updater=1, released=None):
    """Version, sequence and file information come from sona-files.json inside the package (no inconsistency)."""
    zip_path = pathlib.Path(zip_path)
    with zipfile.ZipFile(zip_path) as z:
        listed = json.loads(z.read("Sona/" + FILES_NAME))
        installed = sum(i.file_size for i in z.infolist() if not i.is_dir())
    released = released or dt.datetime.now(dt.timezone.utc)
    stamp = "%Y-%m-%dT%H:%M:%SZ"
    return {
        "schema": 1,
        "product": PRODUCT,
        "version": listed["version"],
        "sequence": listed["sequence"],
        "channel": channel,
        "platform": platform,
        "arch": arch,
        "min_updater": min_updater,
        "protocol": protocol,
        "released": released.strftime(stamp),
        "expires": (released + dt.timedelta(days=expires_days)).strftime(stamp),
        "package": {"name": zip_path.name, "size": zip_path.stat().st_size, "sha256": sha256_file(zip_path),
                    "root": "Sona/", "installed_size": installed, "file_count": len(listed["files"])},
        "notes": {"tr": notes_tr, "en": notes_en},
        "key_id": key_id,
        "critical": [],
    }


def write_signed(manifest, key, out_dir):
    """Signed bytes = bytes written to disk (no reserialisation)."""
    out_dir = pathlib.Path(out_dir)
    name = f"sona-update-{manifest['platform']}-{manifest['arch']}.json"
    raw = json.dumps(manifest, ensure_ascii=False, indent=1).encode("utf-8")
    if len(raw) > 64 * 1024:
        raise SystemExit("the manifest exceeds the 64 KiB limit (shorten the release notes)")
    (out_dir / name).write_bytes(raw)
    (out_dir / (name + ".sig")).write_bytes(sign_raw(key, raw).encode() + b"\n")
    return out_dir / name


def inside_repo(path):
    return pathlib.Path(path).resolve().is_relative_to(REPO)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("keygen"); p.add_argument("--out", required=True); p.add_argument("--id", required=True)
    p = sub.add_parser("pubkey"); p.add_argument("--key", required=True); p.add_argument("--id", required=True)
    p = sub.add_parser("test-keys"); p.add_argument("--out", required=True)
    p = sub.add_parser("package")
    for a in ("--root", "--version", "--out"):
        p.add_argument(a, required=True)
    p.add_argument("--sequence", type=int, required=True)
    p = sub.add_parser("manifest")
    for a in ("--zip", "--key", "--key-id", "--out-dir", "--channel"):
        p.add_argument(a, required=True)
    p.add_argument("--notes-tr", default=""); p.add_argument("--notes-en", default="")
    p.add_argument("--expires-days", type=int, default=180)
    p = sub.add_parser("verify"); p.add_argument("--pub", required=True); p.add_argument("files", nargs="+")
    a = ap.parse_args()

    if a.cmd == "keygen":
        if inside_repo(a.out):
            raise SystemExit("The private key cannot be written inside the repository. Choose a place outside it, preferably offline.")
        if a.id.startswith("test-"):
            raise SystemExit("The 'test-' prefix cannot be used for a production key.")
        first = getpass.getpass("New key password (at least 12 characters): ")
        if len(first) < 12 or first != getpass.getpass("Parola (yeniden): "):
            raise SystemExit("Password too short or does not match.")
        key = new_key()
        save_key(key, a.out, first.encode())
        print(pub_line(key, a.id))
    elif a.cmd == "pubkey":
        print(pub_line(load_key(a.key), a.id))
    elif a.cmd == "test-keys":
        out = pathlib.Path(a.out)
        out.mkdir(parents=True, exist_ok=True)
        if not (out / "test.pem").exists() or not (out / "test.pub").exists():
            (out / "test.pem").unlink(missing_ok=True)
            key = new_key()
            save_key(key, out / "test.pem", None)
            (out / "test.pub").write_text(pub_line(key, "test-1") + "\n")
    elif a.cmd == "package":
        package(a.root, a.version, a.sequence, a.out)
        print(a.out)
    elif a.cmd == "manifest":
        if a.key_id.startswith("test-") and pathlib.Path(a.out_dir).name.find("test") < 0:
            raise SystemExit("output signed with a test key must be written into a folder named 'test'")
        m = build_manifest(a.zip, channel=a.channel, key_id=a.key_id, notes_tr=a.notes_tr, notes_en=a.notes_en,
                           expires_days=a.expires_days)
        print(write_signed(m, load_key(a.key), a.out_dir))
    elif a.cmd == "verify":
        raw = pathlib.Path(a.files[0]).read_bytes()
        sig = pathlib.Path(a.files[1]).read_text()
        m = json.loads(raw)
        keys = dict(line.split() for line in pathlib.Path(a.pub).read_text().splitlines()
                    if line.strip() and not line.startswith("#"))
        if m.get("key_id") not in keys or not verify_raw(keys[m["key_id"]], raw, sig):
            raise SystemExit("SIGNATURE INVALID")
        if len(a.files) > 2 and sha256_file(a.files[2]) != m["package"]["sha256"]:
            raise SystemExit("PACKAGE DIGEST MISMATCH")
        print("tamam")


if __name__ == "__main__":
    sys.exit(main())
