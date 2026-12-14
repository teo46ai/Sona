#include "ChatFormat.h"

#include <QRegularExpression>
#include <QStringList>

namespace chatfmt {
namespace {

// Colors assume the default dark/purple theme; ChatView.qml converts these constants for another theme/accent (themeHtml).
const QString kLinkOpen = QStringLiteral("<a href=\"%1\" style=\"color:#a99bff;text-decoration:none\">%2</a>");
const QString kCode = QStringLiteral("<code style=\"background:#2b2f3a\">&nbsp;%1&nbsp;</code>");
const QString kMention = QStringLiteral("<b style=\"color:#c9b8ff\">%1</b>");
const QString kPre = QStringLiteral("<pre style=\"background:#2b2f3a\">%1</pre>");
const QString kQuote = QStringLiteral("<span style=\"color:#8d93a0\">▎</span>&nbsp;");

// Markdown subset (B1) on escaped plain text: **bold**, *italic* / _italic_, ~~strikethrough~~.
// Not applied to link and inline code pieces (they are separate pieces).
QString applyInline(QString h) {
    static const QRegularExpression bold(QStringLiteral(R"(\*\*(?=\S)(.+?)(?<=\S)\*\*)"));
    static const QRegularExpression ital(QStringLiteral(R"((?<![\w*])\*(?=[^\s*])([^*\n]+?)(?<=[^\s*])\*(?![\w*]))"));
    static const QRegularExpression ital2(QStringLiteral(R"((?<![\w_])_(?=[^\s_])([^_\n]+?)(?<=[^\s_])_(?![\w_]))"));
    static const QRegularExpression strike(QStringLiteral(R"(~~(?=\S)(.+?)(?<=\S)~~)"));
    if (h.contains('*')) {
        h.replace(bold, QStringLiteral("<b>\\1</b>"));
        h.replace(ital, QStringLiteral("<i>\\1</i>"));
    }
    if (h.contains('_')) h.replace(ital2, QStringLiteral("<i>\\1</i>"));
    if (h.contains(QLatin1String("~~"))) h.replace(strike, QStringLiteral("<s>\\1</s>"));
    return h;
}

bool isNameChar(QChar c) { return c.isLetterOrNumber() || c == '_'; }

// Strip trailing sentence punctuation and unmatched ')' from a link
int trimUrl(const QString& s, int start, int end) {
    while (end > start) {
        const QChar c = s.at(end - 1);
        if (c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' || c == '\'' || c == '"') {
            --end;
            continue;
        }
        if (c == ')' || c == ']') {
            const QChar open = c == ')' ? '(' : '[';
            const QStringView v = QStringView(s).mid(start, end - start);
            if (v.count(open) < v.count(c)) { --end; continue; }
        }
        break;
    }
    return end;
}

// Plain text piece (outside code and links): escape, highlight mentions
void appendPlainRaw(QString& out, const QString& seg, const QString& myName, bool& mentions) {
    if (myName.isEmpty()) { out += seg.toHtmlEscaped(); return; }
    const QString tag = '@' + myName;
    int pos = 0;
    while (true) {
        const int i = seg.indexOf(tag, pos, Qt::CaseInsensitive);
        if (i < 0) break;
        const int after = i + tag.size();
        const bool leftOk = i == 0 || !isNameChar(seg.at(i - 1));
        const bool rightOk = after >= seg.size() || !isNameChar(seg.at(after));
        if (leftOk && rightOk) {
            out += seg.mid(pos, i - pos).toHtmlEscaped();
            out += kMention.arg(seg.mid(i, tag.size()).toHtmlEscaped());
            mentions = true;
        } else {
            out += seg.mid(pos, after - pos).toHtmlEscaped();
        }
        pos = after;
    }
    out += seg.mid(pos).toHtmlEscaped();
}

void appendPlain(QString& out, const QString& seg, const QString& myName, bool& mentions) {
    QString part;
    appendPlainRaw(part, seg, myName, mentions);
    out += applyInline(part);
}

void appendText(QString& out, const QString& seg, const QString& myName, bool& mentions) {
    static const QRegularExpression urlRe(QStringLiteral(R"(https?://[^\s<>"]+)"));
    int pos = 0;
    auto it = urlRe.globalMatch(seg);
    while (it.hasNext()) {
        const auto m = it.next();
        const int s = int(m.capturedStart());
        const int e = trimUrl(seg, s, int(m.capturedEnd()));
        if (e - s <= 8) continue;   // not a link if only "http://" is left
        appendPlain(out, seg.mid(pos, s - pos), myName, mentions);
        const QString url = seg.mid(s, e - s).toHtmlEscaped();
        out += kLinkOpen.arg(url, url);
        pos = e;
    }
    appendPlain(out, seg.mid(pos), myName, mentions);
}

// Text outside code blocks: inline code, links, mentions, markdown; lines starting with "> " are quotes
QString formatBody(const QString& text, const QString& myName, bool& mentions) {
    QString out;
    out.reserve(text.size() + 32);
    // no link/mention/formatting inside `inline code` (one line)
    static const QRegularExpression codeRe(QStringLiteral("`([^`\\n]+)`"));
    int pos = 0;
    auto it = codeRe.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        appendText(out, text.mid(pos, m.capturedStart() - pos), myName, mentions);
        out += kCode.arg(m.captured(1).toHtmlEscaped());
        pos = int(m.capturedEnd());
    }
    appendText(out, text.mid(pos), myName, mentions);
    if (out.contains(QLatin1String("&gt; "))) {
        QStringList lines = out.split('\n');
        for (QString& l : lines)
            if (l.startsWith(QLatin1String("&gt; "))) l = kQuote + l.mid(5);
        out = lines.join('\n');
    }
    out.replace('\n', QStringLiteral("<br>"));
    return out;
}

}  // namespace

Result format(const QString& text, const QString& myName) {
    Result r;
    if (!text.contains(QLatin1String("```"))) {
        r.html = formatBody(text, myName, r.mentionsMe);
        return r;
    }
    // ```code block```: content is only escaped (no formatting, links or mentions), line breaks kept
    const QStringList parts = text.split(QStringLiteral("```"));
    QString out;
    for (int i = 0; i < parts.size(); ++i) {
        const bool code = (i % 2 == 1) && i < parts.size() - 1;   // an unmatched last ``` is plain text
        if (code) {
            QString c = parts[i];
            // ```lang\n... : a single word first line is the language tag, not shown
            const int nl = c.indexOf('\n');
            if (nl >= 0 && nl < 20 && !c.left(nl).contains(' ')) c = c.mid(nl + 1);
            if (c.endsWith('\n')) c.chop(1);
            out += kPre.arg(c.toHtmlEscaped());
        } else {
            QString t = parts[i];
            if (i > 0 && i % 2 == 0 && t.startsWith('\n')) t.remove(0, 1);   // line break right after the block
            if (i % 2 == 1) t.prepend(QStringLiteral("```"));
            out += formatBody(t, myName, r.mentionsMe);
        }
    }
    r.html = out;
    return r;
}

}  // namespace chatfmt
