#!/usr/bin/env python3
"""Bulk translation tool: the persistent state is the .ts catalogs themselves, interrupted work continues from the missing ones only.

    python tools/i18n_bulk.py status                       # summary + docs/i18n_progress.json
    python tools/i18n_bulk.py export <lang> <folder> [N]    # only missing/invalid texts, chunks of N lines
    python tools/i18n_bulk.py import <dil> <dosya.tsv>...  # validates and applies the valid ones to the catalog

TSV line: id<TAB>translation (each plural form in its own column). Newline is escaped \\n, tab \\t.
The source list is sona_en.ts. Calls no translation service, does not fill an empty entry with English.
"""
import collections
import json
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

from check_translations import CATALOGS, PLACEHOLDER, TAG, TURKISH, ALLOWED_TURKISH

ROOT = pathlib.Path(__file__).resolve().parent.parent
I18N = ROOT / "client" / "i18n"
PROGRESS = ROOT / "docs" / "i18n_progress.json"
LANGS = [l for l in CATALOGS if l not in ("tr", "en")]
HEADER = '<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n'


def esc(t):
    return t.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")


def unesc(t):
    return re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t", "\\": "\\"}.get(m[1], "\\" + m[1]), t)


def messages(root):
    for c in root.findall("context"):
        for m in c.findall("message"):
            yield c.findtext("name"), m


def forms_of(m):
    t = m.find("translation")
    return [f.text or "" for f in t.findall("numerusform")] if m.get("numerus") == "yes" else [t.text or ""]


def entries():
    """Unique (source, English, plural) entries; the id is the sona_en.ts order."""
    out, keys = [], {}
    for ctx, m in messages(ET.parse(I18N / "sona_en.ts").getroot()):
        key = (m.findtext("source"), tuple(forms_of(m)), m.get("numerus") == "yes")
        if key not in keys:
            keys[key] = len(out)
            out.append({"id": len(out), "src": key[0], "en": key[1], "num": key[2], "ctx": [], "at": []})
        e = out[keys[key]]
        e["ctx"].append(ctx)
        e["at"].append((ctx, key[0]))
    return out


def problem(lang, e, forms):
    """None if valid; otherwise (kind, description)."""
    want_n = CATALOGS[lang] if e["num"] else 1
    if not forms or not all(f.strip() for f in forms):
        return "missing", "empty"
    if len(forms) != want_n:
        return "plural", f"{len(forms)} forms, {want_n} expected"
    src = e["src"]
    for t in forms:
        want, have = collections.Counter(PLACEHOLDER.findall(src)), collections.Counter(PLACEHOLDER.findall(t))
        if e["num"] and want_n > 2:
            want.pop("n", None)
            have.pop("n", None)
        if want != have:
            return "placeholder", f"yer tutucu {dict(want)} != {dict(have)}"
        if sorted(x.lower() for x in TAG.findall(src)) != sorted(x.lower() for x in TAG.findall(t)):
            return "markup", "format tag difference"
        if lang != "az" and t == src and TURKISH.search(src) and src not in ALLOWED_TURKISH:
            return "missing", "source copied"
    return None


def fix_space(src, text):
    """Take leading/trailing space from the source (file writing tools strip trailing line spaces)."""
    lead = src[:len(src) - len(src.lstrip())]
    tail = src[len(src.rstrip()):]
    return lead + text.strip() + tail


def catalog(lang):
    """(source context) -> existing forms."""
    path = I18N / f"sona_{lang}.ts"
    got = {}
    if path.exists():
        for ctx, m in messages(ET.parse(path).getroot()):
            if m.find("translation").get("type") is None:
                got[(ctx, m.findtext("source"))] = forms_of(m)
    return got


def current(lang, E):
    got = catalog(lang)
    out = {}
    for e in E:
        for at in e["at"]:
            if at in got and not problem(lang, e, got[at]):
                out[e["id"]] = got[at]
                break
    return out


def save(lang, E, done):
    """Rewrites the catalog from the sona_en.ts skeleton; missing ones stay 'unfinished'."""
    byat = {at: e["id"] for e in E for at in e["at"]}
    root = ET.Element("TS", version="2.1", language=lang, sourcelanguage="tr_TR")
    nc = last = None
    for ctx, m in messages(ET.parse(I18N / "sona_en.ts").getroot()):
        if ctx != last:
            nc = ET.SubElement(root, "context")
            ET.SubElement(nc, "name").text = ctx
            last = ctx
        num = m.get("numerus") == "yes"
        nm = ET.SubElement(nc, "message", {"numerus": "yes"} if num else {})
        for ch in m:
            if ch.tag != "translation":
                nm.append(ch)
        nt = ET.SubElement(nm, "translation")
        forms = done.get(byat[(ctx, m.findtext("source"))])
        if forms is None:
            nt.set("type", "unfinished")
            forms = [""] * (CATALOGS[lang] if num else 1)
        if num:
            for f in forms:
                ET.SubElement(nt, "numerusform").text = f
        else:
            nt.text = forms[0]
    ET.indent(root, space="    ")
    (I18N / f"sona_{lang}.ts").write_text(HEADER + ET.tostring(root, encoding="unicode") + "\n",
                                          encoding="utf-8", newline="\n")


def status():
    E = entries()
    total = sum(len(e["at"]) for e in E)
    report = {"unique_sources": len(E), "messages_per_language": total, "languages": {}}
    for lang in LANGS:
        got = catalog(lang)
        row = collections.Counter()
        for e in E:
            for at in e["at"]:
                p = problem(lang, e, got.get(at))
                row["completed" if p is None else p[0]] += 1
        report["languages"][lang] = {
            "total": total, "completed": row["completed"], "missing": row["missing"],
            "placeholder_errors": row["placeholder"], "plural_errors": row["plural"], "markup_errors": row["markup"],
            "catalog_valid": row["completed"] == total, "human_reviewed": False}
    PROGRESS.write_text(json.dumps(report, ensure_ascii=False, indent=1) + "\n", encoding="utf-8", newline="\n")
    print(f"unique {len(E)}, messages {total}")
    for lang, r in report["languages"].items():
        bad = r["placeholder_errors"] + r["plural_errors"] + r["markup_errors"]
        print(f"{lang}:{r['completed']}" + (f"(errors {bad})" if bad else ""), end=" ")
    print()


def export(lang, folder, size=250):
    E = entries()
    done = current(lang, E)
    lines = [f"{e['id']}\t{'PLURAL ' if e['num'] else ''}{e['ctx'][0]}\t{esc(e['src'])}\t{esc(e['en'][-1])}"
             for e in E if e["id"] not in done]
    out = pathlib.Path(folder)
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("todo*.tsv"):
        old.unlink()
    for i in range(0, len(lines), size):
        (out / f"todo{i // size + 1:02d}.tsv").write_text("\n".join(lines[i:i + size]) + "\n", encoding="utf-8")
    # term consistency: short key terms already translated in the catalog
    terms = ("Oda", "Özel mesaj", "Yayın", "Ekran paylaş", "Sağırlaştır", "Yönetici paneli", "Etkinlikler",
             "Güncellemeler", "Ayarlar", "Sunucu", "Mikrofonu kapat", "Katıl", "Ayrıl")
    gl = [f"{e['src']}\t{esc(done[e['id']][0])}" for e in E if e["src"] in terms and e["id"] in done]
    (out / "glossary.tsv").write_text("\n".join(gl) + "\n", encoding="utf-8")
    print(f"{lang}: {len(lines)} missing, {(len(lines) + size - 1) // size} chunks, plural forms {CATALOGS[lang]}")


def import_(lang, files):
    E = entries()
    done = current(lang, E)
    errors, added = [], 0
    for f in files:
        for line in pathlib.Path(f).read_text(encoding="utf-8-sig").splitlines():
            p = line.rstrip("\r").split("\t")
            if len(p) < 2 or not p[0].strip().isdigit() or int(p[0]) >= len(E):
                continue
            e = E[int(p[0])]
            forms = [fix_space(e["src"], unesc(x)) if x.strip() else "" for x in p[1:]]
            why = problem(lang, e, forms)
            if why:
                errors.append(f"{e['id']} {why[1]} | {esc(e['src'])[:80]}")
            else:
                done[e["id"]] = forms
                added += 1
    save(lang, E, done)
    for err in errors[:40]:
        print("FAIL", err)
    print(f"{lang}: {added} applied, {len(errors)} errors, {len(E) - len(done)} missing")


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == "status":
        status()
    elif cmd == "export":
        export(args[0], args[1], int(args[2]) if len(args) > 2 else 250)
    elif cmd == "import":
        import_(args[0], args[1:])
    else:
        sys.exit(__doc__)
