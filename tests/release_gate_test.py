"""tools/release_gate.py: open, closed, broken and placeholder inputs. Works in a temporary directory."""
import json
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import release_gate  # noqa: E402


def run(status="RESOLVED", evidence="kanıt", source="hazır", license_file=True, raw=None):
    with tempfile.TemporaryDirectory() as d:
        root = pathlib.Path(d)
        (root / "licenses").mkdir()
        entry = {"id": "X-1", "component": "c", "needs": "n", "status": status, "blocks": ["binary"], "evidence": evidence}
        (root / "licenses/blockers.json").write_text(raw if raw is not None else json.dumps({"schema": 1, "blockers": [entry]}), encoding="utf-8")
        (root / "SOURCE_CODE.md").write_text(source, encoding="utf-8")
        if license_file:
            (root / "LICENSE").write_text("x", encoding="utf-8")
        return release_gate.main(["--target", "binary"], root=root)


assert run() == 0
assert run(status="DOCUMENTED LIMITATION") == 0
assert run(status="PENDING LEGAL REVIEW") == 1
assert run(status="PENDING UPSTREAM CONFIRMATION") == 1
assert run(source="adres: [DOLDURULACAK]") == 1
assert run(license_file=False) == 1
assert run(evidence=" ") == 2
assert run(status="HAZIR") == 2
assert run(raw="{") == 2
assert run(raw='{"schema": 1, "blockers": []}') == 2
print("release_gate tests passed")
