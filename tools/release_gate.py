#!/usr/bin/env python3
"""Release gate: stops official distribution while a license blocker is open (fail closed).

  python tools/release_gate.py --target source|binary|update

Exit: 0 no blocker, 1 blocker, 2 input unreadable/broken (counts as a blocker). There is no bypass option:
a blocker is closed only by updating its record in licenses/blockers.json with evidence.
SPDX-License-Identifier: MIT
"""
import argparse
import json
import pathlib
import sys

REPO = pathlib.Path(__file__).resolve().parent.parent
CLOSED = {"RESOLVED", "DOCUMENTED LIMITATION"}
OPEN = {"PENDING USER APPROVAL", "PENDING UPSTREAM CONFIRMATION", "PENDING LEGAL REVIEW"}
PLACEHOLDERS = ("[DOLDURULACAK", "{{")


def open_items(root, target):
    data = json.loads((root / "licenses/blockers.json").read_text(encoding="utf-8"))
    if data.get("schema") != 1 or not data.get("blockers"):
        raise ValueError("blockers.json: unexpected format")
    out, seen = [], set()
    for b in data["blockers"]:
        if b["id"] in seen or b["status"] not in CLOSED | OPEN or not b["evidence"].strip():
            raise ValueError("blockers.json: invalid record %s" % b.get("id"))
        seen.add(b["id"])
        if b["status"] in OPEN and target in b["blocks"]:
            out.append("%s [%s] %s — %s" % (b["id"], b["status"], b["component"], b["needs"]))
    if target != "source":
        text = (root / "SOURCE_CODE.md").read_text(encoding="utf-8")
        if any(p in text for p in PLACEHOLDERS):
            out.append("SOURCE_CODE.md contains an unfilled placeholder")
    if not (root / "LICENSE").is_file():
        out.append("No LICENSE file in the root")
    return out


def main(argv=None, root=REPO):
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", required=True, choices=["source", "binary", "update"])
    a = ap.parse_args(argv)
    try:
        items = open_items(root, a.target)
    except (OSError, ValueError, KeyError, TypeError) as e:
        print("Release gate input could not be read: %s" % e)
        return 2
    for i in items:
        print("- " + i)
    return 1 if items else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
