// Activity package validation (untrusted input): id, path, manifest fields, limits.
#include "app/ActivityPackage.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

static int g_fail = 0;
#define CHECK(c) \
    do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace actpkg;

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    // id: "../.." from the server must not delete anything outside the cache
    CHECK(validId("xox"));
    CHECK(validId("bilgi-yarismasi"));
    CHECK(validId("a_1"));
    for (const char* bad : {"", "..", "../..", "a/b", "a\\b", "C:", "Xox", "a b", ".a"}) CHECK(!validId(bad));
    CHECK(!validId(QString(33, 'a')));

    CHECK(validVersionTag("0123456789abcdef"));
    CHECK(validVersionTag("test"));
    for (const char* bad : {"", ".", "..", "a/b", "a\\b", "v.", "a..b", ".x"}) CHECK(!validVersionTag(bad));

    CHECK(safeRel("main.qml"));
    CHECK(safeRel("ses/a.wav"));
    for (const char* bad : {"", "/etc/passwd", "../x", "a/../b", "a\\b", "C:/x", "./a", "a//b", "a/"}) CHECK(!safeRel(bad));

    // manifest fields
    Info in;
    CHECK(parseInfo({}, 4, "2.13.0", in).isEmpty());
    CHECK(in.api == 1 && in.capabilities == CapAll && !in.declaredCapabilities);
    CHECK(parseInfo({{"api", "3"}}, 4, "2.13.0", in).isEmpty() && in.api == 3);
    CHECK(parseInfo({{"sdk", "4"}}, 4, "2.13.0", in).isEmpty() && in.api == 4);
    CHECK(!parseInfo({{"api", "5"}}, 4, "2.13.0", in).isEmpty());
    CHECK(!parseInfo({{"api", "x"}}, 4, "2.13.0", in).isEmpty());
    CHECK(!parseInfo({{"api", "0"}}, 4, "2.13.0", in).isEmpty());
    CHECK(!parseInfo({{"api", "3"}, {"sdk", "4"}}, 4, "2.13.0", in).isEmpty());
    CHECK(parseInfo({{"version", "1.2.0-beta"}, {"author", "A"}, {"min_host", "2.13.0"}}, 4, "2.13.0", in).isEmpty());
    CHECK(!parseInfo({{"version", "abc"}}, 4, "2.13.0", in).isEmpty());
    CHECK(!parseInfo({{"author", QString(65, 'a')}}, 4, "2.13.0", in).isEmpty());
    CHECK(!parseInfo({{"min_host", "2.14"}}, 4, "2.13.0", in).isEmpty());
    CHECK(parseInfo({{"min_host", "2.9"}}, 4, "2.13.0", in).isEmpty());
    CHECK(parseInfo({{"capabilities", "state, events"}}, 4, "2.13.0", in).isEmpty());
    CHECK(in.declaredCapabilities && in.capabilities == (CapState | CapEvents));
    CHECK(parseInfo({{"capabilities", ""}}, 4, "2.13.0", in).isEmpty() && in.capabilities == 0);
    CHECK(!parseInfo({{"capabilities", "state, root"}}, 4, "2.13.0", in).isEmpty());
    CHECK(parseInfo({{"requires", "x"}}, 4, "2.13.0", in).isEmpty() && in.warnings.size() == 1);

    // file list limits
    CHECK(checkFiles({{"main.qml", 10}}, "main.qml").isEmpty());
    CHECK(!checkFiles({{"a.qml", 10}}, "main.qml").isEmpty());
    CHECK(!checkFiles({{"main.qml", 10}, {"Main.qml", 10}}, "main.qml").isEmpty());
    CHECK(!checkFiles({{"main.qml", kMaxFileSize + 1}}, "main.qml").isEmpty());
    for (const char* bad : {"../x", ".complete", "a/.x", "nul", "COM1.txt", "a.", "a "})
        CHECK(!checkFiles({{"main.qml", 1}, {bad, 1}}, "main.qml").isEmpty());
    {
        QVector<File> many{{"main.qml", 1}};
        for (int i = 0; i < kMaxFiles; ++i) many.push_back({QString("f%1").arg(i), 1});
        CHECK(!checkFiles(many, "main.qml").isEmpty());
        QVector<File> big{{"main.qml", 1}};
        for (int i = 0; i < 5; ++i) big.push_back({QString("f%1").arg(i), kMaxFileSize});
        CHECK(!checkFiles(big, "main.qml").isEmpty());
    }

    // readConf (existing behaviour)
    QTemporaryDir dir;
    QFile f(dir.filePath("activity.conf"));
    CHECK(f.open(QIODevice::WriteOnly));
    f.write("# yorum\nname = Ad  # satır sonu\n\n=bos\nicon=emoji:x\nname2\n");
    f.close();
    const auto conf = readConf(f.fileName());
    CHECK(conf.value("name") == "Ad" && conf.value("icon") == "emoji:x" && conf.size() == 2);
    CHECK(readConf(dir.filePath("none")).isEmpty());

    std::printf(g_fail ? "BASARISIZ: %d\n" : "ALL ACTIVITY PACKAGE TESTS PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
