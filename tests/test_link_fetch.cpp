// SafeFetcher: behaviour test against a local fake HTTPS server (tests/link_mock_server.py, 127.0.0.1). No internet.
// Test build only hooks (TELSIZ_LINKPREVIEW_TEST) route host names to the fake server; absent from the production binary.
#include "app/linkpreview/SafeFetcher.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSslCertificate>
#include <QTimer>
#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace linkpreview;

static quint16 g_port = 0;

static FetchResult run(SafeFetcher& f, const QString& url, FetchOptions opt = {}) {
    FetchResult out;
    QEventLoop loop;
    QTimer guard; guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, [&] { out.error = "TEST ZAMAN AŞIMI"; loop.quit(); });
    guard.start(20000);
    bool fin = false;
    f.fetch(QUrl(url), opt, [&](const FetchResult& r) { out = r; fin = true; loop.quit(); });
    if (!fin) loop.exec();
    if (qEnvironmentVariableIsSet("TELSIZ_LP_DEBUG")) std::printf("  [%s] ok=%d st=%d err=%s body=%lld\n", qPrintable(url), out.ok, out.status, qPrintable(out.error), (long long)out.body.size());
    return out;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QString tests = QStringLiteral(TELSIZ_TESTS_DIR_STR);
    QProcess py;
    py.setProcessChannelMode(QProcess::MergedChannels);
    bool started = false;
    const QString envPy = qEnvironmentVariable("TELSIZ_PYTHON");
    for (const QString& exe : {envPy, QString("python3"), QString("python")}) {
        if (exe.isEmpty()) continue;
        py.start(exe, {"-E", tests + "/link_mock_server.py"});   // -E: make cryptography in user packages visible
        if (py.waitForStarted(3000) && py.waitForReadyRead(8000)) { started = true; break; }
        py.kill(); py.waitForFinished(1000);
    }
    if (!started) { std::printf("BAŞARISIZ: sahte sunucu başlatılamadı (python bulunamadı?)\n"); return 1; }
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
        static const QStringList mapped = {"mock.test", "www.youtube.com", "i.ytimg.com", "evil.example", "uploads.mock.test"};
        if (!mapped.contains(host)) return false;
        a = QHostAddress::LocalHost; p = g_port; return true;
    };

    SafeFetcher f;
    // ---- normal
    auto r = run(f, "https://mock.test/ok.html");
    CHECK(r.ok && r.status == 200 && r.contentType.startsWith("text/html") && QString::fromUtf8(r.body).contains("og:title"));
    // ---- redirects: free up to 3; 4th refused; loop refused
    r = run(f, "https://mock.test/redir1"); CHECK(r.ok && r.finalUrl.path() == "/ok.html");
    r = run(f, "https://mock.test/redir4"); CHECK(!r.ok && r.error.contains("yönlendirme"));
    r = run(f, "https://mock.test/loop"); CHECK(!r.ok && r.error.contains("yönlendirme"));
    // ---- if the redirect target violates policy NO REQUEST is made
    for (const char* p : {"/redir-private", "/redir-ip6", "/redir-file", "/redir-userinfo"}) {
        r = run(f, QString("https://mock.test") + p);
        CHECK(!r.ok && r.error.contains("url ilkesi"));
    }
    r = run(f, "https://mock.test/redir-http"); CHECK(r.ok && r.finalUrl.scheme() == "https");      // http → https upgrade
    // ---- body limits
    { FetchOptions o; o.maxBytes = 64 * 1024; r = run(f, "https://mock.test/big", o); CHECK(r.ok && r.truncated && r.body.size() == 64 * 1024); }
    r = run(f, "https://mock.test/chunked"); CHECK(r.ok && QString::fromUtf8(r.body).contains("og:description") && QString::fromUtf8(r.body).endsWith("</html>"));
    r = run(f, "https://mock.test/cl-huge"); CHECK(!r.ok && r.error.contains("çok büyük"));
    r = run(f, "https://mock.test/hdr-bomb"); CHECK(!r.ok && r.error.contains("başlık"));
    r = run(f, "https://mock.test/gzip"); CHECK(!r.ok && r.error.contains("sıkıştırılmış"));
    // ---- status codes and content type
    r = run(f, "https://mock.test/404"); CHECK(!r.ok && r.status == 404);
    r = run(f, "https://mock.test/429"); CHECK(!r.ok && r.status == 429);
    r = run(f, "https://mock.test/500"); CHECK(!r.ok && r.status == 500);
    { FetchOptions o; o.allowedTypes = {"text/html"}; r = run(f, "https://mock.test/octet", o); CHECK(!r.ok && r.error.contains("içerik türü")); }
    { FetchOptions o; o.allowedTypes = {"image/"}; r = run(f, "https://mock.test/img.png", o); CHECK(r.ok && r.body.startsWith("\x89PNG")); }
    // ---- timeout
    {
        FetchOptions o; o.timeoutMs = 1500;
        QElapsedTimer t; t.start();
        r = run(f, "https://mock.test/slow", o);
        CHECK(!r.ok && r.error.contains("zaman aşımı") && t.elapsed() < 6000);
    }
    // ---- TLS verification is not ignored
    r = run(f, "https://evil.example/ok.html"); CHECK(!r.ok && r.error.contains("TLS"));              // certificate not issued for this name
    {
        const auto saved = SafeFetcher::testCa;
        SafeFetcher::testCa.clear();                                                                    // no trusted root → system roots
        r = run(f, "https://mock.test/ok.html"); CHECK(!r.ok && r.error.contains("TLS"));
        SafeFetcher::testCa = saved;
    }
    // ---- name resolving to a private address (real DNS path): localhost refused outright by policy
    r = run(f, "https://localhost/"); CHECK(!r.ok && r.error.contains("url ilkesi"));
    r = run(f, "https://10.0.0.1/"); CHECK(!r.ok && r.error.contains("url ilkesi"));
    r = run(f, "ftp://mock.test/ok.html"); CHECK(!r.ok && r.error.contains("url ilkesi"));
    // ---- privacy: requests seen by the server
    r = run(f, "https://mock.test/__log");
    CHECK(r.ok);
    const auto log = QJsonDocument::fromJson(r.body).array();
    int seen = 0, bad = 0, secret = 0;
    for (const auto& v : log) {
        const auto o = v.toObject();
        ++seen;
        if (!o["cookie"].isNull() || !o["auth"].isNull()) ++bad;                               // no cookie/credential
        if (o["enc"].toString() != "identity") ++bad;                                           // no compression requested
        if (!o["ua"].toString().contains("SonaLinkPreview")) ++bad;
        if (o["path"].toString().contains("gizli") || o["path"].toString().contains("passwd")) ++secret;
    }
    CHECK(seen >= 10 && bad == 0);
    CHECK(secret == 0);                                                                           // no request went to redirect targets at all
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
    CHECK(f.active() == 0);                                                                       // no leak: no unfinished work left

    py.kill(); py.waitForFinished(2000);
    if (g_fail) { std::printf("%d KONTROL BAŞARISIZ\n", g_fail); return 1; }
    std::printf("TÜM GÜVENLİ ÇEKİCİ TESTLERİ GEÇTİ\n");
    return 0;
}
