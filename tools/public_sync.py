#!/usr/bin/env python3
"""Syncs HEAD of the private repository into the clean public repository. Dry run by default; does NOT commit or push.

  python tools/public_sync.py --dest C:\\Sona-Public-Clean            preview (writes nothing)
  python tools/public_sync.py --dest C:\\Sona-Public-Clean --diff     preview + text differences
  python tools/public_sync.py --dest C:\\Sona-Public-Clean --apply    apply

File selection is the same as public_export.py / public_inventory.py. In the target only files written by the previous sync
(PUBLIC_EXPORT_MANIFEST.json) and unchanged since then are updated or deleted. On a conflict with a change made by hand
in the target it stops without writing anything. The history of the private repository is not carried over.
SPDX-License-Identifier: MIT
"""
import argparse
import difflib
import hashlib
import json
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import public_export as export     # noqa: E402
import public_inventory as inv     # noqa: E402
import release_gate                # noqa: E402

REPO = export.REPO
MANIFEST = "PUBLIC_EXPORT_MANIFEST.json"
STATE = "sona-sync.json"            # inside .git; does not enter the repository
# Never exported even if it gets into the selection by mistake
FORBIDDEN_SUFFIX = {".exe", ".dll", ".pdb", ".lib", ".pem", ".sonakey", ".key", ".p12", ".pfx"}
FORBIDDEN_PREFIX = ("rnnoise_data",)   # model weights with unclear license
# First commit of the retired public history (before 2026-12-14). A clone that still has it is never a target.
RETIRED_COMMITS = {"561baaefe1a5f05cbdd69608e09c38e884bf8054"}


class Stop(Exception):
    pass


def sha(data):
    return hashlib.sha256(data).hexdigest()


def git(repo, *args, check=True, stdin=None):
    r = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, input=stdin)
    if check and r.returncode:
        raise Stop("git %s: %s" % (" ".join(args), r.stderr.decode("utf-8", "replace").strip()))
    return r.stdout.decode("utf-8", "replace")


def origin_url(src):
    slug = json.loads((src / "cmake/repository.json").read_text(encoding="utf-8"))["repository"]
    return "https://github.com/%s.git" % slug


def safe_path(dest, name):
    """A path from the manifest or the selection cannot escape the target or enter .git."""
    parts = name.split("/")
    if any(p in ("", ".", "..") or p.lower() == ".git" or "\\" in p or ":" in p for p in parts):
        raise Stop("Unsafe path: %r" % name)
    path = dest.joinpath(*parts)
    if not path.resolve().is_relative_to(dest):
        raise Stop("Path leaves the target (link?): %s" % name)
    return path


def check_dest(src, dest, url):
    """Verifies the target repository is independent. Returns: whether .git exists."""
    if dest == src or src in dest.parents or dest in src.parents:
        raise Stop("The target cannot be nested with the private repository")
    dotgit = dest / ".git"
    if not dotgit.exists():
        if dest.exists() and any(dest.iterdir()):
            raise Stop("The target is not empty and not a Git repository: %s" % dest)
        return False
    if not dotgit.is_dir():
        raise Stop("The target .git is not a directory (a linked worktree is not allowed)")
    if git(dest, "rev-parse", "--show-object-format").strip() != "sha1":
        raise Stop("The target object format is not sha1")
    if (dotgit / "objects/info/alternates").exists():
        raise Stop("The target uses objects of another repository (alternates)")
    branch = git(dest, "symbolic-ref", "--short", "HEAD", check=False).strip()
    if branch != "main":
        raise Stop("The target branch is not main: %r" % branch)
    for remote in git(dest, "remote").split():
        got = git(dest, "remote", "get-url", "--all", remote).split()
        push = git(dest, "remote", "get-url", "--push", "--all", remote).split()
        if remote != "origin" or got != [url] or push != [url]:
            raise Stop("Unexpected remote address: %s %s (only origin %s expected)" % (remote, got + push, url))
    private = set(git(src, "rev-list", "--all").split())
    target = set(git(dest, "rev-list", "--all").split())
    if RETIRED_COMMITS & target:
        raise Stop("The target is the retired public repository; use the new one (C:\\Sona-Public-Clean)")
    if private & target:
        raise Stop("The target has commits of the private repository; history was carried over")
    return True


def load_previous(dest):
    path = dest / MANIFEST
    if not path.exists():
        return {}
    return json.loads(path.read_text(encoding="utf-8"))["files"]


def check_clean(dest, previous):
    """An uncommitted change is accepted only if it is the output of the last sync itself."""
    state_path = dest / ".git" / STATE
    state = json.loads(state_path.read_text(encoding="utf-8")) if state_path.exists() else {}
    out = git(dest, "status", "--porcelain", "-z", "--no-renames", "--untracked-files=all")
    bad = []
    for entry in filter(None, out.split("\0")):
        name = entry[3:]
        path = dest / name
        if not path.exists():
            ok = name in state.get("deleted", [])
        elif name == MANIFEST:
            ok = sha(path.read_bytes()) == state.get("manifest")
        else:
            ok = previous.get(name) == sha(path.read_bytes())
        if not ok:
            bad.append(name)
    if bad:
        raise Stop("The target has uncommitted user changes:\n  " + "\n  ".join(bad[:30]))


def plan(dest, files, previous):
    add, change, delete, conflicts = [], [], [], []
    for name, data in sorted(files.items()):
        path = safe_path(dest, name)
        if not path.exists():
            (conflicts if name in previous else add).append(name)      # deleted by hand in the target
            continue
        have = sha(path.read_bytes())
        if have == sha(data):
            continue
        (change if previous.get(name) == have else conflicts).append(name)
    for name, digest in sorted(previous.items()):
        path = safe_path(dest, name)
        if name not in files and path.exists():
            (delete if sha(path.read_bytes()) == digest else conflicts).append(name)
    extras = []
    if dest.exists():
        for path in sorted(dest.rglob("*")):
            name = path.relative_to(dest).as_posix()
            if path.is_file() and name.split("/")[0] != ".git" and name != MANIFEST \
                    and name not in files and name not in previous:
                extras.append(name)
    return add, change, delete, conflicts, extras


def text_diff(old, new, name):
    if b"\0" in old or b"\0" in new:
        return "  (binary file) %s\n" % name
    a = old.decode("utf-8", "replace").splitlines(keepends=True)
    b = new.decode("utf-8", "replace").splitlines(keepends=True)
    return "".join(difflib.unified_diff(a, b, "a/" + name, "b/" + name))


def sync(src, dest, files, commit, apply=False, show_diff=False, modes=None):
    src, dest = src.resolve(), dest.resolve()
    url = origin_url(src)
    for name in files:
        base = name.rsplit("/", 1)[-1].lower()
        if pathlib.PurePosixPath(base).suffix in FORBIDDEN_SUFFIX or base.startswith(FORBIDDEN_PREFIX):
            raise Stop("Forbidden file entered the selection: %s" % name)
    gate = release_gate.open_items(src, "source")
    if gate:
        raise Stop("Source publication blocker:\n  " + "\n  ".join(gate))

    has_git = check_dest(src, dest, url)
    previous = load_previous(dest)
    if has_git:
        tracked = [n for n in git(dest, "ls-files", "-z").split("\0") if n]
        if tracked and not previous:
            raise Stop("The target has committed files without a sync manifest; use an empty folder")
        check_clean(dest, previous)
    add, change, delete, conflicts, extras = plan(dest, files, previous)

    print("Source commit: %s\nTarget: %s (%s)\nOrigin: %s" % (commit, dest, "existing repository" if has_git else "new", url))
    print("Selected: %d files, %.1f MB" % (len(files), sum(map(len, files.values())) / 1e6))
    for title, names in (("To add", add), ("To change", change), ("To delete", delete),
                         ("Unexpected (left alone)", extras), ("CONFLICT", conflicts)):
        print("%s: %d" % (title, len(names)))
        if title != "Eklenecek" or previous:
            for name in names:
                print("  " + name)
    if show_diff:
        for name in change:
            sys.stdout.write(text_diff((dest / name).read_bytes(), files[name], name))
    if conflicts:
        raise Stop("Conflicting files were changed or deleted by hand in the target. Take the change into the private repository, "
                   "commit and run again. Nothing was written.")
    for name in extras:
        if inv.SCANS[0][1].search((dest / name).read_bytes().decode("utf-8", "replace")):
            raise Stop("Unexpected file with a private key in the target: %s" % name)
    if not apply:
        print("DRY-RUN: nothing was written. To apply use --apply (sync-public.ps1 -Apply).")
        return 0
    manifest_path = dest / MANIFEST
    if previous == {name: sha(data) for name, data in files.items()} and not add:
        print("Up to date; nothing to write.")
        return 0

    if not has_git:
        dest.mkdir(parents=True, exist_ok=True)
        git(dest, "init", "-q", "-b", "main", "--object-format=sha1")
        git(dest, "config", "core.autocrlf", "false")     # so the bytes stay the same as in the private repository
    if not git(dest, "remote").split():
        git(dest, "remote", "add", "origin", url)

    for name in delete:                                   # delete first (case rename)
        safe_path(dest, name).unlink()
    for name in add + change:
        path = safe_path(dest, name)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(files[name])
    manifest = {name: sha(data) for name, data in sorted(files.items())}
    bad = [n for n, h in manifest.items() if sha((dest / n).read_bytes()) != h]
    if bad:
        raise Stop("Digest verification failed: %s" % bad[:5])
    raw = json.dumps({"sourceCommit": commit, "files": manifest}, indent=1).encode("utf-8")
    manifest_path.write_bytes(raw)
    state_path = dest / ".git" / STATE
    old = json.loads(state_path.read_text(encoding="utf-8")) if state_path.exists() else {}
    deleted = sorted((set(old.get("deleted", [])) | set(delete)) - set(files))
    state_path.write_text(json.dumps({"manifest": sha(raw), "deleted": deleted}), encoding="utf-8")

    ignored = git(dest, "check-ignore", "--stdin", "-z", check=False,
                  stdin="\0".join(manifest).encode("utf-8")).split("\0")
    ignored = [n for n in ignored if n]
    if ignored:
        raise Stop(".gitignore excludes these files; the commit would be incomplete:\n  " + "\n  ".join(ignored))
    executable = [n for n in add + change if (modes or {}).get(n) == "100755"]
    if executable:
        git(dest, "add", "--chmod=+x", "--", *executable)  # the Windows file system does not keep this bit
    print("Applied and verified the digests of %d files. No commit/push was made." % len(manifest))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dest", required=True)
    ap.add_argument("--apply", action="store_true")
    ap.add_argument("--diff", action="store_true")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    try:
        if not (REPO / ".git").exists() or (REPO / MANIFEST).exists():
            raise Stop("This tool is run from the private development repository")
        commit = export.git("rev-parse", "HEAD").decode().strip()
        files = export.selection()
        modes = {}
        for entry in filter(None, export.git("ls-tree", "-r", "-z", "HEAD").decode("utf-8").split("\0")):
            meta, name = entry.split("\t", 1)
            modes[name] = meta.split()[0]
        dirty = [e[3:] for e in export.git("status", "--porcelain", "-z", "--no-renames").decode("utf-8").split("\0")
                 if e and inv.classify(e[3:])[1] == "EVET"]
        if dirty:
            print("WARNING: %d uncommitted files are NOT EXPORTED (HEAD is used): %s" % (len(dirty), ", ".join(dirty[:10])))
        for name, data in files.items():                   # matches to look at by hand (do not block)
            text = data.decode("utf-8", "replace")
            kind, rx = inv.SCANS[2]
            if rx.search(text):
                print("REVIEW: %s pattern: %s" % (kind, name))
        for line in release_gate.open_items(REPO, "binary"):
            print("Binary release blocker (does not stop source export): " + line)
        return sync(REPO, pathlib.Path(a.dest), files, commit, a.apply, a.diff, modes)
    except (Stop, OSError, ValueError, KeyError) as e:
        print("STOPPED: %s" % e)
        return 1


if __name__ == "__main__":
    sys.exit(main())
