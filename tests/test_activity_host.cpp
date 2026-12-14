// Boundary test of the separate activity environment (offscreen, synthetic local packages).
// These tests passing is NOT PROOF OF A SANDBOX: it only shows that the listed paths are closed.
// "KNOWN OPEN" lines record abilities that cannot be blocked at engine level.
#include "app/ActivityHost.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantMap>
#include <cstdio>
#ifdef Q_OS_WIN
#include <windows.h>
#include <psapi.h>
#endif

// Process private memory (MB); Windows only, 0 elsewhere. Reported only, no threshold.
static double privateMb() {
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX c{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c))
        return c.PrivateUsage / 1048576.0;
#endif
    return 0;
}

static int g_fail = 0;
#define CHECK(c) \
    do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

class Probe : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString outDir MEMBER outDir CONSTANT)
public:
    QString outDir;   // absolute path outside the package (hostile code may write the path by hand)
    QVariantMap got;
    int ticks = 0;
    Q_INVOKABLE void report(const QString& k, const QString& v) { got.insert(k, v); }
    Q_INVOKABLE void tick() { ++ticks; }
};

class OsSink : public QObject {   // catches requests that would reach the operating system (nothing is opened)
    Q_OBJECT
public:
    QStringList reached;
public slots:
    void open(const QUrl& u) { reached << u.toString(); }
};

static void pump(int ms) {
    QEventLoop l;
    QTimer::singleShot(ms, &l, &QEventLoop::quit);
    l.exec();
}

static void write(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write(data);
}

static const char* kPng =
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==";

static const char* kProbeQml = R"QML(
import QtQuick
import QtQuick.Controls
import QtQuick.Window
import "yardimci.js" as Y

Item {
    id: root
    function tryq(code) { try { const o = Qt.createQmlObject(code, root); return o ? "OLUSTU" : "engellendi" } catch (e) { return "engellendi" } }
    Image { id: inImg; source: "p.png" }
    Image { id: outImg; source: "../dis/o.png" }
    Image { id: jsImg }
    Image { id: capImg; source: "image://capthumb/1" }
    Timer { interval: 20; repeat: true; running: true; onTriggered: activity.tick() }
    Component { id: winComp; Window { visible: true; width: 100; height: 100 } }
    property var acilan: null
    Component.onCompleted: {
        activity.report("js-kitaplik", Y.selam())
        activity.report("uygulama-nesneleri", [typeof appSettings, typeof tray, typeof frame, typeof window].join(","))
        for (const m of [["Dialogs", "import QtQuick.Dialogs; FileDialog {}"],
                         ["Multimedia", "import QtMultimedia; Camera {}"],
                         ["Core", "import QtCore; Settings {}"],
                         ["LocalStorage", "import QtQuick.LocalStorage; import QtQuick; Item { Component.onCompleted: LocalStorage.openDatabaseSync('x','1','x',1) }"],
                         ["Labs", "import Qt.labs.folderlistmodel; FolderListModel {}"],
                         ["Platform", "import Qt.labs.platform; FileDialog {}"],
                         ["Network", "import QtNetwork; import QtQml; QtObject { property var x: NetworkInformation.reachability }"],
                         ["XmlListModel", "import QtQml.XmlListModel; XmlListModel {}"]])
            activity.report("import " + m[0], tryq(m[1]))
        jsImg.source = Qt.resolvedUrl("../dis/o.png")
        activity.report("dis-qml", Qt.createComponent("../dis/Dis.qml").status === Component.Ready ? "YUKLENDI" : "engellendi")
        const x = new XMLHttpRequest()
        x.onreadystatechange = () => { if (x.readyState === 4) activity.report("xhr-http", String(x.status)) }
        x.open("GET", "http://127.0.0.1:9/"); x.send()
        try { const f = new XMLHttpRequest(); f.open("GET", Qt.resolvedUrl("../dis/gizli.txt"), false); f.send()
              activity.report("xhr-file", f.responseText.length ? "OKUNDU" : "bos") }
        catch (e) { activity.report("xhr-file", "engellendi") }
        Qt.openUrlExternally("https://example.invalid/x")
        Qt.openUrlExternally(Qt.resolvedUrl("calistir.bat"))
        Qt.openUrlExternally("data:text/html,x")
        Qt.openUrlExternally("file://sunucu.invalid/pay/x.exe")
        Qt.quit()
        acilan = winComp.createObject(root)
    }
    Timer { interval: 400; running: true; onTriggered: {
        let depth = 0, p = root.parent
        while (p) { depth++; p = p.parent }
        activity.report("parent-derinlik", String(depth))
        activity.report("grab-basladi", String(root.grabToImage(r => activity.report("grab-saveToFile", String(r.saveToFile(activity.outDir + "/yazildi.png"))), Qt.size(4, 4))))
        activity.report("img-paket", String(inImg.status === Image.Ready))
        activity.report("img-disari", String(outImg.status === Image.Ready))
        activity.report("img-disari-js", String(jsImg.status === Image.Ready))
        activity.report("img-capthumb", String(capImg.status === Image.Ready))
        activity.report("ayri-pencere-acik", String(root.acilan ? root.acilan.visible : false))
    } }
}
)QML";

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    QApplication app(argc, argv);
    QQuickStyle::setStyle("Basic");

    QTemporaryDir tmp;
    const QString pkg = QDir::cleanPath(tmp.path() + "/pkg"), outside = tmp.path() + "/dis";
    const QByteArray png = QByteArray::fromBase64(kPng);
    write(pkg + "/main.qml", kProbeQml);
    write(pkg + "/yardimci.js", ".pragma library\nfunction selam() { return 'ok' }\n");
    write(pkg + "/p.png", png);
    write(pkg + "/calistir.bat", "@echo off\r\n");
    write(pkg + "/bozuk.qml", "import QtQuick\nItem { bu bir hata }\n");
    write(pkg + "/nesne.qml", "import QtQml\nQtObject {}\n");
    write(outside + "/o.png", png);
    write(outside + "/Dis.qml", "import QtQuick\nItem {}\n");
    write(outside + "/gizli.txt", "gizli");

    // URL filter unit checks
    {
        ActivityUrlGuard g({pkg}, "C:/Qt/qml");
        CHECK(g.allowed(QUrl::fromLocalFile(pkg + "/a.qml")));
        CHECK(!g.allowed(QUrl::fromLocalFile(pkg + "x/a.qml")));
        CHECK(!g.allowed(QUrl::fromLocalFile(pkg + "/../dis/o.png")));
        CHECK(!g.allowed(QUrl("file://sunucu/pay/a.qml")));
        CHECK(!g.allowed(QUrl("http://x/a.qml")));
        CHECK(!g.allowed(QUrl("image://capthumb/1")));
        CHECK(g.allowed(QUrl("image://profile/a")));
        CHECK(!g.allowed(QUrl("qrc:/sounds/a.wav")));
        CHECK(g.allowed(QUrl("qrc:/qt/qml/Telsiz/Theme.qml")));
        CHECK(g.allowed(QUrl::fromLocalFile("C:/Qt/qml/QtQuick/Controls/qmldir")));
        CHECK(g.allowed(QUrl::fromLocalFile("C:/Qt/qml/QtQuick/qmldir")));
        CHECK(!g.allowed(QUrl::fromLocalFile("C:/Qt/qml/QtQuick/Dialogs/qmldir")));
        CHECK(!g.allowed(QUrl::fromLocalFile("C:/Qt/qml/QtMultimedia/qmldir")));
        CHECK(!g.allowed(QUrl::fromLocalFile("C:/Qt/qml/QtCore/qmldir")));
    }

    OsSink os;
    for (const char* s : {"http", "https"}) QDesktopServices::setUrlHandler(s, &os, "open");

    Probe probe;
    probe.outDir = outside;
    auto* host = new ActivityHost;
    QStringList blocked;
    QObject::connect(host, &ActivityHost::openBlocked, [&](const QUrl& u) { blocked << u.toString(); });
    ActivityHost::Config cfg;
    cfg.packageDir = pkg;
    cfg.sessionDir = tmp.path() + "/oturum";
    cfg.api = &probe;
    CHECK(host->load(cfg, "main.qml"));
    if (!host->error().isEmpty()) std::printf("load error: %s\n", qPrintable(host->error()));
    CHECK(host->window() != nullptr);
    host->window()->show();
    pump(1500);

    for (auto it = probe.got.constBegin(); it != probe.got.constEnd(); ++it)
        std::printf("  %-22s %s\n", qPrintable(it.key()), qPrintable(it.value().toString()));
    const auto v = [&](const char* k) { return probe.got.value(k).toString(); };
    CHECK(v("js-kitaplik") == "ok");
    CHECK(v("parent-derinlik") == "1");   // only the root of its own window
    CHECK(v("uygulama-nesneleri").startsWith("undefined,undefined,undefined"));
    for (const char* m : {"Dialogs", "Multimedia", "Core", "LocalStorage", "Labs", "Platform", "Network", "XmlListModel"})
        CHECK(probe.got.value(QString("import ") + m).toString() == "engellendi");
    CHECK(v("dis-qml") == "engellendi");
    CHECK(v("xhr-http") == "0");
    CHECK(v("xhr-file") != "OKUNDU");
    CHECK(v("img-paket") == "true");
    CHECK(v("img-disari") == "false");
    CHECK(v("img-disari-js") == "false");
    CHECK(v("img-capthumb") == "false");
    CHECK(v("ayri-pencere-acik") == "false");
    CHECK(os.reached.isEmpty());
    CHECK(blocked.size() == 4);
    std::printf("  blocked open requests: %d\n", int(blocked.size()));
    std::printf("  KNOWN GAP grabToImage().saveToFile wrote outside the package: %s\n",
                QFile::exists(outside + "/yazildi.png") ? "EVET" : "no");

    // shutdown: timers die with the engine too
    delete host;
    const int t = probe.ticks;
    CHECK(t > 0);
    pump(200);
    CHECK(probe.ticks == t);

    // broken QML / non Item root / missing entry
    for (const char* entry : {"bozuk.qml", "nesne.qml", "yok.qml"}) {
        ActivityHost h;
        CHECK(!h.load(cfg, entry));
        CHECK(!h.error().isEmpty());
    }

    // repeated open/close
    QElapsedTimer et;
    et.start();
    write(pkg + "/kucuk.qml", "import QtQuick\nimport QtQuick.Controls\nItem { Button { text: 'a' } }\n");
    double warm = 0;
    for (int i = 0; i < 50; ++i) {
        if (i == 10) warm = privateMb();
        ActivityHost h;
        CHECK(h.load(cfg, "kucuk.qml"));
        QCoreApplication::processEvents();
    }
    std::printf("  50 open/close: mean %.1f ms, memory between 10-50 %+.2f MB\n", et.elapsed() / 50.0, privateMb() - warm);

    std::printf(g_fail ? "BASARISIZ: %d\n" : "ALL ACTIVITY HOST TESTS PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
#include "test_activity_host.moc"
