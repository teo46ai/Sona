#pragma once
// Link preview: URL policy. PURE — no network, Qt Core only.
// Purpose: decide which addresses a preview request MAY be sent to (SSRF/privacy). A refused URL stays a plain link.
// Threat model: docs/THREAT_MODEL.md §Link previews.
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>

namespace linkpreview {

struct UrlCheck {
    bool ok = false;
    QString reason;     // debug/test only (not shown to the user)
    QUrl url;           // normalized (https, no fragment, ACE host name)
    QString host;       // lowercase, ACE
};

namespace detail {
inline bool isDigitsOrHex(const QString& label) {
    if (label.isEmpty()) return false;
    const QString l = label.toLower();
    if (l.startsWith("0x")) return true;
    for (QChar c : l)
        if (!c.isDigit()) return false;
    return true;
}
// Script mixing (homograph): Latin + Cyrillic/Greek mixed in one label
inline bool mixedScript(const QString& unicodeLabel) {
    bool latin = false, other = false;
    for (QChar c : unicodeLabel) {
        if (!c.isLetter()) continue;
        const ushort u = c.unicode();
        if (u < 0x250) latin = true;
        else if ((u >= 0x370 && u <= 0x3FF) || (u >= 0x400 && u <= 0x52F)) other = true;   // Yunan, Kiril
    }
    return latin && other;
}
inline const QStringList& sensitiveKeys() {
    static const QStringList k = {"token", "access_token", "refresh_token", "id_token", "key", "apikey", "api_key", "sig", "signature",
                                  "auth", "authorization", "password", "passwd", "pwd", "secret", "session", "sessionid", "sid",
                                  "code", "otp", "jwt", "bearer", "x-amz-signature", "x-amz-credential", "x-amz-security-token"};
    return k;
}
}  // namespace detail

inline UrlCheck checkUrl(const QString& input) {
    UrlCheck r;
    const QString s = input.trimmed();
    if (s.isEmpty() || s.size() > 2048) { r.reason = "uzunluk"; return r; }
    for (QChar c : s)
        if (c.unicode() < 0x20 || c.unicode() == 0x7F || c == ' ') { r.reason = "denetim karakteri/boşluk"; return r; }
    QUrl u(s, QUrl::StrictMode);
    if (!u.isValid() || u.isRelative()) { r.reason = "geçersiz"; return r; }
    const QString scheme = u.scheme().toLower();
    if (scheme != "http" && scheme != "https") { r.reason = "şema"; return r; }
    if (!u.userInfo().isEmpty() || s.contains('@', Qt::CaseInsensitive) && u.host().isEmpty()) { r.reason = "kullanıcı bilgisi"; return r; }
    if (u.host().isEmpty()) { r.reason = "ana makine yok"; return r; }
    // IPv6 literal and everything containing ':'
    if (u.host().contains(':') || u.host().startsWith('[')) { r.reason = "IP sabit (v6)"; return r; }
    const QString unicodeHost = u.host(QUrl::FullyDecoded).toLower();
    // script mixing per label (before converting to ACE)
    for (const QString& lab : unicodeHost.split('.'))
        if (detail::mixedScript(lab)) { r.reason = "karışık betik (homograf)"; return r; }
    const QString ace = QString::fromLatin1(QUrl::toAce(unicodeHost));
    if (ace.isEmpty() || ace.size() > 253) { r.reason = "ana makine adı"; return r; }
    const QStringList labels = ace.split('.');
    if (labels.size() < 2) { r.reason = "tek etiketli ad"; return r; }                       // localhost, intranet names
    bool allNumeric = true;
    for (const QString& l : labels) {
        if (l.isEmpty() || l.size() > 63) { r.reason = "etiket"; return r; }
        if (!detail::isDigitsOrHex(l)) allNumeric = false;
        for (QChar c : l)
            if (!(c.isLetterOrNumber() || c == '-') || c.unicode() > 0x7E) { r.reason = "ad karakteri"; return r; }
    }
    if (allNumeric) { r.reason = "IP sabit (v4/sekizlik/onaltılık)"; return r; }
    if (detail::isDigitsOrHex(labels.last())) { r.reason = "sayısal TLD"; return r; }            // 127.0.0.1.1 vb.
    static const QStringList badSuffix = {".local", ".localhost", ".localdomain", ".internal", ".lan", ".home", ".corp", ".intranet",
                                          ".arpa", ".onion"};
    for (const QString& b : badSuffix)
        if (ace.endsWith(b) || ace == b.mid(1)) { r.reason = "yerel/özel TLD"; return r; }
    const int port = u.port(-1);
    if (port != -1 && port != 80 && port != 443) { r.reason = "port"; return r; }
    // sensitive query keys: risk of leaking the link to another site → no fetch
    const QUrlQuery q(u);
    for (const auto& kv : q.queryItems(QUrl::FullyDecoded))
        if (detail::sensitiveKeys().contains(kv.first.toLower())) { r.reason = "hassas sorgu anahtarı"; return r; }
    QUrl n;
    n.setScheme("https");           // no request over plain http: upgraded to https (no preview if the server does not support it)
    n.setHost(ace);
    n.setPath(u.path(QUrl::FullyEncoded), QUrl::StrictMode);
    n.setQuery(u.query(QUrl::FullyEncoded), QUrl::StrictMode);
    r.ok = true;
    r.url = n;
    r.host = ace;
    return r;
}

// "site.com" or "x.site.com" → matches with the "site.com" suffix
inline bool hostMatches(const QString& host, const QString& suffix) {
    return host == suffix || host.endsWith("." + suffix);
}

}  // namespace linkpreview
