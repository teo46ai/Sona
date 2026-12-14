#pragma once
// Unicode text helpers: cutting at visible character (grapheme cluster) boundaries, folding for search,
// direction control characters. NOT used for identity/key generation (account names are not altered).

#include <QString>
#include <QTextBoundaryFinder>

namespace textutil {

// At most `maxGraphemes` visible characters; emoji sequences and combining marks are not split.
inline QString left(const QString& s, int maxGraphemes) {
    if (s.size() <= maxGraphemes) return s;
    QTextBoundaryFinder f(QTextBoundaryFinder::Grapheme, s);
    qsizetype end = 0;
    for (int i = 0; i < maxGraphemes; ++i) {
        const qsizetype next = f.toNextBoundary();
        if (next < 0) break;
        end = next;
    }
    return s.left(end);
}

inline QString first(const QString& s) { return left(s, 1); }

// Search folding: canonical equivalence (NFD), case, Turkish İ/ı -> i, ß -> ss.
inline QString fold(const QString& s) {
    QString n = s.normalized(QString::NormalizationForm_D).toCaseFolded();
    n.replace(QStringLiteral("i̇"), QStringLiteral("i"));
    n.replace(QChar(0x0131), QLatin1Char('i'));
    n.replace(QChar(0x00DF), QStringLiteral("ss"));
    return n;
}

// Explicit direction embedding/override and isolate controls: they can hide an extension in a file name
// (U+202E). ZWJ/ZWNJ and emoji selectors are kept.
inline bool isBidiControl(QChar c) {
    const ushort u = c.unicode();
    return u == 0x061C || u == 0x200E || u == 0x200F || (u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069);
}

inline QString stripBidiControls(QString s) {
    s.removeIf([](QChar c) { return isBidiControl(c); });
    return s;
}

// Display form of a security relevant technical name (file name). The real name/path does NOT change.
// Direction controls and invisible characters are made visible as "⟨U+202E⟩", runs of spaces collapse to one
// (the extension cannot be pushed off the line) and the result is LTR isolated: the extension stays last in any direction.
inline QString displayFileName(const QString& name) {
    QString out;
    out.reserve(name.size() + 2);
    out += QChar(0x2066);   // LRI
    bool space = false;
    for (const QChar c : name) {
        const ushort u = c.unicode();
        if (c.isSpace()) {
            if (!space) out += QLatin1Char(' ');
            space = true;
            continue;
        }
        space = false;
        const bool hidden = isBidiControl(c) || u < 0x20 || (u >= 0x7F && u <= 0x9F) || u == 0x00AD || u == 0x034F ||
                            u == 0x115F || u == 0x1160 || u == 0x200B || (u >= 0x2060 && u <= 0x2064) ||
                            (u >= 0x206A && u <= 0x206F) || u == 0x2800 || u == 0x3164 || u == 0xFEFF || u == 0xFFA0;
        if (hidden) out += QStringLiteral("⟨U+%1⟩").arg(u, 4, 16, QLatin1Char('0')).toUpper();
        else out += c;
    }
    out += QChar(0x2069);   // PDI
    return out;
}

// Keep technical identifiers such as URL, IP and path from being reordered inside right-to-left text.
inline QString isolateLtr(const QString& s) { return QChar(0x2066) + stripBidiControls(s) + QChar(0x2069); }

}  // namespace textutil
