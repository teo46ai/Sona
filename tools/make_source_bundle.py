#!/usr/bin/env python3
"""Collects the source archives corresponding to the distributed Windows binaries (GPL/LGPL).

  python tools/make_source_bundle.py --package <dist/Sona> --qt-src <Qt archives> --extra <rnnoise/miniz>
      [--vcpkg C:/vcpkg] [--miniaudio <miniaudio-src git tree>] [--write --out <empty dir>]

Dry run by default: verifies inputs and digests, writes nothing. No network access. The Sona source is taken from HEAD
with the public_export.py selection. No bit for bit reproducibility is claimed.
SPDX-License-Identifier: MIT
"""
import argparse
import hashlib
import io
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import public_export as export  # noqa: E402

REPO = export.REPO
PORTS = ["ffmpeg", "x264", "libvpl", "ffnvcodec", "amd-amf", "opus", "speexdsp"]
# Helper ports that drive the build of these ports (all 15 ports installed in a clean build = PORTS + these)
HELPER_PORTS = ["ffmpeg-bin2c", "pkgconf", "vcpkg-cmake", "vcpkg-cmake-config", "vcpkg-cmake-get-vars",
                "vcpkg-make", "vcpkg-pkgconfig-get-modules", "vcpkg-tool-meson"]
# upstream archives under vcpkg downloads/
ARCHIVES = ["ffmpeg-ffmpeg-n9.1.tar.gz", "videolan-x264-b35605ace3ddf7c1a5d67a2eb553f034aef41d55.tar.gz",
            "intel-libvpl-v2.17.0.tar.gz", "FFmpeg-nv-codec-headers-n13.1.15.0.tar.gz", "AMF-headers-v1.5.3.tar.gz",
            "xiph-opus-v1.6.1.tar.gz", "speexdsp-1.2.1.tar.gz"]
QT = {"qtbase": "56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80",
      "qtdeclarative": "1f03a2b8f5588b4face7da87926e9b2c1372b3a32157c52df07a75067a9db1af",
      "qtsvg": "35eb516460f00f264eb504baa253432384351cf23fb9980a5857190e8deef438",
      "qtmultimedia": "32e82307d783172a3b984cc3c47c5e4e8b819cee3cbfc702c7012c47f15f6b01",
      "qttranslations": "c3c61d79c3d8fe316a20b3617c64673ce5b5519b2e45535f49bee313152fa531"}


def digest(path, algo="sha256"):
    h = hashlib.new(algo)
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def need(path, expected=None, algo="sha256"):
    if not path.is_file():
        raise SystemExit("Eksik girdi: %s" % path)
    value = digest(path, algo)
    if expected and value != expected.lower():
        raise SystemExit("Digest mismatch: %s" % path.name)
    return value


def cmake_hash(file, url_part):
    text = (REPO / file).read_text(encoding="utf-8")
    m = re.search(re.escape(url_part) + r"\s*\n\s*URL_HASH SHA256=([0-9a-fA-F]{64})", text)
    if not m:
        raise SystemExit("Digest not found in CMake: " + url_part)
    return m[1]


def add_bytes(tar, name, data):
    info = tarfile.TarInfo(name)
    info.size, info.mode = len(data), 0o644
    tar.addfile(info, io.BytesIO(data))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("--package", "--qt-src", "--extra", "--miniaudio"):
        ap.add_argument(name, required=True)
    ap.add_argument("--vcpkg", default="C:/vcpkg")
    ap.add_argument("--rnnoise", choices=["0.2", "0.1.1", "off"], default="0.2")
    ap.add_argument("--rnnoise-src", help="Git tree for --rnnoise 0.1.1 (experimental/)")
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--out")
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    vcpkg, extra, qt = pathlib.Path(a.vcpkg), pathlib.Path(a.extra), pathlib.Path(a.qt_src)
    baseline = json.loads((REPO / "vcpkg.json").read_text(encoding="utf-8"))["builtin-baseline"]
    commit = export.git("rev-parse", "HEAD").decode().strip()

    deps = {}
    for name in ARCHIVES:
        p = vcpkg / "downloads" / name
        deps[name] = (p, need(p, algo="sha512"))
    # match with the SHA-512 in the portfile (the downloaded archive is the right one)
    portfiles = "".join(f.read_text(encoding="utf-8", errors="replace")
                        for port in PORTS for f in (vcpkg / "ports" / port).glob("*.cmake"))
    unmatched = [n for n, (_p, h) in deps.items() if h not in portfiles.lower()]
    rnnoise = [("rnnoise-0.2.tar.gz", cmake_hash("client/CMakeLists.txt", "rnnoise-0.2.tar.gz"))] if a.rnnoise == "0.2" else []
    for name, expected in (*rnnoise,
                           ("miniz-3.0.2.zip", cmake_hash("cmake/SonaUpdate.cmake", "miniz-3.0.2.zip"))):
        deps[name] = (extra / name, need(extra / name, expected))
    qtfiles = {m: qt / ("%s-everywhere-src-6.8.3.tar.xz" % m) for m in QT}
    for m, p in qtfiles.items():
        need(p, QT[m])
    package = pathlib.Path(a.package)
    binaries = {f.relative_to(package).as_posix(): digest(f) for f in sorted(package.rglob("*"))
                if f.suffix.lower() in (".exe", ".dll")}
    head = subprocess.run(["git", "-C", str(vcpkg), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    if head != baseline:
        raise SystemExit("vcpkg HEAD (%s) differs from the baseline" % head[:12])
    ma_head = subprocess.run(["git", "-C", a.miniaudio, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    ma_want = re.search(r"TELSIZ_MINIAUDIO_COMMIT (\w{40})", (REPO / "client/CMakeLists.txt").read_text(encoding="utf-8"))[1]
    if ma_head != ma_want:
        raise SystemExit("miniaudio commit differs")
    files = export.selection()
    # The minimal FFmpeg DLL carries --disable-everything in its configuration; its port is inside the Sona source
    minimal = b"--disable-everything" in (package / "avcodec-63.dll").read_bytes()
    ports = [x for x in PORTS if not (minimal and x == "ffmpeg")]
    if minimal and "cmake/vcpkg-ports/ffmpeg/portfile.cmake" not in files:
        raise SystemExit("Minimal FFmpeg port missing in HEAD")
    if a.rnnoise == "0.1.1":
        files["experimental/rnnoise-legacy.cmake"] = (REPO / "experimental/rnnoise-legacy.cmake").read_bytes()
    if a.rnnoise == "0.1.1":
        head011 = subprocess.run(["git", "-C", a.rnnoise_src, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        if head011 != "6cbfd53eb348a8d394e0757b4025c6ded34eb2b6":
            raise SystemExit("RNNoise 0.1.1 commit differs")
    manifest = {"sourceCommit": commit, "vcpkgBaseline": baseline, "miniaudioCommit": ma_head,
                "dependencyArchives": {n: h for n, (_p, h) in deps.items()},
                "archivesNotFoundInPortfiles": unmatched, "qtSourceArchives": QT, "distributedBinaries": binaries,
                "build": "scripts/build-windows.ps1; docs/BUILD_AND_TEST.md; SOURCE_CODE.md",
                "profile": {"ffmpeg": "minimal (cmake/vcpkg-ports)" if minimal else "vcpkg", "rnnoise": a.rnnoise},
                "bitForBitReproducible": False}
    print("verified: %d Sona files, %d dependency archives, %d Qt archives, %d binaries; without SHA-512 in the portfile: %s"
          % (len(files), len(deps), len(QT), len(binaries), unmatched or "none"))
    if not a.write:
        print("DRY-RUN: nothing was written.")
        return 0
    if not a.out:
        raise SystemExit("--out is required with --write")
    out = pathlib.Path(a.out)
    if out.exists() and any(out.iterdir()):
        raise SystemExit("Target directory is not empty: %s" % out)
    out.mkdir(parents=True, exist_ok=True)      # flat layout: every file is directly a GitHub release asset
    with tarfile.open(out / "Sona-Corresponding-Source.tar.gz", "w:gz") as tar:
        for name, data in sorted(files.items()):
            add_bytes(tar, "Sona-source/" + name, data)
        add_bytes(tar, "Sona-source/SOURCE_MANIFEST.json", json.dumps(manifest, indent=1).encode())
    for name, (p, _h) in deps.items():
        shutil.copyfile(p, out / name)
    for p in qtfiles.values():
        shutil.copyfile(p, out / p.name)
    if a.rnnoise == "0.1.1":
        subprocess.run(["git", "-C", a.rnnoise_src, "archive", "--format=tar.gz", "-o",
                        str((out / "rnnoise-0.1.1.tar.gz").resolve()), "HEAD"], check=True)
    # portfile, patches, triplets and vcpkg helper scripts (in the minimal build the FFmpeg port is inside the Sona source)
    subprocess.run(["git", "-C", str(vcpkg), "archive", "--format=tar.gz", "-o", str((out / "vcpkg-ports.tar.gz").resolve()),
                    baseline, "--", "LICENSE.txt", "triplets", "scripts", "versions/baseline.json",
                    *["ports/" + p for p in ports + HELPER_PORTS]], check=True)
    subprocess.run(["git", "-C", a.miniaudio, "archive", "--format=tar.gz", "-o",
                    str((out / "miniaudio-0.11.21.tar.gz").resolve()), ma_head], check=True)
    sums = ["%s  %s" % (digest(f), f.name) for f in sorted(out.iterdir()) if f.is_file()]
    (out / "SHA256SUMS-sources.txt").write_text("\n".join(sums) + "\n", encoding="ascii")
    print("Written: %s (%d files)" % (out, len(sums)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
