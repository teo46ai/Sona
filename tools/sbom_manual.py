# Hand written SPDX SBOM generator (data from the same sources as docs/DEPENDENCY_INVENTORY.md; not tool output).
# Use: python tools/sbom_manual.py docs/sbom <package directory (…/Sona)>   (digests computed from the real files)
# Verify: python tools/check_sbom.py docs/sbom/*.spdx.json [--package-root <package>\Sona]
import hashlib, json, pathlib, re, sys
out_dir = sys.argv[1]
REPO = pathlib.Path(__file__).resolve().parent.parent
package = pathlib.Path(sys.argv[2])


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def listing(root, prefix, paths, lic=None):
    return [{"SPDXID": "SPDXRef-File-%s-%d" % (prefix.strip("./").replace("/", "-") or "f", i),
             "fileName": prefix + f.relative_to(root).as_posix(),
             "checksums": [{"algorithm": "SHA256", "checksumValue": sha(f)}],
             "licenseConcluded": "NOASSERTION", "licenseInfoInFiles": [lic or "NOASSERTION"],
             "copyrightText": "NOASSERTION", "comment": "%d bayt" % f.stat().st_size} for i, f in enumerate(paths)]


NOW = "2026-12-13T00:00:00Z"
NA = "NOASSERTION"
# depo adresi: cmake/repository.json (tek kaynak)
NS = "https://github.com/%s/spdx/" % json.loads(
    (pathlib.Path(__file__).resolve().parent.parent / "cmake/repository.json").read_text(encoding="utf-8"))["repository"]


def pkg(spdxid, name, ver, lic_decl, dl, comment, ext=None, supplier=NA, files_analyzed=False):
    p = {"SPDXID": "SPDXRef-" + spdxid, "name": name, "versionInfo": ver or NA,
         "downloadLocation": dl or NA, "filesAnalyzed": files_analyzed,
         "licenseConcluded": NA, "licenseDeclared": lic_decl or NA,
         "copyrightText": NA, "supplier": supplier, "comment": comment}
    if ext:
        p["externalRefs"] = ext
    return p


def purl(t, n, v):
    return [{"referenceCategory": "PACKAGE-MANAGER", "referenceType": "purl",
             "referenceLocator": f"pkg:{t}/{n}@{v}"}]


# ---- Common: verified components (same source as docs/DEPENDENCY_INVENTORY.md) ----
QT_LIC = "LGPL-3.0-only OR GPL-3.0-only OR GPL-2.0-only OR LicenseRef-Qt-Commercial"
comps = [
    ("Qt", "Qt (Core, Gui, Widgets, Svg, Quick, QuickControls2, Multimedia, Network, Qml)", "6.8.3", QT_LIC,
     "https://download.qt.io/archive/qt/6.8/6.8.3/submodules/",
     "Dinamik (DLL). Sürüm: C:/Qt/6.8.3/msvc2022_64/sbom/*.spdx.json ve Qt6Core.dll ProductVersion. Qt'nin dahili paketlenmiş üçüncü taraf kodu (pcre2, zlib, libpng, libjpeg-turbo, freetype, harfbuzz, double-conversion, md4c ...) Qt SBOM'unda listelidir."),
    ("FFmpeg", "FFmpeg (libavcodec, libavutil, libswscale)", "9.1 (vcpkg port 9.1#2)", "GPL-2.0-or-later",
     "git+https://github.com/ffmpeg/ffmpeg@n9.1",
     "Dinamik (avcodec-63.dll, avutil-61.dll, swscale-10.dll). Gömülü yapılandırma: --enable-gpl --enable-libx264 --enable-libvpl --enable-amf --enable-ffnvcodec; --enable-nonfree ve --enable-version3 YOK (avcodec-63.dll içinden doğrulandı); 'libavcodec license: GPL version 2 or later'. Sona minimal yapısı (cmake/vcpkg-ports/ffmpeg): --disable-everything + h264 çözücü, libx264/nvenc/amf/qsv/mf kodlayıcı, d3d11va/dxva2."),
    ("x264", "x264", "0.165.3222 (vcpkg)", "GPL-2.0-or-later", "https://code.videolan.org/videolan/x264",
     "Dinamik (libx264-165.dll). Kaynak commit b35605ace3ddf7c1a5d67a2eb553f034aef41d55; arşiv SHA-512 vcpkg portfile ile eşleşti. GPL başlıklı 224 dosyanın 223'ü 'version 2 ... or (at your option) any later version' içerir; extras/getopt.c yalnız x264 komut satırı aracına girer (Makefile SRCCLI); kütüphanenin 91 nesne dosyasında extras/ yoktur ve paketteki DLL derleme ağacındakiyle aynıdır."),
    ("libvpl", "oneVPL / libvpl dispatcher", "2.17 (vcpkg port 2.17.0#1)", "MIT", "https://github.com/intel/libvpl",
     "Dinamik (libvpl.dll). vcpkg copyright: MIT, Intel Corporation 2020."),
    ("amf", "AMD AMF headers", "1.5.3#1", "MIT", "https://github.com/GPUOpen-LibrariesAndSDKs/AMF",
     "Yalnız başlık (FFmpeg derlemesine statik girer). vcpkg copyright: MIT + standartlar bildirimi."),
    ("ffnvcodec", "nv-codec-headers (ffnvcodec)", "13.1.15.0", "MIT", "https://git.videolan.org/git/ffmpeg/nv-codec-headers.git",
     "Yalnız başlık (derleme zamanı)."),
    ("opus", "Opus", "1.6.1", "BSD-3-Clause", "https://opus-codec.org/", "Dinamik (opus.dll). vcpkg copyright: BSD-3."),
    ("speexdsp", "SpeexDSP", "1.2.1#1", "BSD-3-Clause", "https://github.com/xiph/speexdsp",
     "Dinamik (libspeexdsp.dll). vcpkg copyright: BSD-3 (Xiph.org ve diğer hak sahipleri)."),
    ("rnnoise", "RNNoise (kod)", "0.2", "BSD-3-Clause", "https://github.com/xiph/rnnoise/releases/download/v0.2/rnnoise-0.2.tar.gz",
     "FetchContent (SHA256 90fce4b0... sabit), statik. COPYING: BSD-3."),
    ("rnnoise-model", "RNNoise model ağırlıkları (src/rnnoise_data.c, SHA-256 DECE58EABCA6A722A0BD9DBC8DFADBA27ABAC1271760FAD65E1071F54717DC78)", "0.2", NA, "https://github.com/xiph/rnnoise/releases/download/v0.2/rnnoise-0.2.tar.gz",
     "Model lisansı upstream tarafından belirtilmemiş (xiph/rnnoise #284, #286 açık, bakımcı yanıtı yok) -> NOASSERTION; tahmin edilmedi. Bkz. docs/LICENSE_OBLIGATIONS.md §3."),
    ("miniaudio", "miniaudio", "0.11.21", "Unlicense OR MIT-0", "https://github.com/mackron/miniaudio",
     "FetchContent (git tag 0.11.21 = commit 4a5b74bef029b3592c54b6048650ee5f972c1a48, CMake denetler), statik tek başlık. LICENSE: Alternative 1 Public Domain/Unlicense, Alternative 2 MIT No Attribution."),
    ("miniz", "miniz", "3.0.2", "MIT", "https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip",
     "FetchContent (URL_HASH SHA256 ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5; cmake/SonaUpdate.cmake), statik: Sona.exe ve SonaUpdater.exe. Yalnız ZIP okuma/açma."),
    ("sounds", "Sona bildirim sesleri (sounds/, 10 dosya, qrc ile exe'ye gömülü)", "it24.1", "CC0-1.0", NA,
     "tools/generate_sona_sounds.py ile sentezlendi; üçüncü taraf örnek yok. Özetler kaynak SBOM'unda."),
    ("icons-table", "Çizgi ikon geometrileri (ImageProviders.cpp, 101 ikon; lucide-static)", "1.91.0", "ISC AND MIT",
     "https://registry.npmjs.org/lucide-static/-/lucide-static-1.91.0.tgz",
     "tools/gen_icons.py ile üretilir; Feather kökenli ikonlar MIT. docs/ICON_SOURCES.md."),
    ("logo", "Uygulama logosu (client/assets/sona.{png,ico}, telsiz.{png,ico})", NA, NA, NA,
     "Kaynak lisanslarına dahil değil (marka). Hak proje sahibinin beyanına dayanır; docs/TRADEMARK_POLICY.draft.md."),
    ("noto", "Noto Sans yedek fontları (9 aile, 18 TTF)", NA, "OFL-1.1", "https://github.com/notofonts/notofonts.github.io",
     "Değiştirilmeden dağıtılır; sürümler THIRD_PARTY_NOTICES.md. licenses/Noto-OFL-1.1.txt."),
    ("qtcatalogs", "Qt çeviri katalogları (qtbase_*.qm, exe'ye gömülü)", "6.8.3", QT_LIC,
     "https://download.qt.io/archive/qt/6.8/6.8.3/submodules/qttranslations-everywhere-src-6.8.3.tar.xz", "Yalnız Qt'nin sağladığı diller."),
    ("sqlite", "SQLite amalgamation", "3.54.1", "LicenseRef-SQLite-PublicDomain", "https://sqlite.org/2026/sqlite-amalgamation-3540100.zip",
     "Vendored: third_party/sqlite/. Yalnız sunucu. SQLITE_VERSION.txt içindeki SHA3-256 yerel olarak doğrulanmadı (belge beyanı)."),
]
server_sys = [
    ("asio", "Asio (standalone)", "1:1.30.2-1build1 (WSL Ubuntu dev ortamı)", "BSL-1.0",
     "https://think-async.com/", "Sunucu, yalnız başlık, sistem paketi libasio-dev. Debian copyright: Boost; bazı dosyalar GPL işaretli (derleme betikleri, başlıklara girmez - DOĞRULANMADI)."),
    ("openssl", "OpenSSL", "3.5.5-1ubuntu3.8 (WSL dev ortamı; hedef Ubuntu 22.04 = 3.0.x DOĞRULANMADI)", "Apache-2.0",
     "https://www.openssl.org/", "Sunucu, sistem paketi libssl-dev, dinamik. Windows istemci OpenSSL KULLANMAZ (bcrypt)."),
]


# One source for the version: the root CMakeLists.txt
VERSION = re.search(r'set\(SONA_VERSION "([^"]+)"', (pathlib.Path(__file__).resolve().parent.parent /
                    "CMakeLists.txt").read_text(encoding="utf-8")).group(1)


def build(name, comp_list, extra, files=None, root_license="GPL-3.0-or-later", note=None):
    pk, rel = [], []
    note = note or "Sona istemcisi " + VERSION + "."
    root = pkg(name.replace("-", ""), name, VERSION, NA,
               NA, note)
    root["licenseDeclared"] = root_license
    pk.append(root)
    rel.append({"spdxElementId": "SPDXRef-DOCUMENT", "relationshipType": "DESCRIBES", "relatedSpdxElement": root["SPDXID"]})
    for c in comp_list + extra:
        p = pkg(c[0], c[1], c[2], c[3], c[4], c[5])
        pk.append(p)
        rel.append({"spdxElementId": root["SPDXID"], "relationshipType": "DEPENDS_ON", "relatedSpdxElement": p["SPDXID"]})
    doc = {"spdxVersion": "SPDX-2.3", "dataLicense": "CC0-1.0", "SPDXID": "SPDXRef-DOCUMENT", "name": name,
           "documentNamespace": NS + name + "-" + VERSION,
           "creationInfo": {"created": NOW, "creators": ["Tool: manual-curation (Sona it22; araç çıktısı değil)"],
                            "comment": "Elle derlenmiş SBOM. Alanlar docs/DEPENDENCY_INVENTORY.md'deki doğrulama kaynaklarına dayanır; doğrulanamayanlar NOASSERTION. Dosya özetleri üretim anında verilen paketten hesaplanır (yerel test paketi; yayın değildir). Resmî SPDX doğrulayıcıdan geçirilmedi."},
           "packages": pk, "relationships": rel,
           "hasExtractedLicensingInfos": [
               {"licenseId": "LicenseRef-Qt-Commercial", "name": "Qt Commercial License", "extractedText": "Qt Company ticari lisansı (Sona kullanmaz; yalnız seçenek)."},
               {"licenseId": "LicenseRef-SQLite-PublicDomain", "name": "SQLite public domain dedication", "extractedText": "SQLite kaynağı public domain'dir (sqlite.org/copyright.html)."}]}
    if files:
        doc["files"] = files
        for f in files:
            doc["relationships"].append({"spdxElementId": root["SPDXID"], "relationshipType": "CONTAINS", "relatedSpdxElement": f["SPDXID"]})
    return doc


# 1) kaynak
sounds = sorted((REPO / "sounds").glob("*.wav"))
fonts = sorted((REPO / "client/assets/fonts").glob("*.ttf"))
src_files = listing(REPO, "./", sounds, "CC0-1.0") + [dict(f, SPDXID=f["SPDXID"] + "-font") for f in listing(REPO, "./", fonts, "OFL-1.1")]
ALL = "GPL-3.0-or-later AND AGPL-3.0-or-later AND MIT AND CC0-1.0 AND CC-BY-4.0"
src_doc = build("sona-source", comps, server_sys, src_files, ALL, "Sona kaynak deposu (çok lisanslı; LICENSE).")
json.dump(src_doc, open(out_dir + "/sona-source.spdx.json", "w", encoding="utf-8"), indent=2, ensure_ascii=False)

# 2) Windows package: binaries and fonts
shipped = sorted(f for f in package.rglob("*") if f.suffix.lower() in (".exe", ".dll", ".ttf", ".qm"))
files = listing(package, "./Sona/", shipped)
extra_win = [
    ("msvcrt", "Microsoft Visual C++ Runtime (vcruntime140*, msvcp140*, concrt140, vccorlib140)", "14.51", "LicenseRef-Microsoft-Distributable", NA,
     "VS 2026 Distributable List (VC\\redist), VS Community. licenses/Microsoft-Redist-NOTICE.txt."),
    ("dxc", "DirectX Shader Compiler (dxcompiler.dll, dxil.dll)", "1.8.2502.11", "LicenseRef-Microsoft-Distributable",
     "https://github.com/microsoft/DirectXShaderCompiler",
     "Windows SDK Redist\\D3D\\x64 kopyaları (bayt bayt aynı); Windows SDK REDIST listesi. Kaynak lisansı UIUC/NCSA."),
]
win_comps = [c for c in comps if c[0] != "sqlite"]
win_doc = build("sona-windows-x64", win_comps, extra_win, files)
win_doc["hasExtractedLicensingInfos"].append({"licenseId": "LicenseRef-Microsoft-Distributable", "name": "Microsoft Distributable Code terms",
    "extractedText": "Microsoft Software License Terms (Visual Studio / Windows SDK), Distributable Code. See licenses/Microsoft-Redist-NOTICE.txt."})
json.dump(win_doc, open(out_dir + "/sona-windows-x64.spdx.json", "w", encoding="utf-8"), indent=2, ensure_ascii=False)

# 3) server source package
server = [c for c in comps if c[0] == "sqlite"] + server_sys
srv_doc = build("sona-server-source", server, [], None, "AGPL-3.0-or-later AND MIT", "Sona sunucusu 2.12.0, yalnız kaynak.")
json.dump(srv_doc, open(out_dir + "/sona-server-source.spdx.json", "w", encoding="utf-8"), indent=2, ensure_ascii=False)
print("ok", len(src_doc["packages"]), len(win_doc["packages"]), len(files), len(srv_doc["packages"]))
