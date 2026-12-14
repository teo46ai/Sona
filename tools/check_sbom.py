#!/usr/bin/env python3
"""Tool-free structure/semantics check for SPDX 2.3 JSON (NOT the official schema validator).

Checks: required document fields, SPDXID format and uniqueness, relationship targets, presence of DESCRIBES,
that ids in license expressions are known (the used subset of the SPDX list or LicenseRef-),
SHA-256 format and -- if --package-root is given -- that file checksums match the real files.
Use: python tools/check_sbom.py docs/sbom/*.spdx.json [--package-root C:\\sona-it19-test\\Sona]
"""
import argparse, hashlib, json, os, re, sys

KNOWN = {"MIT", "CC0-1.0", "CC-BY-4.0", "OFL-1.1", "MIT-0", "ISC", "BSD-3-Clause", "Unlicense", "BSL-1.0", "Apache-2.0", "NOASSERTION", "NONE",
         "GPL-2.0-only", "GPL-2.0-or-later", "GPL-3.0-only", "GPL-3.0-or-later", "LGPL-3.0-only", "AGPL-3.0-or-later",
         "AND", "OR", "WITH", "(", ")"}
ID = re.compile(r"^SPDXRef-[A-Za-z0-9.\-]+$")


def lic_ids(expr):
    return [t for t in re.findall(r"LicenseRef-[A-Za-z0-9.\-]+|[A-Za-z0-9.\-+]+|\(|\)", expr)]


def check(path, root):
    d = json.load(open(path, encoding="utf-8")); errs = []
    for k in ("spdxVersion", "dataLicense", "SPDXID", "name", "documentNamespace", "creationInfo", "packages"):
        if k not in d: errs.append(f"document field missing: {k}")
    if d.get("spdxVersion") != "SPDX-2.3": errs.append("spdxVersion is not SPDX-2.3")
    if d.get("dataLicense") != "CC0-1.0": errs.append("dataLicense is not CC0-1.0")
    if d.get("SPDXID") != "SPDXRef-DOCUMENT": errs.append("wrong document SPDXID")
    ci = d.get("creationInfo", {})
    if not re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", ci.get("created", "")): errs.append("created format")
    if not all(re.match(r"^(Tool|Person|Organization): ", c) for c in ci.get("creators", [])) or not ci.get("creators"):
        errs.append("creators format")
    ids, refs = set(["SPDXRef-DOCUMENT"]), {x["licenseId"] for x in d.get("hasExtractedLicensingInfos", [])}
    for p in d.get("packages", []):
        for k in ("SPDXID", "name", "downloadLocation", "filesAnalyzed"):
            if k not in p: errs.append(f"package field missing {k}: {p.get('name')}")
        if not ID.match(p.get("SPDXID", "")): errs.append(f"SPDXID format: {p.get('SPDXID')}")
        if p.get("SPDXID") in ids: errs.append(f"yinelenen SPDXID: {p.get('SPDXID')}")
        ids.add(p.get("SPDXID"))
    files = d.get("files", [])
    for f in files:
        if f["SPDXID"] in ids: errs.append(f"yinelenen SPDXID: {f['SPDXID']}")
        ids.add(f["SPDXID"])
        for c in f.get("checksums", []):
            if c["algorithm"] == "SHA256" and not re.fullmatch(r"[0-9a-f]{64}", c["checksumValue"]): errs.append(f"SHA256 format: {f['fileName']}")
        if root:
            fp = os.path.join(root, f["fileName"].replace("./Sona/", "", 1).replace("/", os.sep))
            if not os.path.isfile(fp): errs.append(f"file missing: {f['fileName']}")
            else:
                h = hashlib.sha256(open(fp, "rb").read()).hexdigest()
                if h != f["checksums"][0]["checksumValue"]: errs.append(f"SHA-256 mismatch: {f['fileName']}")
    if root:   # the reverse: is every .dll/.exe of the package in the SBOM
        listed = {f["fileName"].replace("./Sona/", "", 1) for f in files}
        for dp, _, fn in os.walk(root):
            for n in fn:
                if n.lower().endswith((".dll", ".exe", ".ttf")):
                    rel = os.path.relpath(os.path.join(dp, n), root).replace(os.sep, "/")
                    if rel not in listed: errs.append(f"SBOM'da olmayan ikili: {rel}")
    for r in d.get("relationships", []):
        for k in ("spdxElementId", "relatedSpdxElement"):
            if r[k] not in ids: errs.append(f"undefined relationship target: {r[k]}")
    if not any(r["relationshipType"] == "DESCRIBES" for r in d.get("relationships", [])): errs.append("no DESCRIBES relationship")
    for p in d.get("packages", []):
        for fld in ("licenseDeclared", "licenseConcluded"):
            for t in lic_ids(p.get(fld, "NOASSERTION")):
                if t.startswith("LicenseRef-"):
                    if t not in refs: errs.append(f"{p['name']}: {t} missing from hasExtractedLicensingInfos")
                elif t not in KNOWN: errs.append(f"{p['name']}: unknown license id {t}")
    return d, errs


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("sbom", nargs="+"); ap.add_argument("--package-root")
    a = ap.parse_args(); bad = 0
    for p in a.sbom:
        root = a.package_root if "windows" in os.path.basename(p) else None
        d, e = check(p, root)
        print(("OK  " if not e else "FAIL"), p, f"packages={len(d['packages'])} files={len(d.get('files', []))}", "(package root verified)" if root else "")
        for x in e[:20]: print("   -", x)
        bad += bool(e)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
