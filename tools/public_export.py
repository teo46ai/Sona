#!/usr/bin/env python3
"""Writes a clean (history-free) public source copy into a local directory.

  python tools/public_export.py                          summary only (default: writes nothing)
  python tools/public_export.py --write --dest <empty dir>

Only files in the "EVET" class of public_inventory.py and recorded in HEAD are copied. Creates no Git repository,
remote address or commit. If a private key/token is found nothing is written. This is not a publication
approval: the state is written into PUBLIC_EXPORT_STATUS.txt.
SPDX-License-Identifier: MIT
"""
import argparse
import hashlib
import json
import pathlib
import posixpath
import re
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import public_inventory as inv  # noqa: E402
import release_gate             # noqa: E402

REPO = inv.REPO
REQUIRED = ["LICENSE", "THIRD_PARTY_NOTICES.md", "SOURCE_CODE.md", "licenses/GPL-3.0-or-later.txt",
            "licenses/AGPL-3.0-or-later.txt", "licenses/MIT.txt", "licenses/CC0-1.0.txt", "licenses/CC-BY-4.0.txt"]


def git(*args):
    return subprocess.run(["git", "-C", str(REPO), *args], capture_output=True, check=True).stdout


def selection():
    """Files to publish from HEAD: {path: content}. Error if a required license is missing or a secret is found."""
    names = [n for n in git("ls-tree", "-r", "-z", "--name-only", "HEAD").decode("utf-8").split("\0") if n]
    files = {n: git("cat-file", "blob", "HEAD:" + n) for n in names if inv.classify(n)[1] == "EVET"}
    missing = [r for r in REQUIRED if r not in files]
    if missing:
        raise SystemExit("Required license file missing: " + ", ".join(missing))
    for name, data in files.items():
        text = data.decode("utf-8", "replace")
        for kind, rx in inv.SCANS[:2]:          # private-key, token
            if rx.search(text):
                raise SystemExit("Suspected secret (%s): %s — export stopped" % (kind, name))
    return files


def broken_links(files):
    out = []
    for name, data in files.items():
        if not name.endswith(".md"):
            continue
        # text in a fenced code block is not treated as a link (e.g. verbatim license texts)
        text = re.sub(r"(?ms)^[ \t]*```.*?^[ \t]*```[ \t]*$", "", data.decode("utf-8", "replace"))
        for target in re.findall(r"\]\((?!https?:|mailto:|#)([^)#\s]+)", text):
            path = posixpath.normpath(posixpath.join(posixpath.dirname(name), target))
            if path not in files and not any(f.startswith(path + "/") for f in files):
                out.append("%s -> %s" % (name, path))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--dest")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    files = selection()
    links = broken_links(files)
    source, binary = release_gate.open_items(REPO, "source"), release_gate.open_items(REPO, "binary")
    print("%d files selected; broken document links: %d; source blockers: %d; binary blockers: %d"
          % (len(files), len(links), len(source), len(binary)))
    for line in links:
        print("  link: " + line)
    if not a.write:
        print("DRY-RUN: nothing was written.")
        return 0
    if not a.dest:
        raise SystemExit("--dest is required with --write")
    dest = pathlib.Path(a.dest).resolve()
    if dest == REPO or REPO in dest.parents or dest in REPO.parents:
        raise SystemExit("The target cannot be nested with the repository")
    if dest.exists() and any(dest.iterdir()):
        raise SystemExit("The target directory is not empty: %s" % dest)
    manifest = {}
    for name, data in sorted(files.items()):
        path = dest / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        manifest[name] = hashlib.sha256(data).hexdigest()
    bad = [n for n, h in manifest.items() if hashlib.sha256((dest / n).read_bytes()).hexdigest() != h]
    if bad:
        raise SystemExit("Digest verification failed: %s" % bad[:5])
    commit = git("rev-parse", "HEAD").decode().strip()
    (dest / "PUBLIC_EXPORT_MANIFEST.json").write_text(
        json.dumps({"sourceCommit": commit, "files": manifest}, indent=1), encoding="utf-8")
    status = ["Local review copy; not published. Source commit: " + commit, "",
              "Source publication gate: " + ("BLOCKED" if source else "no recorded open blocker")] + ["- " + s for s in source]
    status += ["", "Binary distribution gate: " + ("BLOCKED" if binary else "no recorded open blocker")] + ["- " + s for s in binary]
    status += ["", "Broken document links (documents left out): %d" % len(links)] + ["- " + s for s in links]
    (dest / "PUBLIC_EXPORT_STATUS.txt").write_text("\n".join(status) + "\n", encoding="utf-8")
    if source:
        (dest / "NOT-READY.txt").write_text("There is an open source publication blocker; do not publish.\n", encoding="utf-8")
    print("Written: %s" % dest)
    return 0


if __name__ == "__main__":
    sys.exit(main())
