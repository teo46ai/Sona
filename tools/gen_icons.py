#!/usr/bin/env python3
"""Generates the in-app line icon geometry from a fixed Lucide version.

  python tools/gen_icons.py <lucide-static/icons dizini> [--check]

Writes the iconPaths() table in `client/src/app/ImageProviders.cpp` and docs/ICON_SOURCES.md
(--check: writes nothing, exits 1 on a difference). No network access; the package
(lucide-static@1.91.0, ISC; some icons derived from Feather, MIT) is downloaded by hand and
its digest verified. SPDX-License-Identifier: MIT
"""
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

VERSION = "1.91.0"
INTEGRITY = "sha512-yAqxh8H5ZiXzJunysLy+DlCrzblmbtZEd/B2dGhgE//LKKpv1DO7FmyOdypiDYoNQjlqao1fY781tFzZsiBIzg=="
REPO = pathlib.Path(__file__).resolve().parent.parent
CPP = REPO / "client/src/app/ImageProviders.cpp"
DOC = REPO / "docs/ICON_SOURCES.md"

# Sona name -> Lucide file name
MAP = """mic:mic micOff:mic-off headphones:headphones headphonesOff:headphone-off settings:sliders-vertical
monitor:monitor screenShare:screen-share screenStop:screen-share-off window:app-window logout:log-out
phoneDown:phone-off hash:hash at:at-sign volume:volume-2 volumeOff:volume-x copy:copy external:external-link
minus:minus grip:grip-vertical more:ellipsis bell:bell music:music sparkle:sparkle droplet:droplet search:search
command:command plus:plus x:x send:send maximize:maximize minimize:minimize winMin:minus winMax:square
winRestore:copy grid:layout-grid focus:gallery-thumbnails eye:eye eyeOff:eye-off users:users user:user
server:server trash:trash chevronDown:chevron-down chevronRight:chevron-right chevronUp:chevron-up
panelRight:panel-right signal:signal lock:lock check:check checkCheck:check-check radio:radio wave:audio-lines
keyboard:keyboard info:info alert:triangle-alert activity:activity edit:pen-line message:message-square
paperclip:paperclip smile:smile file:file download:download upload:upload pause:pause play:play folder:folder
image:image refresh:refresh-cw gamepad:gamepad-2 film:film book:book code:code coffee:coffee star:star
heart:heart flame:flame rocket:rocket trophy:trophy briefcase:briefcase megaphone:megaphone globe:globe
home:house palette:palette bot:bot zap:zap shield:shield calendar:calendar sun:sun moon:moon camera:camera
square:square circle:circle text:type eraser:eraser undo:undo-2 redo:redo-2 arrowUpRight:arrow-up-right
pointer:mouse-pointer highlighter:highlighter pen:pen presentation:presentation"""


def f(v):
    s = ("%.3f" % float(v)).rstrip("0").rstrip(".")
    return s or "0"


def element_path(el):
    tag = el.tag.split("}")[-1]
    a = el.attrib
    if tag == "path":
        d = a["d"].strip()
        # so that joining separate subpaths does not make the first relative "m" relative to the previous one
        return re.sub(r"^m\s*(-?[\d.]+)[\s,]*(-?[\d.]+)", lambda m: "M%s %sl" % (m[1], m[2]), d, count=1) if d[0] == "m" else d
    if tag == "line":
        return "M%s %sL%s %s" % (f(a["x1"]), f(a["y1"]), f(a["x2"]), f(a["y2"]))
    if tag in ("polyline", "polygon"):
        n = re.findall(r"-?[\d.]+", a["points"])
        d = "M" + "L".join("%s %s" % (f(n[i]), f(n[i + 1])) for i in range(0, len(n), 2))
        return d + ("z" if tag == "polygon" else "")
    if tag in ("circle", "ellipse"):
        cx, cy = float(a["cx"]), float(a["cy"])
        rx = float(a.get("r", a.get("rx", 0)))
        ry = float(a.get("r", a.get("ry", 0)))
        return "M%s %sa%s %s 0 1 0 %s 0a%s %s 0 1 0 %s 0z" % (
            f(cx - rx), f(cy), f(rx), f(ry), f(2 * rx), f(rx), f(ry), f(-2 * rx))
    if tag == "rect":
        x, y = float(a.get("x", 0)), float(a.get("y", 0))
        w, h = float(a["width"]), float(a["height"])
        rx = float(a.get("rx", a.get("ry", 0)))
        ry = float(a.get("ry", rx))
        if not rx:
            return "M%s %sh%sv%sh%sz" % (f(x), f(y), f(w), f(h), f(-w))
        c = "a%s %s 0 0 1 " % (f(rx), f(ry))
        return "M%s %sh%s%s%s %sv%s%s%s %sh%s%s%s %sv%s%s%s %sz" % (
            f(x + rx), f(y), f(w - 2 * rx), c, f(rx), f(ry), f(h - 2 * ry), c, f(-rx), f(ry),
            f(-(w - 2 * rx)), c, f(-rx), f(-ry), f(-(h - 2 * ry)), c, f(rx), f(-ry))
    raise SystemExit("unsupported SVG element: " + tag)


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    icons = pathlib.Path(sys.argv[1])
    lic = (icons.parent / "LICENSE").read_text(encoding="utf-8")
    feather = set(re.search(r"derived from the Feather project:\s*(.*?)\n\s*The MIT", lic, re.S)[1].replace("\n", " ").split(", "))
    pairs = [p.split(":") for p in MAP.split()]
    rows, doc = [], []
    for name, src in pairs:
        root = ET.parse(icons / (src + ".svg")).getroot()
        d = " ".join(element_path(el) for el in root)
        rows.append('        {"%s", "%s"},' % (name, d))
        lic_name = "MIT (Feather kökenli) + ISC" if src in feather else "ISC"
        doc.append("| `%s` | `icons/%s.svg` | %s |" % (name, src, lic_name))
    cpp = CPP.read_text(encoding="utf-8")
    head = "// 24x24 line icons: Lucide %s (ISC; some derived from Feather, MIT). Generated by tools/gen_icons.py.\n" % VERSION
    new, n = re.subn(
        r"//[^\n]*line icons[^\n]*\n(const QHash<QString, QString>& iconPaths\(\) \{\n    static const QHash<QString, QString> p = \{\n).*?(\n    \};\n    return p;)",
        lambda m: head + m[1] + "\n".join(rows) + m[2], cpp, flags=re.S)
    if n != 1:
        raise SystemExit("icon table not found in ImageProviders.cpp")
    md = "\n".join([
        "# İkon kaynakları", "",
        "Uygulama içi %d çizgi ikonun tamamı `lucide-static@%s` paketinden üretilir (`tools/gen_icons.py`)." % (len(rows), VERSION),
        "Paket özeti: `%s`. Lisans metni: `licenses/Lucide-ISC-and-Feather-MIT.txt`." % INTEGRITY,
        "SVG öğeleri (`rect`, `circle`, `line`, `polyline`) tek bir yol dizgisine çevrilir; geometri değiştirilmez.",
        "Uygulama logosu bu tabloda değildir (`client/assets/`, sahip beyanı).", "",
        "| Sona adı | Lucide dosyası | Lisans |", "|---|---|---|"] + doc) + "\n"
    if "--check" in sys.argv:
        ok = new == cpp and DOC.exists() and DOC.read_text(encoding="utf-8") == md
        print("icons up to date" if ok else "icons NOT UP TO DATE")
        return 0 if ok else 1
    CPP.write_text(new, encoding="utf-8", newline="\n")
    DOC.write_text(md, encoding="utf-8", newline="\n")
    print("%d icons written" % len(rows))
    return 0


if __name__ == "__main__":
    sys.exit(main())
