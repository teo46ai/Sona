#pragma once
// Link preview: HTML <meta>/<title> parser. PURE. HTML is NEVER executed/rendered: only plain text is extracted
// from tag attributes; the result is shown in QML with Text.PlainText.
#include <QByteArray>
#include <QHash>
#include <QRegularExpression>
#include <QString>
#include <QStringConverter>

namespace linkpreview {

struct MetaTags {
    QHash<QString, QString> meta;   // lowercase key: "og:title", "description", "twitter:image" ...
    QString title;                  // <title>
};

namespace detail {
inline QString decodeEntities(QString s) {
    if (!s.contains('&')) return s;
    static const QHash<QString, QString> named = {{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"},
                                                  {"nbsp", " "}, {"ndash", "–"}, {"mdash", "—"}, {"hellip", "…"}, {"copy", "©"}};
    QString out;
    out.reserve(s.size());
    for (int i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        const int semi = s.indexOf(';', i + 1);
        if (semi < 0 || semi - i > 10) { out += s[i]; continue; }
        const QString ent = s.mid(i + 1, semi - i - 1);
        QString rep;
        if (ent.startsWith('#')) {
            bool ok = false;
            const uint cp = ent.startsWith("#x") || ent.startsWith("#X") ? ent.mid(2).toUInt(&ok, 16) : ent.mid(1).toUInt(&ok, 10);
            if (ok && cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF)) rep = QString::fromUcs4(reinterpret_cast<const char32_t*>(&cp), 1);
        } else if (named.contains(ent)) rep = named.value(ent);
        if (rep.isEmpty()) { out += s[i]; continue; }
        out += rep;
        i = semi;
    }
    return out;
}
}  // namespace detail

// bytes: first ~512 KB; contentTypeCharset may be empty
inline MetaTags parseHtmlMeta(const QByteArray& bytes, const QString& contentTypeCharset = QString()) {
    MetaTags m;
    const QByteArray head = bytes.left(512 * 1024);
    QString charset = contentTypeCharset.toLower();
    if (charset.isEmpty()) {
        static const QRegularExpression cs(R"(<meta[^>]+charset\s*=\s*["']?\s*([A-Za-z0-9_\-]+))", QRegularExpression::CaseInsensitiveOption);
        const auto mm = cs.match(QString::fromLatin1(head.left(4096)));
        if (mm.hasMatch()) charset = mm.captured(1).toLower();
    }
    QString html;
    const auto enc = charset.isEmpty() ? std::optional<QStringConverter::Encoding>(QStringConverter::Utf8)
                                       : QStringConverter::encodingForName(charset.toUtf8().constData());
    if (enc) html = QStringDecoder(*enc).decode(head);
    else html = QString::fromUtf8(head);
    // only <head> (if present) is scanned: meta tags in the body are untrusted content
    const int bodyAt = html.indexOf(QRegularExpression("<body[\\s>]", QRegularExpression::CaseInsensitiveOption));
    if (bodyAt > 0) html.truncate(bodyAt);

    static const QRegularExpression tagRe(R"(<meta\b([^>]*)>)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression attrRe(R"re(([A-Za-z_:][-A-Za-z0-9_:.]*)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]+)))re");
    auto it = tagRe.globalMatch(html);
    int guard = 0;
    while (it.hasNext() && ++guard < 400) {
        const auto tag = it.next();
        QString key, content;
        auto ai = attrRe.globalMatch(tag.captured(1));
        while (ai.hasNext()) {
            const auto a = ai.next();
            const QString name = a.captured(1).toLower();
            const QString val = a.captured(2).isNull() ? (a.captured(3).isNull() ? a.captured(4) : a.captured(3)) : a.captured(2);
            if (name == "property" || name == "name" || name == "itemprop") { if (key.isEmpty()) key = val.toLower(); }
            else if (name == "content") content = val;
        }
        if (!key.isEmpty() && !content.isEmpty() && !m.meta.contains(key)) m.meta.insert(key, detail::decodeEntities(content));
    }
    static const QRegularExpression titleRe(R"(<title[^>]*>([^<]{0,400})</title>)", QRegularExpression::CaseInsensitiveOption);
    const auto tm = titleRe.match(html);
    if (tm.hasMatch()) m.title = detail::decodeEntities(tm.captured(1));
    return m;
}

}  // namespace linkpreview
