#!/usr/bin/env python3
"""QML/C++ API surface dump (iteration 12): from the moc metatypes JSON writes the property / method / signal / enum
list of every QObject class as sorted, line based text and compares it with the baseline file.

AppController facade contract: Q_PROPERTY, Q_INVOKABLE, signal names/signatures must NOT CHANGE with a refactor.
Order (index) and line numbers are not in the dump: only name + type + access.

Use:
  qml-api-surface.py --build-dir C:\\sona-it12-build\\client --baseline tests/qml_api_surface.txt          # compare (CTest)
  qml-api-surface.py --build-dir C:\\sona-it12-build\\client --update tests/qml_api_surface.txt            # write the baseline
Exit code: 0 same, 1 differs, 2 input error.
"""
import argparse
import difflib
import glob
import json
import os
import sys


def args_sig(m):
    return ",".join(f"{a.get('type', '?')} {a.get('name', '')}".strip() for a in m.get("arguments", []))


def dump(metatypes_files):
    lines = []
    for path in metatypes_files:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        for entry in data:
            for c in entry.get("classes", []):
                cls = c["qualifiedClassName"]
                for p in c.get("properties", []):
                    flags = []
                    if p.get("constant"):
                        flags.append("constant")
                    if p.get("write"):
                        flags.append("write=" + p["write"])
                    if p.get("notify"):
                        flags.append("notify=" + p["notify"])
                    lines.append(f"{cls} property {p['type']} {p['name']} {' '.join(flags)}".rstrip())
                for m in c.get("methods", []):
                    lines.append(f"{cls} method[{m.get('access', '?')}] {m.get('returnType', 'void')} {m['name']}({args_sig(m)})")
                for m in c.get("slots", []):
                    lines.append(f"{cls} slot[{m.get('access', '?')}] {m.get('returnType', 'void')} {m['name']}({args_sig(m)})")
                for m in c.get("signals", []):
                    lines.append(f"{cls} signal {m['name']}({args_sig(m)})")
                for e in c.get("enums", []):
                    vals = ",".join(e.get("values", []))
                    lines.append(f"{cls} enum {e.get('name', '?')} {{{vals}}}")
    return sorted(set(lines))


def find_metatypes(build_dir):
    files = sorted(glob.glob(os.path.join(build_dir, "meta_types", "*metatypes.json")))
    return [x for x in files if "qmltyperegistrations" not in x]


def main():
    for st in (sys.stdout, sys.stderr):
        st.reconfigure(encoding="utf-8")   # non-ASCII characters in the Windows console/CTest redirection
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", required=True, help="client build folder (contains meta_types/)")
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--baseline", help="compare with the baseline file")
    g.add_argument("--update", help="write the baseline to this file")
    a = ap.parse_args()

    files = find_metatypes(a.build_dir)
    if not files:
        print(f"ERROR: no metatypes JSON found in {a.build_dir}\\meta_types", file=sys.stderr)
        return 2
    cur = dump(files)
    if not any(l.startswith("AppController ") for l in cur):
        print("ERROR: AppController is not in the metatypes", file=sys.stderr)
        return 2

    if a.update:
        with open(a.update, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(cur) + "\n")
        n = {k: sum(1 for l in cur if l.startswith("AppController " + k)) for k in ("property", "method", "signal")}
        print(f"baseline written: {a.update}  ({len(cur)} lines; AppController {n})")
        return 0

    with open(a.baseline, encoding="utf-8") as f:
        base = [l.rstrip("\n") for l in f if l.strip()]
    if base == cur:
        print(f"QML API surface UNCHANGED ({len(cur)} lines)")
        return 0
    print("QML API surface CHANGED:")
    for l in difflib.unified_diff(base, cur, "taban", "now", lineterm="", n=0):
        print(l)
    return 1


if __name__ == "__main__":
    sys.exit(main())
