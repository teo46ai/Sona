// PreviewService end to end (local fake HTTPS; no internet): platform adapters, image decode limits, concurrency, LRU, settings.
#include "app/Settings.h"
#include "app/linkpreview/PreviewService.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSslCertificate>
#include <QTemporaryDir>
#include <QTimer>
#include <QCryptographicHash>
#include <QFileInfo>
#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace linkpreview;
static quint16 g_port = 0;
static int g_maxActive = 0;

static void spin(int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); }

// Request (visible, pinned), wait until it leaves "loading"/"idle" and (if an image is expected) until the image arrives
static QVariantMap waitFor(PreviewService& s, const QString& url, bool wantImage, int ms = 15000, bool persist = true) {
    QElapsedTimer t; t.start();
    s.request({url}, PreviewService::Visible, persist);
    QVariantMap m = s.preview(url);
    while (t.elapsed() < ms) {
        m = s.preview(url);
        const QString st = m.value("state").toString();
        if (st != "loading" && st != "idle" && st != "" && (!wantImage || !m.value("image").toString().isEmpty())) break;
        if (st == "none") break;
        spin(30);
    }
    return m;
}
static QImage imageOf(const QVariantMap& m) {
    const QString u = m.value("image").toString();
    return u.startsWith("image://linkpreview/") ? PreviewService::imageFor(u.mid(20)) : QImage();
}
// request log of the fake server (filtered by path prefix)
static int countLog(PreviewService& svc, const QString& prefix) {
    int count = 0;
    QEventLoop loop;
    FetchOptions o;
    svc.fetcher()->fetch(QUrl("https://mock.test/__log"), o, [&](const FetchResult& r) {
        for (const auto& v : QJsonDocument::fromJson(r.body).array())
            if (v.toObject()["path"].toString().startsWith(prefix)) ++count;
        loop.quit();
    });
    loop.exec();
    return count;
}
static void resetLog(PreviewService& svc) {
    QEventLoop loop; FetchOptions o;
    svc.fetcher()->fetch(QUrl("https://mock.test/__reset"), o, [&](const FetchResult&) { loop.quit(); });
    loop.exec();
}
static void drain(PreviewService& svc, int maxMs = 30000) {
    QElapsedTimer t; t.start(); int quiet = 0;
    while (t.elapsed() < maxMs && quiet < 8) { quiet = (svc.activeRequests() == 0 && svc.queued() == 0) ? quiet + 1 : 0; spin(40); }
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path() + "/cfg");   // do not touch real user settings
    const QString tests = QStringLiteral(TELSIZ_TESTS_DIR_STR);

    QProcess py; py.setProcessChannelMode(QProcess::MergedChannels);
    bool started = false;
    for (const QString& exe : {qEnvironmentVariable("TELSIZ_PYTHON"), QString("python3"), QString("python")}) {
        if (exe.isEmpty()) continue;
        py.start(exe, {"-E", tests + "/link_mock_server.py"});   // -E: make cryptography in user packages visible
        if (py.waitForStarted(3000) && py.waitForReadyRead(8000)) { started = true; break; }
        py.kill(); py.waitForFinished(1000);
    }
    if (!started) { std::printf("FAILED: could not start the fake server\n"); return 1; }
    const QString first = QString::fromUtf8(py.readLine()).trimmed();
    g_port = first.startsWith("PORT ") ? first.mid(5).toUShort() : 0;
    CHECK(g_port != 0);
    while (!py.canReadLine() && py.waitForReadyRead(8000)) {}
    const QByteArray caLine = py.readLine().trimmed();
    const QList<QSslCertificate> certs = caLine.startsWith("CA ")
        ? QSslCertificate::fromData(QByteArray::fromBase64(caLine.mid(3)), QSsl::Der) : QList<QSslCertificate>();
    CHECK(!certs.isEmpty());
    SafeFetcher::testCa = certs;
    SafeFetcher::testResolve = [](const QString& host, QHostAddress& a, quint16& p) {
        static const QStringList mapped = {"mock.test", "www.youtube.com", "i.ytimg.com", "store.steampowered.com", "shared.akamai.steamstatic.com",
                                           "steamcommunity.com", "www.sahibinden.com", "github.com", "tr.wikipedia.org", "uploads.mock.test"};
        if (!mapped.contains(host)) return false;
        a = QHostAddress::LocalHost; p = g_port; return true;
    };

    Settings settings;
    PreviewService svc(&settings);
    svc.setCacheDirForTest(tmp.path() + "/cache");
    QObject::connect(&svc, &PreviewService::updated, [&] { g_maxActive = qMax(g_maxActive, svc.activeRequests()); });

    // ---- settings: default on, generic off
    CHECK(settings.value("ui/linkPreviews").toBool() && !settings.value("ui/linkPreviewsGeneric").toBool());
    // ---- extract: policy + code block + ≤3 + duplicate + allowlist
    {
        const QString t = "bak https://www.youtube.com/watch?v=dQw4w9WgXcQ, ve `https://www.youtube.com/watch?v=aaaaaaaaaaa` ve\n```\nhttps://store.steampowered.com/app/10\n```\n"
                         "https://store.steampowered.com/app/620/Portal_2/ https://store.steampowered.com/app/620/Portal_2/ https://github.com/qt/qtbase "
                         "https://tr.wikipedia.org/wiki/Ankara https://127.0.0.1/ https://bilinmeyen.example/x";
        const QStringList l = svc.extract(t);
        CHECK(l.size() == 3);
        CHECK(l.value(0).contains("youtube.com/watch?v=dQw4w9WgXcQ") && l.value(1).contains("/app/620"));
        CHECK(svc.extract("https://127.0.0.1/ https://bilinmeyen.example/x http://localhost/").isEmpty());   // ilke + allowlist
        CHECK(svc.extract("yazı yok").isEmpty());
    }

    // ---- YouTube: oEmbed + known thumbnail → 640 px JPEG
    const QString yt = "https://www.youtube.com/watch?v=dQw4w9WgXcQ";
    QVariantMap m = waitFor(svc, yt, true);
    CHECK(m["state"] == "ready" && m["title"] == "Test Videosu" && m["subtitle"] == "Test Kanalı" && m["kind"] == "video");
    {
        const QUrl u(m["image"].toString());
        const QImage img = imageOf(m);
        CHECK(u.scheme() == "image" && !img.isNull() && img.width() == 320 && img.height() == 180);
        CHECK(m["imageW"].toInt() == 320 && m["imageH"].toInt() == 180);
    }
    // ---- Steam store
    m = waitFor(svc, "https://store.steampowered.com/app/620/Portal_2/", true);
    CHECK(m["state"] == "ready" && m["title"] == "Portal 2" && m["price"] == "₺ 79,00" && m["badge"] == "-%75" && m["subtitle"] == "Valve");
    // ---- Steam Workshop (Open Graph)
    m = waitFor(svc, "https://steamcommunity.com/sharedfiles/filedetails/?id=123456789", true);
    CHECK(m["state"] == "ready" && m["title"] == "Atölye Öğesi" && m["kind"] == "workshop");
    // ---- Sahibinden: bot protection (403) → only what the URL says for certain
    m = waitFor(svc, "https://www.sahibinden.com/ilan/emlak-konut-satilik-daire-1234567890/detay", false);
    CHECK(m["state"] == "fallback" && m["description"] == "İlan No: 1234567890" && m["price"].toString().isEmpty() && m["image"].toString().isEmpty());
    // ---- Wikipedia: image 800x450 → downscaled to width 640
    m = waitFor(svc, "https://tr.wikipedia.org/wiki/Ankara", true);
    CHECK(m["state"] == "ready" && m["title"] == "Ankara");
    { const QImage img = imageOf(m); CHECK(!img.isNull() && img.width() == 640); }
    // ---- GitHub: Open Graph (title entity decoding)
    m = waitFor(svc, "https://github.com/qt/qtbase", true);
    CHECK(m["state"] == "ready" && m["title"] == "Örnek Sayfa & Başlık");

    // ---- generic Open Graph: off by default → no card; works when turned on; malicious content stays plain text
    svc.request({"https://uploads.mock.test/ok.html"}, 0, true);
    CHECK(svc.preview("https://uploads.mock.test/ok.html")["state"] == "none");
    settings.setValue("ui/linkPreviewsGeneric", true);
    m = waitFor(svc, "https://uploads.mock.test/ok.html", true);
    CHECK(m["state"] == "ready" && m["title"] == "Örnek Sayfa & Başlık");
    m = waitFor(svc, "https://uploads.mock.test/xss", false);
    CHECK(m["state"] == "ready" && m["title"] == "<img src=x onerror=alert(1)>" && m["image"].toString().isEmpty());
    // ---- image bomb and broken image: card shown, no image, no crash
    m = waitFor(svc, "https://uploads.mock.test/og-huge.html", false, 4000);
    CHECK(m["state"] == "ready" && m["image"].toString().isEmpty());
    m = waitFor(svc, "https://uploads.mock.test/og-garbage.html", false, 4000);
    CHECK(m["state"] == "ready" && m["image"].toString().isEmpty());
    // ---- unreachable generic site: NO card (fallback card only on allowlist platforms)
    m = waitFor(svc, "https://uploads.mock.test/404", false);
    CHECK(m["state"] == "none");
    settings.setValue("ui/linkPreviewsGeneric", false);

    // ---- read only: preview() does NOT START a network request (cards in the cache buffer/not visible make no requests)
    {
        resetLog(svc);
        const QString u = "https://www.youtube.com/watch?v=readonly001";
        for (int i = 0; i < 5; ++i) CHECK(svc.preview(u)["state"] == "idle");
        spin(300);
        CHECK(countLog(svc, "/oembed") == 0);
    }
    // ---- cache + dedup: the same URL asked again and again gives one request
    {
        resetLog(svc);
        for (int i = 0; i < 6; ++i) svc.request({yt}, 0, true);
        const QString u2 = "https://www.youtube.com/watch?v=dedup000001";
        for (int i = 0; i < 6; ++i) svc.request({u2, u2}, i % 2, true);
        drain(svc);
        CHECK(countLog(svc, "/oembed") == 1);   // yt is in memory; u2 once
        CHECK(svc.preview(u2)["state"] == "ready");
    }
    // ---- L2 disk: a new service instance (application reopened) loads metadata + thumbnail from the same directory without network
    {
        resetLog(svc);
        Settings s2;
        PreviewService warm(&s2);
        warm.setCacheDirForTest(tmp.path() + "/cache");
        QVariantMap w = waitFor(warm, yt, true, 8000);
        CHECK(w["state"] == "ready" && w["title"] == "Test Videosu");
        CHECK(!imageOf(w).isNull());
        CHECK(countLog(svc, "/oembed") == 0 && countLog(svc, "/vi/") == 0);
        CHECK(warm.stats().metaRequests == 0 && warm.stats().imageRequests == 0 && warm.stats().diskHits >= 1);
        std::printf("  warm cache: metadata requests=%d, image requests=%d, disk hits=%d\n", warm.stats().metaRequests, warm.stats().imageRequests, warm.stats().diskHits);
    }
    // ---- privacy: persist=false (DM) does not write to disk; a no-store response is not written to disk
    {
        const QString dmUrl = "https://www.youtube.com/watch?v=dmonly00001";
        QVariantMap d = waitFor(svc, dmUrl, true, 15000, false);
        CHECK(d["state"] == "ready");
        CHECK(d["image"].toString().startsWith("image://linkpreview/m"));   // memory only
        drain(svc);
        const QString metaFile = tmp.path() + "/cache/meta/" + QString::fromLatin1(QCryptographicHash::hash(dmUrl.toUtf8(), QCryptographicHash::Sha1).toHex()) + ".json";
        CHECK(!QFile::exists(metaFile));
        settings.setValue("ui/linkPreviewsGeneric", true);
        const QString ns = "https://uploads.mock.test/nostore.html";
        QVariantMap n = waitFor(svc, ns, false);
        drain(svc);
        CHECK(n["state"] == "ready");
        CHECK(!QFile::exists(tmp.path() + "/cache/meta/" + QString::fromLatin1(QCryptographicHash::hash(ns.toUtf8(), QCryptographicHash::Sha1).toHex()) + ".json"));
        settings.setValue("ui/linkPreviewsGeneric", false);
    }
    // ---- a broken disk record does not block startup: fetched from the network again
    {
        const QString u = "https://www.youtube.com/watch?v=corrupt0001";
        const QString f = tmp.path() + "/cache/meta/" + QString::fromLatin1(QCryptographicHash::hash(u.toUtf8(), QCryptographicHash::Sha1).toHex()) + ".json";
        QDir().mkpath(QFileInfo(f).absolutePath());
        { QFile c(f); c.open(QIODevice::WriteOnly); c.write("{bozuk json"); }
        QVariantMap c = waitFor(svc, u, false);
        CHECK(c["state"] == "ready");
    }
    // ---- context change: not yet started jobs of the previous chat are dropped
    {
        drain(svc);
        resetLog(svc);
        QStringList many;
        for (int i = 0; i < 20; ++i) many << QString("https://www.youtube.com/watch?v=ctx%1").arg(1000000 + i, 8, 10, QChar('0')).left(43);
        svc.request(many, PreviewService::Prefetch, true);
        const int queuedBefore = svc.queued();
        svc.setContext("ch:baska-oda");
        CHECK(queuedBefore > 0);
        drain(svc);
        CHECK(countLog(svc, "/oembed") == 0);   // the chat changed while the disk was being checked: no network request for any of them
        CHECK(svc.preview(many.last())["state"] == "idle");   // a dropped job can be requested again if it reappears
    }
    // ---- priority: a visible request starts before prefetch
    {
        drain(svc);
        resetLog(svc);
        QStringList pre;
        for (int i = 0; i < 12; ++i) pre << QString("https://www.youtube.com/watch?v=pre%1").arg(10000000 + i).left(43);
        svc.request(pre, PreviewService::Prefetch, true);
        const QString vis = "https://www.youtube.com/watch?v=visible0001";
        svc.request({vis}, PreviewService::Visible, true);
        drain(svc);
        int posVis = -1, idx = 0;
        QEventLoop loop; FetchOptions o;
        svc.fetcher()->fetch(QUrl("https://mock.test/__log"), o, [&](const FetchResult& r) {
            for (const auto& v : QJsonDocument::fromJson(r.body).array()) {
                const QString path = v.toObject()["path"].toString();
                if (!path.startsWith("/oembed")) continue;
                if (path.contains("visible0001")) posVis = idx;
                ++idx;
            }
            loop.quit();
        });
        loop.exec();
        CHECK(posVis >= 0 && posVis <= 3);   // in the first wave (≤3 prefetches already started) or right after
        std::printf("  order of the visible request: %d / %d\n", posVis, idx);
    }
    // ---- gizleme
    svc.hide(yt);
    CHECK(svc.preview(yt)["state"] == "none" && svc.extract(yt).isEmpty());

    // ---- setting off: NO request at all
    settings.setValue("ui/linkPreviews", false);
    CHECK(svc.extract("https://www.youtube.com/watch?v=aaaaaaaaaab").isEmpty());
    svc.request({"https://www.youtube.com/watch?v=aaaaaaaaaab"}, 0, true);
    CHECK(svc.preview("https://www.youtube.com/watch?v=aaaaaaaaaab")["state"] == "none" && svc.queued() == 0);
    settings.setValue("ui/linkPreviews", true);

    // ---- concurrency (≤3 metadata + ≤2 images), bounded queue and memory budget
    {
        drain(svc);
        g_maxActive = 0;
        QStringList ids;
        for (int i = 0; i < 280; ++i) {
            QString id = "ab" + QString::number(1000000 + i);      // pad 9 digits → to 11 characters
            id = (id + "xxxxxxxxxxx").left(11);
            ids << "https://www.youtube.com/watch?v=" + id;
        }
        svc.request(ids, PreviewService::Prefetch, true);
        CHECK(svc.queued() <= 48 * 2);
        drain(svc, 90000);
        CHECK(g_maxActive <= 5);
        CHECK(svc.memBytes() <= (4 << 20));
        std::printf("  max concurrent requests=%d, memory entries=%d (%lld bytes), dropped jobs=%d\n", g_maxActive, svc.cacheSize(),
                    (long long)svc.memBytes(), svc.stats().dropped);
    }
    // ---- clear cache: memory + disk emptied
    {
        bool cleared = false;
        QObject::connect(&svc, &PreviewService::cacheCleared, [&] { cleared = true; });
        svc.clearCache();
        QElapsedTimer t; t.start();
        while (!cleared && t.elapsed() < 5000) spin(30);
        CHECK(cleared && svc.cacheSize() == 0 && svc.diskUsage() == 0);
        CHECK(QDir(tmp.path() + "/cache/meta").entryList({"*.json"}, QDir::Files).isEmpty());
    }

    py.kill(); py.waitForFinished(2000);
    if (g_fail) { std::printf("%d CHECKS FAILED\n", g_fail); return 1; }
    std::printf("ALL PREVIEW SERVICE TESTS PASSED\n");
    return 0;
}
