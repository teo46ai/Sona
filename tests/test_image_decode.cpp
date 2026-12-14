// Safe profile picture decoding test: pixel bomb refusal, downscaling, broken data.
// Build: cl /std:c++20 ... test_image_decode.cpp /link Qt6Gui.lib Qt6Core.lib
#include "app/ProfileImageDecode.h"

#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>

#include <cmath>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "[OK]  " : "[FAIL]", what);
    if (!ok) ++failures;
}

static QByteArray makePng(int w, int h) {
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(QColor(30, 90, 160));
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

int main() {
    const QByteArray png = makePng(3000, 2000);   // 6 MP; to be refused in the pixel limit test

    {
        const QImage img = profileimg::decode(png, 1024);
        check(!img.isNull() && img.width() <= 1024 && img.height() <= 1024,
              "3000x2000 -> scaled down to at most 1024");
        const double aspect = double(img.width()) / double(img.height());
        check(std::abs(aspect - 1.5) < 0.02, "Aspect ratio kept when scaling down");
    }

    {
        const QImage img = profileimg::decode(png, 2048);
        check(!img.isNull() && img.width() == 2048 && img.height() == 1365,
              "Default 2048 limit: 2048x1365");
    }

    {
        const QImage img = profileimg::decode(png, 2048, 1000);   // 6 MP > 1000 pixel limit
        check(img.isNull(), "Pixel bomb (6 MP > maxPixels) rejected");
    }

    {
        const QImage img = profileimg::decode(QByteArray("bu-png-degil"));
        check(img.isNull(), "Bozuk veri reddediliyor (null)");
        check(profileimg::decode(QByteArray()).isNull(), "Empty data rejected");
    }

    {
        QTemporaryDir dir;
        const QString path = dir.filePath("avatar.png");
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(png);
        f.close();
        const QImage img = profileimg::decodeFile(path, 512);
        check(!img.isNull() && img.width() <= 512 && img.height() <= 512, "The 512 limit also applies to decoding from a file");
        check(profileimg::decodeFile(dir.filePath("yok.png")).isNull(), "A missing file returns null");
    }

    {
        // Extreme aspect (100000x1): downscaling must not produce zero size/overflow.
        const QByteArray wide = makePng(100000, 1);
        const QImage img = profileimg::decode(wide);
        check(!img.isNull() && img.width() >= 1 && img.height() >= 1,
              "A very wide image (100000x1) stays at a valid size");
        const QImage tiny = profileimg::decode(makePng(1, 1));
        check(!tiny.isNull() && tiny.width() == 1 && tiny.height() == 1, "A 1x1 image is not damaged");
    }

    std::printf(failures ? "TEST FAILED\n" : "TEST PASSED\n");
    return failures ? 1 : 0;
}
