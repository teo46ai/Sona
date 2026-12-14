"""Common helpers of the update tests: synthetic package + signed manifest (test key only)."""
import datetime as dt
import pathlib
import shutil
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools"))
import update_release as rel  # noqa: E402

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
FAILED = []


def check(name, cond, detail=""):
    print(("  passed" if cond else "  FAILED") + name + (f"  [{detail}]" if detail and not cond else ""), flush=True)
    if not cond:
        FAILED.append(name)


def done():
    print(f"{len(FAILED)} failed")
    sys.exit(1 if FAILED else 0)


def write_tree(root, files):
    root = pathlib.Path(root)
    shutil.rmtree(root, ignore_errors=True)
    for name, data in files.items():
        p = root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(data, pathlib.Path):
            shutil.copy(data, p)
        else:
            p.write_bytes(data.encode() if isinstance(data, str) else data)
    return root


def make_release(work, files, version, sequence, key, key_id="test-1", channel="stable", platform="windows",
                 edit=None, expires_days=30, released=None, zip_path=None):
    """files → package + manifest + signature. edit(manifest) is applied BEFORE signing."""
    out = pathlib.Path(work)
    out.mkdir(parents=True, exist_ok=True)
    if zip_path is None:
        tree = write_tree(out / "tree", files)
        zip_path = out / f"Sona-{version}-Windows-x64.zip"
        rel.package(tree, version, sequence, zip_path)
    m = rel.build_manifest(zip_path, channel=channel, key_id=key_id, platform=platform, expires_days=expires_days,
                           notes_tr="Deneme notu", notes_en="Test note", released=released)
    if edit:
        edit(m)
    mpath = rel.write_signed(m, key, out)
    return {"zip": zip_path, "manifest": mpath, "sig": pathlib.Path(str(mpath) + ".sig"), "doc": m}


NOW = dt.datetime.now(dt.timezone.utc)
