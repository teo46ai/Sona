#pragma once
// Link preview: platform adapters. PURE — no network. For each platform: (1) which address to request,
// (2) how to parse the response, (3) a fallback card with REAL information extractable from the URL when unreachable.
// Real platform behaviour (bot protection, API changes) is NOT assumed verified in this file: see docs/MEDIA_QUALITY_EXPERIENCE_PLAN.md §D.
#include <QCoreApplication>
#include "HtmlMeta.h"
#include "UrlPolicy.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace linkpreview {

struct Preview {
    QString platform;      // "youtube", "steam", "sahibinden", ... ya da "web"
    QString kind;          // "video", "shorts", "app", "workshop", "listing", "article", "page"
    QString site;          // "YouTube", "Steam", ...
    QString title;
    QString subtitle;      // channel / developer / author
    QString description;
    QString price;         // "₺ 249,00" or "Ücretsiz" (Steam); if a listing provides it
    QString badge;         // such as "-%20"
    QString imageUrl;      // https, policy verified; remote address until downloaded to disk
    QString url;           // opened on click (original link)
    bool fallback = false; // unreachable: only information derived from the URL
};

enum class Mode { OEmbed, OpenGraph, SteamApp, WikiSummary, None };

struct Plan {
    bool ok = false;
    QString platform, site, kind;
    Mode mode = Mode::None;
    QUrl fetchUrl;         // request address for preview data
    QUrl pageUrl;          // original (normalized) page
    QString fixedImage;    // thumbnail known from the URL (e.g. YouTube)
    QString idText;        // id extracted from the URL (listing number, video id...)
    bool generic = false;  // outside the allowlist: only with the setting on
};

namespace detail {
inline QString clean(const QString& in, int maxLen) {
    QString o;
    o.reserve(qMin<qsizetype>(in.size(), maxLen + 4));
    bool space = false;
    for (QChar c : in) {
        const ushort u = c.unicode();
        const bool ctrl = u < 0x20 || u == 0x7F || (u >= 0x80 && u < 0xA0) || u == 0x200E || u == 0x200F || (u >= 0x202A && u <= 0x202E) ||
                          (u >= 0x2066 && u <= 0x2069) || u == 0xFEFF;   // bidirectional control characters
        if (ctrl || c.isSpace()) { space = !o.isEmpty(); continue; }
        if (space) { o += ' '; space = false; }
        o += c;
        if (o.size() > maxLen) break;
    }
    if (o.size() > maxLen) { o.truncate(maxLen - 1); o += QChar(0x2026); }
    return o;
}
inline QString stripTags(const QString& html) {
    QString t = html;
    t.remove(QRegularExpression("<script.*?</script>", QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption));
    t.replace(QRegularExpression("<br\\s*/?>", QRegularExpression::CaseInsensitiveOption), " ");
    t.remove(QRegularExpression("<[^>]*>"));
    return decodeEntities(t);
}
inline QString safeImage(const QString& u, const QUrl& base = {}) {
    if (u.isEmpty()) return {};
    QUrl x(u, QUrl::StrictMode);
    if (x.isRelative() && base.isValid()) x = base.resolved(x);
    if (x.scheme() == "http") x.setScheme("https");
    const auto c = checkUrl(x.toString(QUrl::FullyEncoded));
    return c.ok ? c.url.toString(QUrl::FullyEncoded) : QString();
}
inline QUrl withQuery(const QString& base, const QList<QPair<QString, QString>>& items) {
    QUrl u(base);
    QUrlQuery q;
    for (const auto& kv : items) q.addQueryItem(kv.first, kv.second);
    u.setQuery(q);
    return u;
}
}  // namespace detail

inline Plan planFor(const QString& rawUrl, bool genericAllowed) {
    Plan p;
    const UrlCheck c = checkUrl(rawUrl);
    if (!c.ok) return p;
    const QString h = c.host;
    const QString path = c.url.path();
    p.pageUrl = c.url;
    auto set = [&](const char* plat, const QString& site, const char* kind, Mode m) {
        p.ok = true; p.platform = plat; p.site = site; p.kind = kind; p.mode = m; p.fetchUrl = c.url;
    };
    static const QRegularExpression ytId("^[A-Za-z0-9_-]{11}$");
    // ---------------------------------------------------------------- YouTube (+ Shorts)
    if (hostMatches(h, "youtube.com") || h == "youtu.be" || hostMatches(h, "youtube-nocookie.com")) {
        QString id; bool shorts = false;
        if (h == "youtu.be") id = path.section('/', 1, 1);
        else if (path == "/watch") id = QUrlQuery(c.url).queryItemValue("v");
        else if (path.startsWith("/shorts/")) { id = path.section('/', 2, 2); shorts = true; }
        else if (path.startsWith("/embed/") || path.startsWith("/live/")) id = path.section('/', 2, 2);
        if (!ytId.match(id).hasMatch()) return Plan{};
        set("youtube", "YouTube", shorts ? "shorts" : "video", Mode::OEmbed);
        p.idText = id;
        p.fetchUrl = detail::withQuery("https://www.youtube.com/oembed",
                                       {{"format", "json"}, {"url", "https://www.youtube.com/watch?v=" + id}});
        p.fixedImage = "https://i.ytimg.com/vi/" + id + "/hqdefault.jpg";
        return p;
    }
    // ---------------------------------------------------------------- Steam Store / Workshop
    if (h == "store.steampowered.com") {
        static const QRegularExpression app("^/app/(\\d{1,9})(?:/|$)");
        const auto m = app.match(path);
        if (!m.hasMatch()) return Plan{};
        set("steam", "Steam", "app", Mode::SteamApp);
        p.idText = m.captured(1);
        p.fetchUrl = detail::withQuery("https://store.steampowered.com/api/appdetails",
                                       {{"appids", p.idText}, {"cc", "tr"}, {"l", "turkish"}});
        return p;
    }
    if (h == "steamcommunity.com" && (path.startsWith("/sharedfiles/filedetails") || path.startsWith("/workshop/filedetails"))) {
        const QString id = QUrlQuery(c.url).queryItemValue("id");
        static const QRegularExpression num("^\\d{1,20}$");
        if (!num.match(id).hasMatch()) return Plan{};
        set("steam", QCoreApplication::translate("LinkPreview", "Steam Atölye"), "workshop", Mode::OpenGraph);
        p.idText = id;
        p.fetchUrl = detail::withQuery("https://steamcommunity.com/sharedfiles/filedetails/", {{"id", id}, {"l", "turkish"}});
        return p;
    }
    // ---------------------------------------------------------------- Sahibinden (OG; possible bot protection → fallback card)
    if (hostMatches(h, "sahibinden.com")) {
        static const QRegularExpression ilan("-(\\d{6,12})(?:/detay)?/?$");
        const auto m = ilan.match(path);
        if (!path.startsWith("/ilan/") || !m.hasMatch()) return Plan{};
        set("sahibinden", "sahibinden.com", "listing", Mode::OpenGraph);
        p.idText = m.captured(1);
        return p;
    }
    // ---------------------------------------------------------------- oEmbed providers
    if (h == "open.spotify.com") {
        set("spotify", "Spotify", "page", Mode::OEmbed);
        p.fetchUrl = detail::withQuery("https://open.spotify.com/oembed", {{"url", c.url.toString(QUrl::FullyEncoded)}});
        return p;
    }
    if (hostMatches(h, "tiktok.com")) {
        set("tiktok", "TikTok", "video", Mode::OEmbed);
        p.fetchUrl = detail::withQuery("https://www.tiktok.com/oembed", {{"url", c.url.toString(QUrl::FullyEncoded)}});
        return p;
    }
    if (h == "x.com" || h == "twitter.com" || h == "www.x.com" || h == "www.twitter.com" || h == "mobile.twitter.com") {
        set("x", "X", "page", Mode::OEmbed);
        p.fetchUrl = detail::withQuery("https://publish.twitter.com/oembed",
                                       {{"url", c.url.toString(QUrl::FullyEncoded)}, {"omit_script", "1"}, {"dnt", "true"}});
        return p;
    }
    // ---------------------------------------------------------------- Wikipedia summary API
    if (h.endsWith(".wikipedia.org") && path.startsWith("/wiki/") && path.size() > 6) {
        const QString lang = h.section('.', 0, 0);
        static const QRegularExpression l("^[a-z]{2,3}(?:-[a-z]{2,8})?$");
        if (h.section('.', 0, -3) != lang || !l.match(lang).hasMatch()) return Plan{};   // mobile subdomains not included
        set("wikipedia", "Vikipedi", "article", Mode::WikiSummary);
        p.fetchUrl = QUrl("https://" + h + "/api/rest_v1/page/summary/" + path.mid(6), QUrl::StrictMode);
        return p;
    }
    // ---------------------------------------------------------------- Open Graph platforms
    struct Og { const char* suffix; const char* plat; const char* site; const char* kind; };
    static const Og ogs[] = {
        {"github.com", "github", "GitHub", "page"},       {"twitch.tv", "twitch", "Twitch", "video"},
        {"reddit.com", "reddit", "Reddit", "page"},       {"instagram.com", "instagram", "Instagram", "page"},
        {"trendyol.com", "trendyol", "Trendyol", "listing"}, {"hepsiburada.com", "hepsiburada", "Hepsiburada", "listing"},
        {"amazon.com.tr", "amazon", "Amazon", "listing"}, {"amazon.com", "amazon", "Amazon", "listing"},
        {"amazon.de", "amazon", "Amazon", "listing"},     {"amazon.co.uk", "amazon", "Amazon", "listing"},
    };
    for (const Og& o : ogs)
        if (hostMatches(h, o.suffix)) { set(o.plat, o.site, o.kind, Mode::OpenGraph); return p; }
    if (!genericAllowed) return Plan{};
    set("web", h.toUtf8().constData(), "page", Mode::OpenGraph);
    p.site = h;
    p.generic = true;
    return p;
}

// Response → Preview. body: raw bytes; contentType: from the response header (lowercase, may include charset)
inline bool parsePreview(const Plan& plan, const QByteArray& body, const QString& contentType, Preview& out) {
    out = Preview{};
    out.platform = plan.platform;
    out.kind = plan.kind;
    out.site = plan.site;
    out.url = plan.pageUrl.toString(QUrl::FullyEncoded);
    out.imageUrl = plan.fixedImage;
    QString charset;
    const int ci = contentType.indexOf("charset=");
    if (ci >= 0) charset = contentType.mid(ci + 8).section(';', 0, 0).trimmed().remove('"');
    switch (plan.mode) {
    case Mode::OEmbed: {
        if (body.size() > 512 * 1024) return false;
        const auto doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) return false;
        const QJsonObject o = doc.object();
        out.title = detail::clean(o.value("title").toString(), 200);
        out.subtitle = detail::clean(o.value("author_name").toString(), 100);
        if (out.title.isEmpty() && plan.platform == "x") {                        // X: oEmbed gives no title; the text is in <blockquote><p>
            const QString txt = detail::clean(detail::stripTags(o.value("html").toString()), 280);
            out.title = out.subtitle.isEmpty() ? QCoreApplication::translate("LinkPreview", "X gönderisi") : out.subtitle + " (X)";
            out.description = txt;
        }
        if (out.imageUrl.isEmpty()) out.imageUrl = detail::safeImage(o.value("thumbnail_url").toString());
        return !out.title.isEmpty();
    }
    case Mode::SteamApp: {
        if (body.size() > 1024 * 1024) return false;
        const auto doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) return false;
        const QJsonObject root = doc.object().value(plan.idText).toObject();
        if (!root.value("success").toBool()) return false;
        const QJsonObject d = root.value("data").toObject();
        out.title = detail::clean(d.value("name").toString(), 160);
        out.description = detail::clean(d.value("short_description").toString(), 300);
        const QJsonArray devs = d.value("developers").toArray();
        if (!devs.isEmpty()) out.subtitle = detail::clean(devs.first().toString(), 100);
        out.imageUrl = detail::safeImage(d.value("header_image").toString());
        if (d.value("is_free").toBool()) out.price = QCoreApplication::translate("LinkPreview", "Ücretsiz");
        else {
            const QJsonObject po = d.value("price_overview").toObject();
            out.price = detail::clean(po.value("final_formatted").toString(), 40);
            const int disc = po.value("discount_percent").toInt();
            if (disc > 0 && disc <= 100) out.badge = QStringLiteral("-%") + QString::number(disc);
        }
        return !out.title.isEmpty();
    }
    case Mode::WikiSummary: {
        if (body.size() > 512 * 1024) return false;
        const auto doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) return false;
        const QJsonObject o = doc.object();
        out.title = detail::clean(o.value("title").toString(), 160);
        out.subtitle = detail::clean(o.value("description").toString(), 120);
        out.description = detail::clean(o.value("extract").toString(), 320);
        out.imageUrl = detail::safeImage(o.value("thumbnail").toObject().value("source").toString());
        return !out.title.isEmpty();
    }
    case Mode::OpenGraph: {
        const MetaTags m = parseHtmlMeta(body, charset);
        auto pick = [&](std::initializer_list<const char*> keys) {
            for (const char* k : keys) { const QString v = m.meta.value(QString::fromLatin1(k)); if (!v.trimmed().isEmpty()) return v; }
            return QString();
        };
        out.title = detail::clean(pick({"og:title", "twitter:title", "title"}), 200);
        if (out.title.isEmpty()) out.title = detail::clean(m.title, 200);
        out.description = detail::clean(pick({"og:description", "twitter:description", "description"}), 300);
        const QString site = detail::clean(pick({"og:site_name"}), 60);
        if (!site.isEmpty() && plan.generic) out.site = site;
        const QString img = pick({"og:image:secure_url", "og:image", "twitter:image", "twitter:image:src"});
        if (out.imageUrl.isEmpty()) out.imageUrl = detail::safeImage(img, plan.fetchUrl);
        const QString amount = pick({"product:price:amount", "og:price:amount"});
        const QString cur = pick({"product:price:currency", "og:price:currency"});
        if (!amount.isEmpty() && amount.size() <= 20) out.price = detail::clean(amount + (cur.isEmpty() ? QString() : " " + cur), 40);
        if (plan.platform == "sahibinden" && out.title.isEmpty()) return false;
        return !out.title.isEmpty();
    }
    case Mode::None: break;
    }
    return false;
}

// When unreachable: only what can be CERTAINLY extracted from the URL (no guessing)
inline Preview fallbackPreview(const Plan& plan) {
    Preview p;
    p.platform = plan.platform;
    p.kind = plan.kind;
    p.site = plan.site;
    p.url = plan.pageUrl.toString(QUrl::FullyEncoded);
    p.fallback = true;
    p.imageUrl = plan.fixedImage;
    if (plan.platform == "sahibinden") { p.title = QCoreApplication::translate("LinkPreview", "sahibinden.com ilanı"); p.description = QCoreApplication::translate("LinkPreview", "İlan No: %1").arg(plan.idText); }
    else if (plan.platform == "youtube") { p.title = plan.kind == "shorts" ? QStringLiteral("YouTube Shorts videosu") : QStringLiteral("YouTube videosu"); }
    else if (plan.platform == "steam" && plan.kind == "app") { p.title = QCoreApplication::translate("LinkPreview", "Steam uygulaması"); p.description = QCoreApplication::translate("LinkPreview", "Uygulama No: %1").arg(plan.idText); }
    else if (plan.platform == "steam") { p.title = QCoreApplication::translate("LinkPreview", "Steam Atölye öğesi"); p.description = QCoreApplication::translate("LinkPreview", "Öğe No: %1").arg(plan.idText); }
    else p.title = plan.pageUrl.host();
    return p;
}

}  // namespace linkpreview
