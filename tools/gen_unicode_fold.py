#!/usr/bin/env python3
"""Generates server/src/UnicodeTables.h: canonical decomposition, combining class and single character lower case tables.

The source is Python's unicodedata module (no separate dependency/download). Used only by the new identity collision check.
"""
import pathlib
import unicodedata

decomp, ccc, lower = [], [], []
for cp in range(0x110000):
    if 0xD800 <= cp <= 0xDFFF or 0xAC00 <= cp <= 0xD7A3:   # Hangul syllables decompose by algorithm
        continue
    c = chr(cp)
    d = unicodedata.decomposition(c)
    if d and not d.startswith("<"):
        p = [int(x, 16) for x in d.split()]
        decomp.append((cp, p[0], p[1] if len(p) > 1 else 0))
    if unicodedata.combining(c):
        ccc.append((cp, unicodedata.combining(c)))
    l = c.lower()
    if len(l) == 1 and l != c:
        lower.append((cp, ord(l)))


def table(name, kind, rows):
    body = "".join("    {" + ",".join(f"0x{v:X}" for v in r) + "},\n" for r in rows)
    return f"inline constexpr {kind} {name}[] = {{\n{body}}};\n"


out = f"""// GENERATED FILE — tools/gen_unicode_fold.py (Unicode {unicodedata.unidata_version}). Do not edit by hand.
#pragma once

namespace identity::tables {{

struct Decomp {{ char32_t cp, first, second; }};
struct Class {{ char32_t cp; unsigned char ccc; }};
struct Lower {{ char32_t cp, to; }};

{table("kDecomp", "Decomp", decomp)}
{table("kClass", "Class", ccc)}
{table("kLower", "Lower", lower)}
}}  // namespace identity::tables
"""
path = pathlib.Path(__file__).resolve().parent.parent / "server" / "src" / "UnicodeTables.h"
path.write_text(out, encoding="utf-8", newline="\n")
print(len(decomp), len(ccc), len(lower), unicodedata.unidata_version)
