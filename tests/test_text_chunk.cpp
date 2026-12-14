// Chat text splitting test: UTF-8 byte limit, UTF-16 unit limit, code point integrity.
// Build: cl /std:c++20 ... test_text_chunk.cpp /link Qt6Core.lib
#include "app/TextChunk.h"
#include "Protocol.h"

#include <QString>

#include <chrono>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "[OK]  " : "[FAIL]", what);
    if (!ok) ++failures;
}

static bool noReplacementChar(const QString& s) { return !s.contains(QChar(0xFFFD)); }

int main() {
    const char32_t cp = 0x1F600;   // 😀
    const int kMaxBytes = 4000;   // proto::kMaxChatLength

    {
        QString a;
        a.fill(QLatin1Char('a'), 10000);
        const QStringList parts = chunkUtf8(a, kMaxBytes);
        bool ok = !parts.isEmpty() && parts.join(QString()) == a;
        for (const QString& p : parts) ok &= p.toUtf8().size() <= kMaxBytes && !p.isEmpty();
        check(ok, "ASCII 10000: chunks <=4000 bytes, joined identical");
        bool unitsOk = true;
        for (const QString& p : parts) unitsOk &= p.size() <= 1500;
        check(unitsOk, "ASCII 10000: chunks <=1500 UTF-16 units");
    }

    {
        // CJK: 3 bytes per character; 2000 characters = 6000 bytes. Used to be split at 1500 UTF-16
        // and cut to 4000 bytes in ControlClient -> data loss.
        QString cjk;
        for (int i = 0; i < 2000; ++i) cjk += QChar(0x4E00 + (i % 100));
        const QStringList parts = chunkUtf8(cjk, kMaxBytes);
        bool ok = !parts.isEmpty() && parts.join(QString()) == cjk;
        for (const QString& p : parts) ok &= p.toUtf8().size() <= kMaxBytes && noReplacementChar(p) && !p.isEmpty();
        check(ok, "CJK 2000: no data loss, every chunk <=4000 bytes, valid UTF-8");
    }

    {
        // Emoji: 4 bytes / 2 UTF-16 units. A surrogate pair must never be split.
        QString emoji;
        const QString one = QString::fromUcs4(&cp, 1);
        for (int i = 0; i < 3000; ++i) emoji += one;
        const QStringList parts = chunkUtf8(emoji, kMaxBytes);
        bool ok = !parts.isEmpty() && parts.join(QString()) == emoji;
        for (const QString& p : parts) {
            ok &= p.toUtf8().size() <= kMaxBytes && noReplacementChar(p) && p.size() % 2 == 0;
        }
        check(ok, "Emoji 3000: surrogate pair not split, joined identical");
    }

    {
        QString a;
        a.fill(QLatin1Char('x'), kMaxBytes);   // exact limit; unit limit free
        const QStringList parts = chunkUtf8(a, kMaxBytes, 100000);
        check(parts.size() == 1 && parts.first() == a, "Exactly 4000 bytes (no unit limit) is one chunk");
    }

    {
        // Limit smaller than one code point: a code point must never be split in the middle.
        QString emoji;
        const QString one = QString::fromUcs4(&cp, 1);
        for (int i = 0; i < 10; ++i) emoji += one;
        const QStringList byBytes = chunkUtf8(emoji, 1);
        bool ok = byBytes.join(QString()) == emoji && byBytes.size() == 10;
        for (const QString& p : byBytes) ok &= noReplacementChar(p) && p.size() == 2;
        check(ok, "maxBytes=1: every emoji its own chunk, surrogate not split");

        const QStringList byUnits = chunkUtf8(emoji, kMaxBytes, 1);
        ok = byUnits.join(QString()) == emoji && byUnits.size() == 10;
        for (const QString& p : byUnits) ok &= noReplacementChar(p) && p.size() == 2;
        check(ok, "maxUnits=1: every emoji its own chunk, surrogate not split");
    }

    {
        check(chunkUtf8(QString(), kMaxBytes).isEmpty(), "Empty text returns an empty list");

        // Mixed text, small arbitrary limit: joining must give it back intact.
        QString mixed;
        for (int i = 0; i < 200; ++i) {
            mixed += QLatin1Char('a' + (i % 26));
            mixed += QChar(0x4E00 + (i % 50));
            mixed += QString::fromUcs4(&cp, 1);
        }
        const QStringList parts = chunkUtf8(mixed, 7);
        bool ok = parts.join(QString()) == mixed;
        for (const QString& p : parts) ok &= !p.isEmpty() && noReplacementChar(p);
        check(ok, "Mixed text + 7 byte limit: lossless, valid UTF-8");
    }

    {
        // The protocol byte limit must never be exceeded (without relying on ControlClient cutting).
        QString mixed;
        for (int i = 0; i < 3000; ++i) {
            mixed += QLatin1Char('a' + (i % 26));
            mixed += QChar(0x4E00 + (i % 50));
            mixed += QString::fromUcs4(&cp, 1);
        }
        const QStringList parts = chunkUtf8(mixed, int(proto::kMaxChatLength));
        bool ok = parts.join(QString()) == mixed && !parts.isEmpty();
        for (const QString& p : parts) ok &= p.toUtf8().size() <= int(proto::kMaxChatLength) && !p.isEmpty();
        check(ok, "Mixed text: every chunk <= kMaxChatLength bytes, joined identical");
    }

    {
        // Complexity: must be linear; 1M ASCII must finish in acceptable time.
        QString big;
        big.fill(QLatin1Char('b'), 1'000'000);
        const auto t0 = std::chrono::steady_clock::now();
        const QStringList parts = chunkUtf8(big, kMaxBytes);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();
        const int expected = (1'000'000 + 1499) / 1500;   // 1500 unit limit
        check(parts.size() == expected && parts.join(QString()) == big && ms < 3000,
              "1M ASCII: linear time (<3 s), chunk count correct");
        std::printf("      time: %lld ms, chunks: %d\n", static_cast<long long>(ms), int(parts.size()));
    }

    std::printf(failures ? "TEST FAILED\n" : "TEST PASSED\n");
    return failures ? 1 : 0;
}
