#!/usr/bin/env python3
"""Inventory for export to the public repository. DRY RUN ONLY: writes no file, archive or package.

  python tools/public_inventory.py              class summary, blockers and scan results
  python tools/public_inventory.py --list       class of every file

Exit code: 1 = publication blocker, 0 = no blocker among those this tool checks (still does not mean "safe to publish").
The scan is pattern based and looks only at tracked text files; it does not print the values it finds.
"""
import argparse
import collections
import fnmatch
import pathlib
import re
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import release_gate  # noqa: E402

REPO = pathlib.Path(__file__).resolve().parent.parent

# The first matching rule wins. (class, export decision, patterns)
RULES = [
    ("signing-key", "ASLA", ["*.pem", "*.sonakey", "*.key", "*.p12", "*.pfx", "*update-test-keys/*"]),
    ("machine-specific", "HAYIR", ["client/.qmlls.ini", ".caveman.json", ".serena/*", ".claude/*", ".vscode/*", "probe"]),
    ("experimental-build", "EVET", ["experimental/rnnoise-legacy.cmake"]),   # contains the client/CMakeLists option
    ("experimental", "HAYIR", ["experimental/*"]),
    ("sound-candidates", "HAYIR", ["sounds-candidates/*"]),            # the approved ones are in sounds/
    ("licensed-asset", "EVET", ["sounds/*", "client/assets/*"]),        # CC0 sounds; logo: owner statement; Noto: OFL
    ("public-asset", "EVET", ["docs/assets/*"]),                       # README images (synthetic data)
    ("screenshot", "ONAY", ["docs/*.png", "docs/img/*"]),
    ("security-audit", "ONAY", ["docs/ENGINEERING_AUDIT.md", "docs/FINAL_ENGINEERING_AUDIT.md",
                                "docs/FINAL_SECURITY_AUDIT.md",
                                "docs/TECHNICAL_DEBT_REGISTER.md"]),
    ("private-dev-doc", "ONAY", ["CLAUDE.md", "docs/AI_WORKFLOW.md", "docs/HANDOFF.md", "docs/*_PLAN.md",
                                 "docs/ITERATION_*", "docs/ICON_SET_PROPOSAL.md", "docs/dev/*", "docs/i18n_progress.json",
                                 "docs/OPEN_SOURCE_READINESS.md", "docs/license-proposal/*",
                                 "docs/PERFORMANCE_BASELINE.md"]),
    ("license-notice", "EVET", ["LICENSE", "REUSE.toml", "licenses/*", "THIRD_PARTY_NOTICES.md", "SOURCE_CODE.md",
                                "docs/sbom/*", "third_party/*VERSION*"]),
    ("third-party-source", "EVET", ["third_party/*", "client/third_party/*"]),
    ("tests", "EVET", ["tests/*"]),
    ("public-doc", "EVET", ["*.md", "docs/*.md"]),
    ("source", "EVET", ["client/*", "server/*", "common/*", "updater/*", "cmake/*", "scripts/*", "tools/*",
                        "sdk/*", ".github/*", "CMakeLists.txt", "vcpkg.json", ".gitignore", ".gitattributes"]),
]

SCANS = [
    ("private-key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----\s*[A-Za-z0-9+/]{20}")),
    ("token", re.compile(r"\b(AKIA[0-9A-Z]{16}|gh[pousr]_[A-Za-z0-9]{30,}|xox[baprs]-[A-Za-z0-9-]{10,})")),
    ("personal-path", re.compile(r"(?i)[A-Z]:\\{1,2}Users\\{1,2}(?!<)[A-Za-z0-9._-]+|/home/(?!<)[a-z][a-z0-9_-]*/")),
    ("public-ipv4", re.compile(r"(?<![\w.])(?:\d{1,3}\.){3}\d{1,3}(?![\w.])")),
]
# documentation example ranges, private/local networks and public DNS
BENIGN_IP = re.compile(r"^(0\.|10\.|127\.|169\.254\.|172\.(1[6-9]|2\d|3[01])\.|192\.168\.|192\.0\.2\.|198\.51\.100\.|"
                       r"198\.1[89]\.|203\.0\.113\.|22[4-9]\.|23\d\.|255\.|1\.1\.1\.1$|8\.8\.8\.8$)")
BINARY = {".png", ".ico", ".wav", ".mp3", ".jpg", ".gif", ".zip", ".pdf", ".pptx"}


def classify(path):
    for name, decision, patterns in RULES:
        if any(fnmatch.fnmatch(path, p) for p in patterns):
            return name, decision
    return "unclassified", "ONAY"


def scan(path):
    if path.startswith("third_party/") or pathlib.Path(path).suffix.lower() in BINARY:
        return
    try:
        text = (REPO / path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return
    for number, line in enumerate(text.splitlines(), 1):
        for kind, rx in SCANS:
            for m in rx.finditer(line):
                if kind == "public-ipv4" and (BENIGN_IP.match(m.group()) or
                                              any(int(x) > 255 for x in m.group().split("."))):
                    continue
                yield kind, number


def blockers():
    """Source publication blockers (same record as the release gate)."""
    return release_gate.open_items(REPO, "source")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    out = subprocess.run(["git", "-C", str(REPO), "ls-files", "-z"], capture_output=True, check=True).stdout
    files = [f for f in out.decode("utf-8").split("\0") if f]

    counts = collections.Counter(classify(f) for f in files)
    print(f"DRY-RUN: {len(files)} tracked files; nothing was written.\n")
    if a.list:
        for f in files:
            name, decision = classify(f)
            print(f"{decision:7} {name:22} {f}")
        print()
    for (name, decision), n in sorted(counts.items()):
        print(f"  {name:22} {decision:7} {n}")

    hits = [(kind, f, line) for f in files for kind, line in scan(f)]
    print(f"\nScan: {len(hits)} matches (values hidden; review each by hand)")
    for kind, f, line in hits:
        print(f"  {kind:14} {f}:{line}")

    found = blockers()
    if found:
        print("\nNOT READY TO PUBLISH:")
        for b in found:
            print("  - " + b)
        return 1
    print("\nNo blocker among those the tool checks. This does not show that publishing is safe or legally fine.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
