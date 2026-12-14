"""tools/public_sync.py: dry run, target guards, conflict, delete, history isolation. Works in a temporary directory."""
import contextlib
import io
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import public_sync as ps  # noqa: E402


def run(dest, files, apply=True, src=ROOT):
    with contextlib.redirect_stdout(io.StringIO()):
        try:
            return ps.sync(src, dest, files, "test", apply=apply)
        except ps.Stop as e:
            return str(e)


def git(repo, *args):
    subprocess.run(["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@example.com",
                    "-c", "commit.gpgsign=false", "-c", "core.hooksPath=.git/no-hooks", *args],
                   check=True, capture_output=True)


if not (ROOT / ".git").exists():
    print("public_sync test skipped: not a Git repository")
    sys.exit(0)

with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
    d = pathlib.Path(tmp).resolve() / "pub"
    v1 = {"a.txt": b"a\n", "b/c.txt": b"c\n"}
    assert run(d, v1, apply=False) == 0 and not d.exists(), "dry-run must not write"
    assert run(d, v1) == 0 and (d / "b/c.txt").read_bytes() == b"c\n"
    assert run(d, v1) == 0, "can be run again before commit"
    v2 = {"a.txt": b"a2\n", "n.txt": b"n\n"}
    assert run(d, v2) == 0 and not (d / "b/c.txt").exists() and (d / "a.txt").read_bytes() == b"a2\n"
    git(d, "add", "-A")
    git(d, "commit", "-qm", "1")

    (d / "a.txt").write_bytes(b"elle\n")
    assert "uncommitted" in run(d, v2)
    git(d, "commit", "-qam", "2")
    assert "Conflicting" in run(d, {**v2, "a.txt": b"a3\n"}) and (d / "a.txt").read_bytes() == b"elle\n"
    assert run(d, {**v2, "a.txt": b"elle\n"}) == 0, "a change taken into the private repository is not a conflict"
    git(d, "add", "-A")
    git(d, "commit", "-qm", "3")

    (d / "kullanici.txt").write_bytes(b"x")
    git(d, "add", "-A")
    git(d, "commit", "-qm", "4")
    assert run(d, {"a.txt": b"elle\n", "n.txt": b"n\n"}) == 0 and (d / "kullanici.txt").exists()

    assert "Unsafe path" in run(d, {"../kacak.txt": b"x"})
    assert "Forbidden file" in run(d, {"x.dll": b"x"})
    git(d, "remote", "set-url", "origin", "https://example.invalid/x.git")
    assert "remote address" in run(d, v2)

    other = pathlib.Path(tmp).resolve() / "dolu"
    other.mkdir()
    (other / "f").write_bytes(b"x")
    assert "not a Git repository" in run(other, v1)
    clone = pathlib.Path(tmp).resolve() / "kopya"      # a target carrying the same history is refused
    subprocess.run(["git", "clone", "-q", "--depth", "1", ROOT.as_uri(), str(clone)], check=True, capture_output=True)
    git(clone, "checkout", "-qB", "main")
    git(clone, "remote", "remove", "origin")
    assert "history" in run(clone, v1)
    retired = pathlib.Path(tmp).resolve() / "retired"  # a clone of the retired public history is refused
    assert run(retired, v1) == 0
    git(retired, "add", "-A")
    git(retired, "commit", "-qm", "old")
    head = ps.git(retired, "rev-parse", "HEAD").strip()
    ps.RETIRED_COMMITS = {head}
    assert "retired" in run(retired, v2) and (retired / "a.txt").read_bytes() == b"a\n"

print("public_sync tests passed")
