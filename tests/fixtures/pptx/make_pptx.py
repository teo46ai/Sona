#!/usr/bin/env python3
"""SYNTHETIC PPTX / malicious package generator for presentation conversion tests (iteration 15.2).

Use:  python3 make_pptx.py <output_dir>
Needs:   python-pptx, Pillow (test tool only; not part of the product). Malicious/broken samples are written by hand with zipfile only.
No real user file is used.
"""
import io
import os
import struct
import sys
import zipfile

OUT = sys.argv[1] if len(sys.argv) > 1 else "."
os.makedirs(OUT, exist_ok=True)


def have_pptx():
    try:
        import pptx  # noqa: F401
        from PIL import Image  # noqa: F401
        return True
    except Exception:
        return False


def png_bytes(w, h, color):
    from PIL import Image
    im = Image.new("RGB", (w, h), color)
    b = io.BytesIO()
    im.save(b, "PNG")
    return b.getvalue()


def jpeg_bytes(w, h, seed):
    """Photo/angiography-like (noise + smooth gradient) JPEG: does not compress, w*h*3 bytes when decoded."""
    from PIL import Image, ImageChops, ImageFilter
    noise = Image.effect_noise((w, h), 40 + seed % 30).filter(ImageFilter.GaussianBlur(3.0))
    grad = Image.linear_gradient("L").resize((w, h)).rotate(seed * 37 % 360)
    g = ImageChops.add(noise, grad, scale=2.0)
    im = Image.merge("RGB", (g, ImageChops.offset(g, seed, 0), ImageChops.invert(g)))
    b = io.BytesIO()
    im.save(b, "JPEG", quality=75)
    return b.getvalue()


def make_heavy(name, slides=24, size=(2400, 1800), fonts=("Liberation Sans", "Liberation Serif", "Carlito", "DejaVu Sans")):
    """16.3: synthetic deck like the 6.3 MB image heavy presentation that crashed in production (NOT a real user file)."""
    import tempfile
    from pptx import Presentation
    from pptx.util import Inches, Pt
    prs = Presentation()
    prs.slide_width, prs.slide_height = Inches(13.333), Inches(7.5)
    for i in range(slides):
        s = prs.slides.add_slide(prs.slide_layouts[6])
        tb = s.shapes.add_textbox(Inches(0.5), Inches(0.2), Inches(12), Inches(0.9))
        tb.text_frame.text = f"{i + 1}. BT ve MR anjiyografi — sentetik görüntü {i + 1} (Çğıöşü)"
        tb.text_frame.paragraphs[0].runs[0].font.size = Pt(26)
        tb.text_frame.paragraphs[0].runs[0].font.name = fonts[i % len(fonts)]
        for k in range(2):
            with tempfile.NamedTemporaryFile(suffix=".jpg", delete=False) as f:
                f.write(jpeg_bytes(size[0], size[1], i * 2 + k))
            s.shapes.add_picture(f.name, Inches(0.5 + k * 6.4), Inches(1.3), width=Inches(6.2))
            os.unlink(f.name)
    p = os.path.join(OUT, name)
    prs.save(p)
    return p


def make_deck(name, slides=1, ratio="16:9", text=True, table=False, image=False, chart=False, empty=False, font=None, big_image=False):
    from pptx import Presentation
    from pptx.util import Inches, Pt
    prs = Presentation()
    if ratio == "16:9":
        prs.slide_width, prs.slide_height = Inches(13.333), Inches(7.5)
    elif ratio == "4:3":
        prs.slide_width, prs.slide_height = Inches(10), Inches(7.5)
    elif ratio == "9:16":
        prs.slide_width, prs.slide_height = Inches(7.5), Inches(13.333)
    blank = prs.slide_layouts[6]
    for i in range(slides):
        s = prs.slides.add_slide(blank)
        if empty:
            continue
        if text:
            tb = s.shapes.add_textbox(Inches(0.6), Inches(0.4), Inches(8), Inches(1.2))
            tf = tb.text_frame
            tf.text = f"Slayt {i + 1}: Çğıöşü ÇĞİÖŞÜ — Türkçe karakter testi"
            r = tf.paragraphs[0].runs[0]
            r.font.size = Pt(28)
            if font:
                r.font.name = font
        if table:
            t = s.shapes.add_table(3, 3, Inches(0.6), Inches(2), Inches(8), Inches(2)).table
            for ri in range(3):
                for ci in range(3):
                    t.cell(ri, ci).text = f"H{ri}{ci}"
        if image:
            import tempfile
            w, h = (6000, 4000) if big_image else (400, 300)
            with tempfile.NamedTemporaryFile(suffix=".png", delete=False) as f:
                f.write(png_bytes(w, h, (30 + i * 3 % 200, 120, 200)))
            s.shapes.add_picture(f.name, Inches(0.6), Inches(4.2), width=Inches(4))
            os.unlink(f.name)
        if chart:
            from pptx.chart.data import CategoryChartData
            from pptx.enum.chart import XL_CHART_TYPE
            cd = CategoryChartData()
            cd.categories = ["A", "B", "C"]
            cd.add_series("S1", (1, 3, 2))
            s.shapes.add_chart(XL_CHART_TYPE.COLUMN_CLUSTERED, Inches(8.8), Inches(2), Inches(4), Inches(3), cd)
    p = os.path.join(OUT, name)
    prs.save(p)
    return p


def write_zip(name, entries, comp=zipfile.ZIP_DEFLATED):
    p = os.path.join(OUT, name)
    with zipfile.ZipFile(p, "w", comp) as z:
        for n, data in entries:
            z.writestr(n, data)
    return p


def malicious():
    # expected result: pre-check REJECT (never reaches the converter)
    minimal = [("[Content_Types].xml", "<Types/>"), ("ppt/presentation.xml", "<p/>")]
    write_zip("evil_traversal.pptx", minimal + [("../../evil.txt", "x")])
    write_zip("evil_abs.pptx", minimal + [("/etc/evil.txt", "x")])
    write_zip("evil_backslash.pptx", minimal + [("ppt\\..\\evil.txt", "x")])
    # symlink entry (unix attribute 0xA000)
    p = os.path.join(OUT, "evil_symlink.pptx")
    with zipfile.ZipFile(p, "w") as z:
        for n, d in minimal:
            z.writestr(n, d)
        zi = zipfile.ZipInfo("ppt/link")
        zi.create_system = 3
        zi.external_attr = (0o120777 << 16)
        z.writestr(zi, "/etc/passwd")
    # ZIP bomb: 600 MB of zeros, very high ratio
    write_zip("evil_bomb.pptx", minimal + [("ppt/media/huge.bin", b"\0" * (600 * 1024 * 1024))])
    # excessive number of entries
    write_zip("evil_many.pptx", minimal + [(f"ppt/x/{i}.xml", "<a/>") for i in range(6000)], zipfile.ZIP_STORED)
    # macro + external link (accepted but flagged): derived from a REAL presentation, else LibreOffice cannot load it
    src = os.path.join(OUT, "s1_text.pptx")
    base = []
    if os.path.exists(src):
        with zipfile.ZipFile(src) as zi:
            base = [(n, zi.read(n)) for n in zi.namelist() if n != "ppt/slides/_rels/slide1.xml.rels"]
            rels = zi.read("ppt/slides/_rels/slide1.xml.rels").decode()
        rels = rels.replace("</Relationships>", '<Relationship Id="rExt" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink" Target="http://127.0.0.1:1/x" TargetMode="External"/></Relationships>')
        write_zip("macro_external.pptx", base + [("ppt/slides/_rels/slide1.xml.rels", rels), ("ppt/vbaProject.bin", b"VBA")])
    # broken ZIP and plain text .pptx
    with open(os.path.join(OUT, "corrupt.pptx"), "wb") as f:
        f.write(b"PK\x03\x04" + os.urandom(2000))
    with open(os.path.join(OUT, "not_a_zip.pptx"), "wb") as f:
        f.write(b"bu bir sunum degil\n" * 50)
    # password protected (encrypted OOXML = OLE/CFB container)
    with open(os.path.join(OUT, "encrypted.pptx"), "wb") as f:
        f.write(bytes.fromhex("D0CF11E0A1B11AE1") + b"\0" * 4096)


if have_pptx():
    make_deck("s1_text.pptx", 1)
    make_deck("s10_table_image.pptx", 10, table=True, image=True)
    make_deck("s50_chart.pptx", 50, chart=True, table=True)
    make_deck("blank.pptx", 3, empty=True)
    make_deck("ratio_4x3.pptx", 2, ratio="4:3")
    make_deck("ratio_9x16.pptx", 2, ratio="9:16")
    make_deck("missing_font.pptx", 2, font="Zzz Imaginary Font 9000")
    make_deck("big_image.pptx", 2, image=True, big_image=True)
    make_heavy("heavy_images.pptx")                       # ~6-8 MB, 48 photo-like JPEGs
    make_heavy("heavy_xl.pptx", slides=30, size=(4000, 3000))   # larger resolution and file
else:
    print("WARNING: python-pptx/Pillow missing; only the malicious/broken samples are generated", file=sys.stderr)
malicious()
print("generated:", ", ".join(sorted(os.listdir(OUT))))
