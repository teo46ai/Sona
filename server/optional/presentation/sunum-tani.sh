#!/usr/bin/env bash
# =============================================================================
#  Sona — presentation (PPTX) conversion diagnostics
#  Usage:  sudo bash sunum-tani.sh [--file your-presentation.pptx]
#          (installed with a presentation-enabled server as: sudo sona-sunum-tani [--file ...])
#
#  WHAT IT DOES (read-only plus a temporary directory):
#    1. Reports versions, kernel, Landlock, memory, service restrictions and conversion settings
#    2. Generates a SYNTHETIC image-heavy PPTX (24 slides, 48 large images; not user data)
#    3. Converts it through the server's OWN path (telsiz-server --convert-test), as the telsiz user and with
#       the same systemd restrictions as telsiz.service (NoNewPrivileges, ProtectSystem=strict, PrivateTmp,
#       ProtectHome): Landlock, seccomp and resource limits apply as in production
#    4. For comparison, converts it once more with the old virtual memory limit (AS 4096 MB)
#  WHAT IT DOES NOT DO: stop or restart the service, change configuration or data, loosen isolation, use the network.
#  The output holds NO password, key, user name, message or file content (only convert_* settings and diagnostics).
# =============================================================================
set -uo pipefail

if [ "${EUID}" -ne 0 ]; then echo "root is required:  sudo bash $0"; exit 1; fi
FILE=""
[ "${1:-}" = "--file" ] && FILE="${2:-}"
CONF=/etc/telsiz/server.conf
BIN=/usr/local/bin/telsiz-server
[ -x "$BIN" ] || { echo "ERROR: $BIN does not exist (install or update the server first)"; exit 1; }
"$BIN" --help 2>/dev/null | grep -q -- "--convert-test" || { echo "ERROR: the installed server has no presentation support (--convert-test)"; exit 1; }

sec() { printf '\n=== %s\n' "$*"; }

sec "System"
. /etc/os-release 2>/dev/null; echo "operating system: ${PRETTY_NAME:-?}"
echo "kernel: $(uname -r)  arch: $(uname -m)  CPUs: $(nproc)"
echo "LSM: $(cat /sys/kernel/security/lsm 2>/dev/null || echo unreadable)"
free -m | awk 'NR<=3'
echo "server: $("$BIN" --version 2>/dev/null | head -1)"

sec "Packages"
dpkg-query -W -f='${Package} ${Version}\n' libreoffice-core-nogui libreoffice-core libreoffice-impress-nogui \
    libreoffice-impress ure poppler-utils fonts-crosextra-carlito 2>/dev/null
command -v java >/dev/null && echo "java: $(java -version 2>&1 | head -1)" || echo "java: none (not needed for headless PPTX to PDF)"

sec "telsiz.service restrictions"
systemctl show telsiz -p ActiveState -p User -p NoNewPrivileges -p ProtectSystem -p ProtectHome -p PrivateTmp \
    -p ReadWritePaths -p MemoryMax -p MemoryHigh -p TasksMax -p LimitAS -p LimitDATA -p LimitNPROC -p LimitNOFILE \
    -p Nice -p SystemCallFilter -p RestrictAddressFamilies 2>/dev/null
PID=$(systemctl show telsiz -p MainPID --value 2>/dev/null)
if [ -n "$PID" ] && [ "$PID" != 0 ]; then
    echo "-- limits of the running server (pid $PID):"
    grep -E "address space|data size|stack|processes|open files|resident" "/proc/$PID/limits"
fi

sec "Conversion settings (convert_* only)"
grep -hE '^\s*convert_' "$CONF" /var/lib/telsiz/panel.conf 2>/dev/null || echo "(defaults)"

sec "AppArmor (libreoffice)"
if command -v aa-status >/dev/null; then aa-status 2>/dev/null | grep -i libreoffice | sort -u | head -12; else echo "aa-status not available"; fi

sec "Latest conversion diagnostics (journal)"
journalctl -u telsiz --since "-7d" --no-pager -o cat 2>/dev/null | grep -E "(presentation|sunum) #[0-9]+: " | tail -12 | cut -c1-600

# ------------------------------------------------------------------ synthetic PPTX (Python standard library only)
T=$(mktemp -d /run/sona-tani.XXXXXX)
trap 'rm -rf "$T"' EXIT
chmod 755 "$T"
python3 - "$T/sentetik.pptx" <<'PY'
import sys, zipfile, zlib, struct, random
out = sys.argv[1]
W, H, SLIDES = 2400, 1800, 24
def png(seed):
    rnd = random.Random(seed)
    rows = [bytes(rnd.randrange(256) for _ in range(W * 3)) for _ in range(48)]   # noise rows
    raw = bytearray()
    for y in range(H):
        raw += b"\0" + rows[((y // 96) * 7 + seed) % 48]   # 96-row blocks: ~140 KB file, 13 MB decoded
    c = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + c(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))
            + c(b"IDAT", zlib.compress(bytes(raw), 6)) + c(b"IEND", b""))
NS = ('xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" '
      'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" '
      'xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"')
R = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
CT = "application/vnd.openxmlformats-officedocument.presentationml"
def rels(items):
    return ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            + "".join(f'<Relationship Id="{i}" Type="{R}/{t}" Target="{g}"/>' for i, t, g in items) + "</Relationships>")
TREE = '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>'
clr = "".join(f'<a:{n}><a:srgbClr val="{v}"/></a:{n}>' for n, v in [("dk1", "000000"), ("lt1", "FFFFFF"), ("dk2", "1F1F1F"),
      ("lt2", "EEEEEE"), ("accent1", "4472C4"), ("accent2", "ED7D31"), ("accent3", "A5A5A5"), ("accent4", "FFC000"),
      ("accent5", "5B9BD5"), ("accent6", "70AD47"), ("hlink", "0563C1"), ("folHlink", "954F72")])
fill = '<a:solidFill><a:schemeClr val="phClr"/></a:solidFill>'
ln = '<a:ln w="9525"><a:solidFill><a:schemeClr val="phClr"/></a:solidFill></a:ln>'
theme = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?><a:theme {NS} name="T"><a:themeElements>'
         f'<a:clrScheme name="T">{clr}</a:clrScheme><a:fontScheme name="T"><a:majorFont><a:latin typeface="Liberation Sans"/>'
         '<a:ea typeface=""/><a:cs typeface=""/></a:majorFont><a:minorFont><a:latin typeface="Carlito"/><a:ea typeface=""/>'
         f'<a:cs typeface=""/></a:minorFont></a:fontScheme><a:fmtScheme name="T"><a:fillStyleLst>{fill * 3}</a:fillStyleLst>'
         f'<a:lnStyleLst>{ln * 3}</a:lnStyleLst><a:effectStyleLst>{"<a:effectStyle><a:effectLst/></a:effectStyle>" * 3}'
         f'</a:effectStyleLst><a:bgFillStyleLst>{fill * 3}</a:bgFillStyleLst></a:fmtScheme></a:themeElements></a:theme>')
master = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?><p:sldMaster {NS}><p:cSld><p:spTree>{TREE}</p:spTree></p:cSld>'
          '<p:clrMap bg1="lt1" tx1="dk1" bg2="lt2" tx2="dk2" accent1="accent1" accent2="accent2" accent3="accent3" '
          'accent4="accent4" accent5="accent5" accent6="accent6" hlink="hlink" folHlink="folHlink"/>'
          '<p:sldLayoutIdLst><p:sldLayoutId id="2147483649" r:id="rId1"/></p:sldLayoutIdLst></p:sldMaster>')
layout = (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?><p:sldLayout {NS} type="blank"><p:cSld name="Blank">'
          f'<p:spTree>{TREE}</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>')
def pic(i, rid, x):
    return (f'<p:pic><p:nvPicPr><p:cNvPr id="{i}" name="Image {i}"/><p:cNvPicPr/><p:nvPr/></p:nvPicPr>'
            f'<p:blipFill><a:blip r:embed="{rid}"/><a:stretch><a:fillRect/></a:stretch></p:blipFill>'
            f'<p:spPr><a:xfrm><a:off x="{x}" y="1200000"/><a:ext cx="5600000" cy="4200000"/></a:xfrm>'
            '<a:prstGeom prst="rect"><a:avLst/></a:prstGeom></p:spPr></p:pic>')
def slide(n):
    txt = (f'<p:sp><p:nvSpPr><p:cNvPr id="2" name="Title"/><p:cNvSpPr txBox="1"/><p:nvPr/></p:nvSpPr><p:spPr><a:xfrm>'
           '<a:off x="400000" y="200000"/><a:ext cx="11000000" cy="800000"/></a:xfrm><a:prstGeom prst="rect"><a:avLst/>'
           f'</a:prstGeom></p:spPr><p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:r><a:rPr lang="tr-TR" sz="2800"/>'
           f'<a:t>{n}. Synthetic diagnostic slide — Çğıöşü</a:t></a:r></a:p></p:txBody></p:sp>')
    return (f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?><p:sld {NS}><p:cSld><p:spTree>{TREE}{txt}'
            f'{pic(3, "rId2", 400000)}{pic(4, "rId3", 6200000)}</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/>'
            '</p:clrMapOvr></p:sld>')
imgs = [png(k) for k in range(8)]   # 8 distinct images spread over the slides (each embedded as its own file)
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    ov = "".join(f'<Override PartName="/ppt/slides/slide{n}.xml" ContentType="{CT}.slide+xml"/>' for n in range(1, SLIDES + 1))
    z.writestr("[Content_Types].xml", '<?xml version="1.0" encoding="UTF-8" standalone="yes"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
               '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
               '<Default Extension="xml" ContentType="application/xml"/><Default Extension="png" ContentType="image/png"/>'
               f'<Override PartName="/ppt/presentation.xml" ContentType="{CT}.presentation.main+xml"/>'
               f'<Override PartName="/ppt/slideMasters/slideMaster1.xml" ContentType="{CT}.slideMaster+xml"/>'
               f'<Override PartName="/ppt/slideLayouts/slideLayout1.xml" ContentType="{CT}.slideLayout+xml"/>'
               '<Override PartName="/ppt/theme/theme1.xml" ContentType="application/vnd.openxmlformats-officedocument.theme+xml"/>'
               f'{ov}</Types>')
    z.writestr("_rels/.rels", rels([("rId1", "officeDocument", "ppt/presentation.xml")]))
    z.writestr("ppt/presentation.xml", f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?><p:presentation {NS}>'
               '<p:sldMasterIdLst><p:sldMasterId id="2147483648" r:id="rId1"/></p:sldMasterIdLst><p:sldIdLst>'
               + "".join(f'<p:sldId id="{255 + n}" r:id="rId{n + 2}"/>' for n in range(1, SLIDES + 1))
               + '</p:sldIdLst><p:sldSz cx="12192000" cy="6858000"/><p:notesSz cx="6858000" cy="9144000"/></p:presentation>')
    z.writestr("ppt/_rels/presentation.xml.rels", rels([("rId1", "slideMaster", "slideMasters/slideMaster1.xml"),
               ("rId2", "theme", "theme/theme1.xml")] + [(f"rId{n + 2}", "slide", f"slides/slide{n}.xml") for n in range(1, SLIDES + 1)]))
    z.writestr("ppt/slideMasters/slideMaster1.xml", master)
    z.writestr("ppt/slideMasters/_rels/slideMaster1.xml.rels", rels([("rId1", "slideLayout", "../slideLayouts/slideLayout1.xml"),
               ("rId2", "theme", "../theme/theme1.xml")]))
    z.writestr("ppt/slideLayouts/slideLayout1.xml", layout)
    z.writestr("ppt/slideLayouts/_rels/slideLayout1.xml.rels", rels([("rId1", "slideMaster", "../slideMasters/slideMaster1.xml")]))
    z.writestr("ppt/theme/theme1.xml", theme)
    for n in range(1, SLIDES + 1):
        a, b = 2 * n - 1, 2 * n
        z.writestr(f"ppt/media/image{a}.png", imgs[a % 8], zipfile.ZIP_STORED)
        z.writestr(f"ppt/media/image{b}.png", imgs[b % 8], zipfile.ZIP_STORED)
        z.writestr(f"ppt/slides/slide{n}.xml", slide(n))
        z.writestr(f"ppt/slides/_rels/slide{n}.xml.rels", rels([("rId1", "slideLayout", "../slideLayouts/slideLayout1.xml"),
                   ("rId2", "image", f"../media/image{a}.png"), ("rId3", "image", f"../media/image{b}.png")]))
PY
[ -s "$T/sentetik.pptx" ] || { echo "ERROR: could not generate the synthetic PPTX (python3?)"; exit 1; }
chmod 644 "$T/sentetik.pptx"
echo; echo "synthetic PPTX: $(du -h "$T/sentetik.pptx" | cut -f1), 24 slides, 48 images (2400x1800)"

# ------------------------------------------------------------------ conversion (same restrictions as telsiz.service)
run() {   # $1 title, $2 file, $3.. extra arguments
    sec "$1"
    systemd-run --quiet --wait --pipe --collect -p User=telsiz -p Group=telsiz -p NoNewPrivileges=yes \
        -p ProtectSystem=strict -p ProtectHome=yes -p PrivateTmp=yes -p ReadWritePaths=/var/lib/telsiz -p Nice=-5 \
        -p LimitNOFILE=65536 -p RuntimeMaxSec=900 \
        "$BIN" -c "$CONF" --convert-test "$2" --work /tmp "${@:3}" 2>&1 | sed -E 's/^\[[0-9: -]+\] *//' | cut -c1-900
}
run "Conversion: synthetic PPTX, current settings" "$T/sentetik.pptx"
run "Comparison: synthetic PPTX, old virtual memory limit (AS 4096 MB)" "$T/sentetik.pptx" --vm-mb 4096
if [ -n "$FILE" ]; then
    [ -r "$FILE" ] || { echo "ERROR: cannot read: $FILE"; exit 1; }
    cp "$FILE" "$T/kullanici.${FILE##*.}" && chmod 644 "$T/kullanici.${FILE##*.}"
    run "Conversion: given file, current settings" "$T/kullanici.${FILE##*.}"
    run "Comparison: given file, old AS 4096 MB" "$T/kullanici.${FILE##*.}" --vm-mb 4096
fi
echo
echo "Done. You can send this whole output to the developer (it holds no secrets)."
