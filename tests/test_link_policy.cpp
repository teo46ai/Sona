// Link preview: URL policy, address policy, HTML/oEmbed parsers, adapter plans (iteration 15.2 D). No network.
#include "app/linkpreview/AddressPolicy.h"
#include "app/linkpreview/Adapters.h"

#include <QCoreApplication>
#include <cstdio>
#include <random>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace linkpreview;

static bool okUrl(const char* s) { return checkUrl(QString::fromUtf8(s)).ok; }
static bool pub(const char* s) { return isPublicAddress(QHostAddress(QString::fromLatin1(s))); }

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    // ---- URL ilkesi: kabul
    CHECK(okUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ"));
    CHECK(okUrl("http://store.steampowered.com/app/620/Portal_2/"));            // http → upgraded to https
    CHECK(checkUrl("http://store.steampowered.com/app/620").url.scheme() == "https");
    CHECK(okUrl("https://www.sahibinden.com/ilan/vasita-otomobil-honda-civic-1234567890/detay"));
    CHECK(okUrl("https://example.com:443/yol"));
    CHECK(okUrl("https://bücher.example/yol"));                                   // IDN → ACE
    CHECK(checkUrl("https://bücher.example/").host == "xn--bcher-kva.example");
    CHECK(checkUrl("https://EXAMPLE.com/A#parca").url.toString() == "https://example.com/A");   // fragment dropped
    // ---- URL policy: refused (SSRF / privacy)
    CHECK(!okUrl("ftp://example.com/x"));
    CHECK(!okUrl("file:///etc/passwd"));
    CHECK(!okUrl("javascript:alert(1)"));
    CHECK(!okUrl("data:text/html,<b>x</b>"));
    CHECK(!okUrl("https://user:pass@example.com/"));
    CHECK(!okUrl("https://example.com@evil.com/"));
    CHECK(!okUrl("https://evil.com@127.0.0.1/"));
    CHECK(!okUrl("https://127.0.0.1/"));
    CHECK(!okUrl("https://127.1/"));
    CHECK(!okUrl("https://2130706433/"));                                          // decimal IP
    CHECK(!okUrl("https://0x7f.0.0.1/"));                                         // hexadecimal
    CHECK(!okUrl("https://0177.0.0.1/"));                                         // sekizlik
    CHECK(!okUrl("https://[::1]/"));
    CHECK(!okUrl("https://[::ffff:127.0.0.1]/"));
    CHECK(!okUrl("https://[fe80::1]/"));
    CHECK(!okUrl("https://localhost/"));
    CHECK(!okUrl("https://intranet/"));
    CHECK(!okUrl("https://printer.local/"));
    CHECK(!okUrl("https://x.internal/"));
    CHECK(!okUrl("https://example.com:8080/"));
    CHECK(!okUrl("https://example.com:22/"));
    CHECK(!okUrl("https://example.com/?token=abc"));
    CHECK(!okUrl("https://example.com/?a=1&Access_Token=abc"));
    CHECK(!okUrl("https://example.com/?X-Amz-Signature=zzz"));
    CHECK(!okUrl("https://exam ple.com/"));
    CHECK(!okUrl("https://example.com/\x01"));
    CHECK(!okUrl("https://аpple.com/"));                                       // Kiril 'а' + Latin
    CHECK(!okUrl("https://example.com.127.0.0.1/"));                              // numeric TLD
    CHECK(!okUrl(""));
    CHECK(!okUrl("/relatif/yol"));
    {
        QString longUrl = "https://example.com/" + QString(2100, 'a');
        CHECK(!checkUrl(longUrl).ok);
    }

    // ---- Adres ilkesi
    for (const char* a : {"127.0.0.1", "10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.1", "169.254.169.254", "100.64.0.1", "0.0.0.0",
                          "224.0.0.1", "255.255.255.255", "192.0.2.1", "198.18.0.1", "203.0.113.5", "240.0.0.1",
                          "::1", "::", "fe80::1", "fc00::1", "fd00:ec2::254", "ff02::1", "::ffff:127.0.0.1", "::ffff:10.0.0.1",
                          "64:ff9b::7f00:1", "64:ff9b::a9fe:a9fe", "2002:7f00:1::1", "2001:db8::1", "2001::1", "100::1", "fec0::1"})
        CHECK(!pub(a));
    for (const char* a : {"8.8.8.8", "1.1.1.1", "142.250.80.46", "172.15.0.1", "172.32.0.1", "100.63.255.255", "100.128.0.1", "2606:4700:4700::1111",
                          "2a00:1450:4001:81b::200e", "64:ff9b::808:808", "::ffff:8.8.8.8"})
        CHECK(pub(a));
    CHECK(!allPublic({}));
    CHECK(!allPublic({QHostAddress("8.8.8.8"), QHostAddress("10.0.0.1")}));         // mixed set → all refused (rebinding)
    CHECK(allPublic({QHostAddress("8.8.8.8"), QHostAddress("2606:4700:4700::1111")}));

    // ---- Adapter plans
    {
        Plan p = planFor("https://youtu.be/dQw4w9WgXcQ?t=5", false);
        CHECK(p.ok && p.platform == "youtube" && p.kind == "video" && p.idText == "dQw4w9WgXcQ");
        CHECK(p.fetchUrl.host() == "www.youtube.com" && p.fetchUrl.path() == "/oembed");
        CHECK(p.fixedImage == "https://i.ytimg.com/vi/dQw4w9WgXcQ/hqdefault.jpg");
        p = planFor("https://www.youtube.com/shorts/abcdEFGhij_", false);
        CHECK(p.ok && p.kind == "shorts");
        CHECK(!planFor("https://www.youtube.com/watch?v=kisa", false).ok);          // invalid id
        CHECK(!planFor("https://www.youtube.com.evil.com/watch?v=dQw4w9WgXcQ", false).ok);   // fake subdomain
        p = planFor("https://store.steampowered.com/app/620/Portal_2/", false);
        CHECK(p.ok && p.mode == Mode::SteamApp && p.fetchUrl.toString().contains("appids=620") && p.fetchUrl.toString().contains("cc=tr"));
        p = planFor("https://steamcommunity.com/sharedfiles/filedetails/?id=123456789", false);
        CHECK(p.ok && p.kind == "workshop" && p.mode == Mode::OpenGraph);
        CHECK(!planFor("https://steamcommunity.com/sharedfiles/filedetails/?id=abc", false).ok);
        p = planFor("https://www.sahibinden.com/ilan/emlak-konut-satilik-daire-1234567890/detay", false);
        CHECK(p.ok && p.platform == "sahibinden" && p.idText == "1234567890");
        CHECK(!planFor("https://www.sahibinden.com/kategori", false).ok);
        CHECK(planFor("https://tr.wikipedia.org/wiki/Ankara", false).ok);
        CHECK(!planFor("https://tr.m.wikipedia.org/wiki/Ankara", false).ok);
        CHECK(planFor("https://github.com/qt/qtbase", false).ok);
        CHECK(!planFor("https://bilinmeyen-site.example/x", false).ok);              // generic OG off
        p = planFor("https://bilinmeyen-site.example/x", true);
        CHECK(p.ok && p.generic && p.mode == Mode::OpenGraph);
        CHECK(!planFor("https://127.0.0.1/app/620", true).ok);                       // policy applies in generic mode too
    }

    // ---- oEmbed (YouTube)
    {
        Plan p = planFor("https://www.youtube.com/watch?v=dQw4w9WgXcQ", false);
        Preview v;
        const QByteArray js = R"({"title":"Güzel  <b>Video</b>‮","author_name":"Kanal Adı","thumbnail_url":"https://i.ytimg.com/vi/x/hq.jpg"})";
        CHECK(parsePreview(p, js, "application/json", v));
        CHECK(v.title.contains("Güzel") && !v.title.contains(QChar(0x202E)) && v.subtitle == "Kanal Adı");
        CHECK(v.imageUrl == p.fixedImage);                                           // known thumbnail preferred
        CHECK(!parsePreview(p, "{bozuk", "application/json", v));
        CHECK(!parsePreview(p, QByteArray(600 * 1024, 'x'), "application/json", v));  // too large
    }
    // ---- Steam appdetails
    {
        Plan p = planFor("https://store.steampowered.com/app/620", false);
        Preview v;
        const QByteArray js = R"({"620":{"success":true,"data":{"name":"Portal 2","short_description":"Kısa açıklama","developers":["Valve"],
            "header_image":"https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/620/header.jpg","is_free":false,
            "price_overview":{"final_formatted":"₺ 79,00","discount_percent":75}}}})";
        CHECK(parsePreview(p, js, "application/json", v));
        CHECK(v.title == "Portal 2" && v.subtitle == "Valve" && v.price == "₺ 79,00" && v.badge == "-%75" && v.imageUrl.startsWith("https://"));
        CHECK(!parsePreview(p, R"({"620":{"success":false}})", "application/json", v));
        // a dangerous image address is dropped (content still shown)
        const QByteArray bad = R"({"620":{"success":true,"data":{"name":"X","header_image":"http://127.0.0.1/a.jpg"}}})";
        CHECK(parsePreview(p, bad, "application/json", v) && v.imageUrl.isEmpty());
        const QByteArray fr = R"({"620":{"success":true,"data":{"name":"Oyun","is_free":true}}})";
        CHECK(parsePreview(p, fr, "application/json", v) && v.price == "Ücretsiz");
    }
    // ---- Open Graph (HTML): attribute order, quote kinds, entities, body meta ignored, script does not run/has no effect
    {
        Plan p = planFor("https://github.com/qt/qtbase", false);
        Preview v;
        const QByteArray html =
            "<!doctype html><html><head><title>Yedek &amp; Başlık</title>"
            "<meta content='Qt &quot;temel&quot; kütüphane' property=og:description>"
            "<meta property=\"og:title\" content=\"qt/qtbase: Qt Base\">"
            "<meta property=\"og:image\" content=\"/img/social.png\">"
            "<script>alert(1)</script></head><body><meta property=\"og:title\" content=\"GÖVDEDEKİ SAHTE\"></body></html>";
        CHECK(parsePreview(p, html, "text/html; charset=utf-8", v));
        CHECK(v.title == "qt/qtbase: Qt Base");
        CHECK(v.description == "Qt \"temel\" kütüphane");
        CHECK(v.imageUrl == "https://github.com/img/social.png");                  // relative → absolute
        CHECK(!parsePreview(p, "<html><head></head><body>bos</body></html>", "text/html", v));
        // <title> fallback
        CHECK(parsePreview(p, "<head><title>Sadece Başlık</title></head>", "text/html", v) && v.title == "Sadece Başlık");
        // malicious HTML stays plain text (tags not interpreted; PlainText in QML)
        CHECK(parsePreview(p, "<head><meta property='og:title' content='&lt;img src=x onerror=alert(1)&gt;'></head>", "text/html", v));
        CHECK(v.title == "<img src=x onerror=alert(1)>");
        // javascript:/file: images refused
        CHECK(parsePreview(p, "<head><title>t</title><meta property='og:image' content='javascript:alert(1)'></head>", "text/html", v) && v.imageUrl.isEmpty());
        CHECK(parsePreview(p, "<head><title>t</title><meta property='og:image' content='file:///etc/passwd'></head>", "text/html", v) && v.imageUrl.isEmpty());
        // length limit
        const QByteArray longT = "<head><meta property='og:title' content='" + QByteArray(5000, 'a') + "'></head>";
        CHECK(parsePreview(p, longT, "text/html", v) && v.title.size() <= 200);
    }
    // ---- fallback cards: ONLY what the URL says for certain
    {
        Plan p = planFor("https://www.sahibinden.com/ilan/emlak-konut-satilik-daire-1234567890/detay", false);
        const Preview f = fallbackPreview(p);
        CHECK(f.fallback && f.description == "İlan No: 1234567890" && f.title == "sahibinden.com ilanı" && f.price.isEmpty());
        CHECK(fallbackPreview(planFor("https://youtu.be/dQw4w9WgXcQ", false)).imageUrl.startsWith("https://i.ytimg.com/"));
    }
    // ---- random input: must not crash
    {
        std::mt19937 rng(11);
        QByteArray base = "<head><meta property='og:title' content='a&#x41;&amp;&#0;&#99999999;'><title>x</title></head>";
        Plan p = planFor("https://github.com/qt/qtbase", false);
        for (int i = 0; i < 4000; ++i) {
            QByteArray b = base;
            for (int k = 0; k < 6; ++k) b[int(rng() % b.size())] = char(rng());
            if (rng() % 4 == 0) b.truncate(int(rng() % b.size()));
            Preview v;
            (void)parsePreview(p, b, "text/html", v);
            (void)checkUrl(QString::fromLatin1(b));
        }
        std::printf("fuzz 4000 iterations: no crash\n");
    }

    if (g_fail) { std::printf("%d CHECKS FAILED\n", g_fail); return 1; }
    std::printf("ALL LINK POLICY/PARSER TESTS PASSED\n");
    return 0;
}
