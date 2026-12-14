#!/usr/bin/env python3
"""Generates Qt's license and third party attribution texts from the official module source archives.

  python tools/qt_attributions.py <qt*-everywhere-src-6.8.3.tar.xz bulunan dizin>

Archives are downloaded from download.qt.io/archive/qt/6.8/6.8.3/submodules/ and verified with .sha256.
Every `qt_attribution.json` record (under src/) and the module's LICENSES/ texts are copied verbatim.
Archives are not extracted to disk; only the relevant members are read. No network access.
SPDX-License-Identifier: MIT
"""
import json
import pathlib
import posixpath
import shutil
import sys
import tarfile

REPO = pathlib.Path(__file__).resolve().parent.parent
MODULES = ["qtbase", "qtdeclarative", "qtsvg", "qtmultimedia", "qttranslations"]
# Source parts that do not enter the package (tests, build tool, SQL driver, other platforms)
SKIP_DIRS = ("src/testlib/", "src/plugins/sqldrivers/", "src/tools/", "src/dbus/", "src/android/", "src/wasm/")


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    src = pathlib.Path(sys.argv[1])
    out = REPO / "licenses/qt"
    shutil.rmtree(out, ignore_errors=True)
    (out / "LICENSES").mkdir(parents=True)
    md = ["# Qt 6.8.3 üçüncü taraf atıfları", "",
          "Resmî modül kaynak arşivlerindeki `qt_attribution.json` kayıtlarından ve lisans dosyalarından",
          "`tools/qt_attributions.py` ile üretildi (%s). Liste ihtiyatlıdır: modülün `src/` atıflarını kapsar," % ", ".join(MODULES),
          "her birinin pakete giren DLL'lerde derlendiği ayrıca doğrulanmadı. Qt'nin kendisi LGPL-3.0 ile kullanılır",
          "(`../Qt-LGPL-3.0.txt`, `../GPL-3.0-or-later.txt`). Genel lisans metinleri: `LICENSES/`.", ""]
    count = 0
    for mod in MODULES:
        with tarfile.open(src / ("%s-everywhere-src-6.8.3.tar.xz" % mod), "r:xz") as tar:
            files = {m.name.split("/", 1)[1]: m for m in tar if m.isfile() and "/" in m.name}

            def read(rel):
                return tar.extractfile(files[rel]).read().decode("utf-8", "replace")

            for rel in sorted(files):
                if rel.startswith("LICENSES/"):
                    (out / "LICENSES" / posixpath.basename(rel)).write_text(read(rel), encoding="utf-8", newline="\n")
            for rel in sorted(files):
                if not (rel.startswith("src/") and rel.endswith("qt_attribution.json")) or rel.startswith(SKIP_DIRS):
                    continue
                data = json.loads(read(rel), strict=False)
                for e in data if isinstance(data, list) else [data]:
                    count += 1
                    cr = e.get("Copyright") or e.get("CopyrightFile") or "belirtilmemiş"
                    if "CopyrightFile" in e and "Copyright" not in e:
                        cr = read(posixpath.normpath(posixpath.join(posixpath.dirname(rel), e["CopyrightFile"])))
                    md += ["## %s (%s)" % (e["Name"], mod), "", "- Sürüm: %s" % (e.get("Version") or "belirtilmemiş"),
                           "- Lisans: `%s`" % (e.get("LicenseId") or e.get("License")),
                           "- Kaynak: `%s`" % posixpath.dirname(rel), "", "```",
                           "\n".join(cr) if isinstance(cr, list) else cr.strip(), "```", ""]
                    names = e.get("LicenseFiles") or ([e["LicenseFile"]] if e.get("LicenseFile") else [])
                    for n in names:
                        target = posixpath.normpath(posixpath.join(posixpath.dirname(rel), e.get("Path", ""), n))
                        if target not in files:
                            target = posixpath.normpath(posixpath.join(posixpath.dirname(rel), n))
                        md += ["```text", read(target).strip().replace("```", "'''"), "```", ""]
    (out / "ATTRIBUTIONS.md").write_text("\n".join(md), encoding="utf-8", newline="\n")
    print("%d attributions, %d generic license texts" % (count, len(list((out / "LICENSES").iterdir()))))


if __name__ == "__main__":
    main()
