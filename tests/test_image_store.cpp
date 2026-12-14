// Profile picture memory store test: record/byte upper limit and oldest eviction.
// Build: cl /std:c++20 ... test_image_store.cpp /link Qt6Quick.lib Qt6Gui.lib Qt6Core.lib
#include "app/ImageProviders.h"

#include <QImage>

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "[OK]  " : "[FAIL]", what);
    if (!ok) ++failures;
}

int main() {
    {
        ProfileImageStore store;
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(Qt::black);
        for (int i = 0; i < 1100; ++i) store.put(QStringLiteral("k%1").arg(i), img);
        check(store.count() <= 1024, "Entry count at the upper limit (<=1024)");
        check(!store.contains(QStringLiteral("k0")), "Oldest entry evicted");
        check(store.contains(QStringLiteral("k1099")), "Newest entry kept");

        const int before = store.count();
        store.put(QStringLiteral("k1099"), img);   // updating the same key
        check(store.count() == before, "The same key does not grow the entry count");
    }

    {
        ProfileImageStore big;
        QImage img(512, 512, QImage::Format_RGB32);   // logical 1 MB
        img.fill(Qt::blue);
        for (int i = 0; i < 140; ++i) big.put(QStringLiteral("b%1").arg(i), img);
        check(big.bytes() <= 128ll * 1024 * 1024, "Byte limit not exceeded (<=128 MB)");
        check(!big.contains(QStringLiteral("b0")), "Oldest entry evicted at the byte limit");
        check(big.contains(QStringLiteral("b139")), "Newest entry kept at the byte limit");
    }

    {
        // Screen/window thumbnail cache: only current sources must be kept.
        QImage a(40, 22, QImage::Format_RGB32);
        a.fill(Qt::red);
        QImage b(40, 22, QImage::Format_RGB32);
        b.fill(Qt::green);
        CaptureThumbProvider::put(QStringLiteral("dxgi:0"), a);
        CaptureThumbProvider::put(QStringLiteral("win:0x1234"), b);
        QSet<QString> keep;
        keep.insert(QStringLiteral("dxgi:0"));
        CaptureThumbProvider::retain(keep);
        QSize szA, szB;
        CaptureThumbProvider provider;
        const QImage gotA = provider.requestImage(QStringLiteral("dxgi:0"), &szA, QSize());
        const QImage gotB = provider.requestImage(QStringLiteral("win:0x1234"), &szB, QSize());
        check(gotA.width() == 40 && gotA.height() == 22, "Current preview kept");
        check(gotB.width() == 16 && gotB.height() == 9, "Old window preview evicted (placeholder)");
        CaptureThumbProvider::clear();
    }

    {
        // LRU: a read record moves to the end; eviction hits the unused one first.
        ProfileImageStore store;
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::black);
        store.put(QStringLiteral("a"), img);
        store.put(QStringLiteral("b"), img);
        store.get(QStringLiteral("a"));            // refresh a
        for (int i = 0; i < 1023; ++i) store.put(QStringLiteral("c%1").arg(i), img);   // 1025 records: 1 eviction
        check(store.count() == 1024, "LRU: entry count at the limit");
        check(store.contains(QStringLiteral("a")), "LRU: the newly read entry is kept");
        check(!store.contains(QStringLiteral("b")), "LRU: the least used entry is evicted");
    }

    {
        // F3: profile revision validation (path escape guard)
        check(ProfileImageStore::validRev(QStringLiteral("0")), "rev: single digit valid");
        check(ProfileImageStore::validRev(QStringLiteral("0123456789abcdef")), "rev: 16 digits valid");
        check(!ProfileImageStore::validRev(QStringLiteral("")), "rev: empty rejected");
        check(!ProfileImageStore::validRev(QStringLiteral("0123456789abcdef0")), "rev: 17 hane reddedilir");
        check(!ProfileImageStore::validRev(QStringLiteral("../x")), "rev: .. reddedilir");
        check(!ProfileImageStore::validRev(QStringLiteral("a/b")), "rev: / reddedilir");
        check(!ProfileImageStore::validRev(QStringLiteral("a\b")), "rev: backslash rejected");
        check(!ProfileImageStore::validRev(QStringLiteral("a:b")), "rev: : reddedilir");
        check(!ProfileImageStore::validRev(QStringLiteral("ABCDEF")), "rev: upper case rejected (the server produces lower case)");
        check(!ProfileImageStore::validRev(QStringLiteral("xyz")), "rev: hex olmayan reddedilir");
    }

    std::printf(failures ? "TEST FAILED\n" : "TEST PASSED\n");
    return failures ? 1 : 0;
}
