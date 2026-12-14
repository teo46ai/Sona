#!/usr/bin/env python3
"""Checks the translation catalogs (standard library only).

    python3 tools/check_translations.py             # exit code 1 on error
    python3 tools/check_translations.py --inventory # also list Turkish strings left outside tr()/qsTr()

Checks: missing/unfinished/empty translations, %1..%99 and %n placeholders, number of plural forms, format tags,
leading/trailing space, Turkish letters in the English translation (source leak), machine constants entering the catalog and
that the qsTr/tr strings of the code are in the catalog. The text scan does NOT VERIFY all dynamically built
paths; it does not replace checking the screen.
"""
import collections
import pathlib
import re
import sys
import xml.etree.ElementTree as ET

ROOT = pathlib.Path(__file__).resolve().parent.parent
I18N = ROOT / "client" / "i18n"
# language -> number of plural forms (Qt Linguist rules)
CATALOGS = {"en": 2, "tr": 1, "de": 2, "fr": 2, "es": 2, "it": 2, "pt_BR": 2, "pt_PT": 2, "nl": 2, "ru": 3, "uk": 3,
            "pl": 3, "cs": 3, "ro": 3, "sv": 2, "el": 2, "zh_CN": 1, "zh_TW": 1, "ja": 1, "ko": 1, "hi": 2, "bn": 2,
            "ur": 2, "ar": 6, "fa": 1, "he": 2, "id": 1, "vi": 1, "th": 1, "az": 2}
TURKISH = re.compile("[çğıöşüÇĞİÖŞÜ]")
# Name parts deliberately left in Turkish: built-in activity names come from the server
ALLOWED_TURKISH = ("Çizim", "Sunum", "Türkçe")
PLACEHOLDER = re.compile(r"%L?(\d{1,2}|n)(?!\d)")   # "%100" is not a placeholder
TAG = re.compile(r"</?(b|i|u|a|br|span|font)\b[^>]*>", re.I)
MACHINE = re.compile(r"^(audio|stream|ui|files|sound|perf|activities)/\w+$|^(wav|soft|theme|file):|^TELSIZ_")
LITERAL = r'"(?:[^"\\\n]|\\.)*"'
CALL = re.compile(r'(?:\bqsTr\(|\btr\(|QT_TRANSLATE_NOOP\(\s*"\w+",|\btranslate\(\s*"\w+",)\s*(%s(?:\s*\+?\s*%s)*)' % (LITERAL, LITERAL))


def unescape(literals):
    out = ""
    for lit in re.findall(LITERAL, literals):
        out += re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t"}.get(m.group(1), m.group(1)), lit[1:-1])
    return out


def code_lists(errors):
    """The language lists (C++, CMake, picker) must equal the catalog list."""
    want = set(CATALOGS)
    cpp = (ROOT / "client/src/app/LanguageManager.cpp").read_text(encoding="utf-8")
    cmake = (ROOT / "client/CMakeLists.txt").read_text(encoding="utf-8-sig")
    picker = (ROOT / "client/qml/LanguagePicker.qml").read_text(encoding="utf-8-sig")
    lists = {
        "LanguageManager.cpp": set(re.findall(r'"(\w+)"', re.search(r"kSupported = \{(.*?)\};", cpp, re.S)[1])),
        "CMakeLists.txt": set(re.search(r"set\(TELSIZ_LANGUAGES ([^)]*)\)", cmake)[1].split()) | {"tr"},
        "LanguagePicker.qml": set(re.findall(r'code: "(\w+)"', picker)) - {"system"},
    }
    for name, have in lists.items():
        if have != want:
            errors.append(f"{name}: language list differs: missing {sorted(want - have)}, extra {sorted(have - want)}")


def load(lang):
    path = I18N / f"sona_{lang}.ts"
    messages = []
    for ctx in ET.parse(path).getroot().findall("context"):
        name = ctx.findtext("name")
        for m in ctx.findall("message"):
            tr = m.find("translation")
            forms = [f.text or "" for f in tr.findall("numerusform")] if m.get("numerus") == "yes" else [tr.text or ""]
            messages.append((name, m.findtext("source"), m.get("numerus") == "yes", tr.get("type"), forms))
    return messages


def check(lang, nforms, errors):
    for ctx, source, numerus, kind, forms in load(lang):
        where = f"sona_{lang}.ts [{ctx}] {source!r}"
        if MACHINE.search(source):
            errors.append(f"{where}: a machine constant must not be translated")
        if lang == "tr" and not numerus:
            continue
        if kind:
            errors.append(f"{where}: unfinished ({kind})")
            continue
        if numerus and len(forms) != nforms:
            errors.append(f"{where}: {len(forms)} plural forms, {nforms} expected")
        for text in forms:
            if not text.strip():
                errors.append(f"{where}: empty translation")
                continue
            want = collections.Counter(PLACEHOLDER.findall(source))
            have = collections.Counter(PLACEHOLDER.findall(text))
            if numerus and nforms > 2:   # zero/singular/dual forms may say the number in words
                want.pop("n", None)
                have.pop("n", None)
            if want != have:
                errors.append(f"{where}: placeholder difference {dict(want)} != {dict(have)} -> {text!r}")
            if sorted(t.lower() for t in TAG.findall(source)) != sorted(t.lower() for t in TAG.findall(text)):
                errors.append(f"{where}: format tag difference -> {text!r}")
            if source[:1].isspace() != text[:1].isspace() or source[-1:].isspace() != text[-1:].isspace():
                errors.append(f"{where}: leading/trailing space difference -> {text!r}")
            if lang == "en":
                stripped = text
                for word in ALLOWED_TURKISH:
                    stripped = stripped.replace(word, "")
                if TURKISH.search(stripped):
                    errors.append(f"{where}: Turkish letter in the English translation -> {text!r}")
            elif lang not in ("tr", "az") and text == source and TURKISH.search(source) \
                    and source not in ALLOWED_TURKISH:
                errors.append(f"{where}: source text copied without translation")


def code_files():
    for base, patterns in (("client/qml", ("*.qml",)), ("client/src", ("*.cpp", "*.h")), ("server/activities", ("*.qml",)), ("server/optional", ("*.qml",))):
        for pattern in patterns:
            yield from sorted((ROOT / base).rglob(pattern))


def check_code(errors):
    known = {source for _, source, *_ in load("en")}
    for path in code_files():
        text = "\n".join(line for line in path.read_text(encoding="utf-8-sig").split("\n")
                         if not line.lstrip().startswith("//"))
        for m in CALL.finditer(text):
            source = unescape(m.group(1))
            if source and source not in known:
                errors.append(f"{path.relative_to(ROOT)}: not in the catalog (scripts/i18n-update.ps1): {source!r}")


def inventory():
    skip = re.compile(r"\b(qsTr|tr|tr_|trp)\(|QT_TRANSLATE_NOOP|translate\(|qDebug|qWarning|qInfo|qCritical|static_assert|console\.")
    for path in code_files():
        previous_translated = False
        for no, line in enumerate(path.read_text(encoding="utf-8-sig").split("\n"), 1):
            code = line.split("//")[0]
            if skip.search(code):
                previous_translated = not code.rstrip().endswith((";", ")"))
                continue
            continuation = previous_translated and code.lstrip().startswith(('"', "+"))
            previous_translated = continuation and not code.rstrip().endswith((";", ")"))
            if continuation:
                continue
            for lit in re.findall(LITERAL, code):
                if TURKISH.search(lit):
                    print(f"  {path.relative_to(ROOT).as_posix()}:{no}: {lit}")


def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    errors = []
    for lang, nforms in CATALOGS.items():
        check(lang, nforms, errors)
    check_code(errors)
    code_lists(errors)
    if "--inventory" in sys.argv:
        print("Turkish strings outside tr()/qsTr() (classified by hand):")
        inventory()
    for e in errors:
        print("ERROR:", e)
    total = len(load("en"))
    for lang in CATALOGS:
        if lang != "tr":
            done = sum(1 for *_, kind, forms in load(lang) if not kind and all(f.strip() for f in forms))
            print(f"{lang}: {done}/{total}", end="; ")
    print(f"\n{len(CATALOGS)} languages, {total} entries/language; {len(errors)} errors")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
