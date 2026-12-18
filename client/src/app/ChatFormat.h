#pragma once
// Chat text -> QML RichText HTML (no Qt Gui, testable pure function).
// Rules: the text is always escaped first; only http(s) links; no links or mentions inside `inline code`;
// an @name mention matches only the full name (@ali does not highlight @alice; @ inside an e-mail does not count);
// trailing punctuation (.,;:!?) and an unmatched closing parenthesis are not part of a link.
// Markdown subset: **bold**, *italic*/_italic_, ~~strikethrough~~, "> " quote line, ```code block```.
#include <QString>
#include <QVector>

namespace chatfmt {

struct Result {
    QString html;
    bool mentionsMe = false;
};

Result format(const QString& text, const QString& myName);

// ---- Long messages and fenced code blocks (it. 24.9) -------------------------------------------------------------
// A message is "rich" if it has a ```fenced``` block or is longer than kRichChars: it is shown as a column of segments
// (ordinary text and code blocks) instead of one RichText item. The RAW text always stays the message; segments only
// describe how to show it. Code content is exact (nothing is trimmed, tabs and spaces kept) and inert text.
constexpr int kRichChars = 4000;          // above this a message is rich even without a fence
constexpr int kBigTextChars = 6000;       // an ordinary text segment above this (or kBigTextLines) is shown as a plain block
constexpr int kBigTextLines = 60;
constexpr int kPreviewLines = 20;         // collapsed code block height
constexpr int kMaxSegments = 40;           // more fences than this: the rest is one plain block (bounded number of QML items)

struct Segment {
    bool code = false;      // code block (or a big plain block)
    QString html;           // text segment: formatted html (bounded: only for text below kBigTextChars)
    QString lang;           // code: language as typed (lower case, <= 20 chars), "" = none
    QString text;           // code: the exact content (no fences)
    QString preview;        // code: first kPreviewLines lines of text
    int lines = 0;          // code: line count
    bool plain = false;     // code: a big ordinary text shown as a block (no language, never highlighted)
};

struct RichResult {
    QVector<Segment> segments;
    QString linkHtml;       // html of the ordinary text segments only (link previews are never taken from code)
    bool mentionsMe = false;
};

bool isRich(const QString& text);
RichResult formatRich(const QString& text, const QString& myName);
// Canonical highlighter language for a typed tag ("py" -> "python"), "" = not supported (plain)
QString canonicalLanguage(const QString& tag);

}  // namespace chatfmt
