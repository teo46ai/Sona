#!/usr/bin/env python3
"""Static check for Sona activity packages: python tools/activity_lint.py <dir> [<dir> ...]

Mirrors the limits enforced by the server (Activities.h) and the client (ActivityPackage.cpp).
It is a developer aid, not a security scanner: passing it says nothing about what the code does.
"""
import os
import re
import sys

API = 4
MAX_FILES, MAX_FILE, MAX_TOTAL = 256, 8 * 1024 * 1024, 32 * 1024 * 1024
CAPS = ("state", "events", "files", "storage", "notify")
ALLOWED_IMPORTS = re.compile(
    r"^(QtQuick(\.(Controls(\.\w+)?|Templates|Layouts|Shapes|Particles|Effects|Window))?"
    r"|QtQml(\.(Base|Models|WorkerScript))?|Telsiz)$")
CALLS = {
    "state": r"activity\.(set|remove|removePrefix)\(",
    "events": r"activity\.send\(",
    "files": r"activity\.(pickAndUpload|downloadFile|deleteFile)\(",
    "storage": r"activity\.(saveLocal|loadLocal)\(",
    "notify": r"activity\.toast\(",
}


def read_conf(path):
    conf = {}
    with open(path, encoding="utf-8-sig") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#") and "=" in line:
                k, v = line.split("=", 1)
                conf[k.strip().lower()] = v.strip()
    return conf


def lint(root):
    errors, warnings = [], []
    conf_path = os.path.join(root, "activity.conf")
    if not os.path.isfile(conf_path):
        return ["activity.conf is missing"], warnings
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,48}", os.path.basename(os.path.abspath(root))):
        errors.append("folder name (the activity id) must match [A-Za-z0-9_-]{1,48}")
    conf = read_conf(conf_path)

    entry = conf.get("entry", "main.qml")
    if not os.path.isfile(os.path.join(root, entry)):
        errors.append(f"entry file not found: {entry}")
    api = conf.get("api", conf.get("sdk", ""))
    if api and (not api.isdigit() or not 1 <= int(api) <= API):
        errors.append(f"api must be 1..{API}, got {api!r}")

    declared = None
    if "capabilities" in conf:
        declared = {c.strip().lower() for c in conf["capabilities"].split(",") if c.strip()}
        for c in sorted(declared - set(CAPS)):
            warnings.append(f"unknown capability: {c}")
    else:
        warnings.append("no 'capabilities' key: the package is granted all of them")

    files, total, seen = 0, 0, set()
    for base, dirs, names in os.walk(root):
        for name in names:
            path = os.path.join(base, name)
            rel = os.path.relpath(path, root).replace(os.sep, "/")
            if os.path.islink(path):
                errors.append(f"symlink: {rel}")
                continue
            if rel.lower() in seen:
                errors.append(f"paths differ only by case: {rel}")
            seen.add(rel.lower())
            size = os.path.getsize(path)
            files, total = files + 1, total + size
            if size > MAX_FILE:
                errors.append(f"file over 8 MB: {rel}")
            if not rel.endswith((".qml", ".js")):
                continue
            with open(path, encoding="utf-8-sig", errors="replace") as f:
                text = f.read()
            code = re.sub(r"/\*.*?\*/|(?<![:\"'])//[^\n]*", "", text, flags=re.S)
            for mod in re.findall(r"^\s*\.?import\s+([A-Za-z][\w.]*)", code, flags=re.M):
                if not ALLOWED_IMPORTS.match(mod):
                    errors.append(f"{rel}: import not available to activities: {mod}")
            if re.search(r"\bXMLHttpRequest\b|https?://", code):
                warnings.append(f"{rel}: network access is blocked for activities")
            if declared is not None:
                for cap, pattern in CALLS.items():
                    if cap not in declared and re.search(pattern, code):
                        errors.append(f"{rel}: uses '{cap}' but does not declare it")
    if files > MAX_FILES:
        errors.append(f"too many files: {files} > {MAX_FILES}")
    if total > MAX_TOTAL:
        errors.append(f"package over 32 MB: {total} bytes")
    return errors, warnings


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    failed = False
    for root in sys.argv[1:]:
        if not os.path.isdir(root):
            continue
        errors, warnings = lint(root)
        failed |= bool(errors)
        print(f"{'FAIL' if errors else 'ok  '} {root}")
        for e in errors:
            print(f"  error: {e}")
        for w in warnings:
            print(f"  warning: {w}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
