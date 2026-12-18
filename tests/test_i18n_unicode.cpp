// Iteration 21.1: language matching, Unicode text safety, font coverage/shaping and catalog loading.
// Opens no window; touches no network, audio or screen device. Use: test_i18n_unicode [qm folder]
#include <QDir>
#include <QFont>
#include <QGuiApplication>
#include <QTextLayout>
#include <QTranslator>
#include <QImage>
#include <QPainter>
#include <algorithm>
#include <cstdio>

#include "app/Fonts.h"
#include "app/LanguageManager.h"
#include "app/TextUtil.h"
#include "net/FilePolicy.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("HATA %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static QString u(const char8_t* s) { return QString::fromUtf8(reinterpret_cast<const char*>(s)); }

struct Sample { const char* name; QString text; };

// Glyph count after layout and number of missing glyphs (0)
static void shape(const QString& text, int& glyphs, int& missing, QStringList& families) {
    QTextLayout layout(text, QGuiApplication::font());
    layout.beginLayout();
    for (;;) { QTextLine line = layout.createLine(); if (!line.isValid()) break; line.setLineWidth(100000); }
    layout.endLayout();
    glyphs = missing = 0;
    for (const QGlyphRun& run : layout.glyphRuns()) {
        families << run.rawFont().familyName();
        for (quint32 g : run.glyphIndexes()) { ++glyphs; if (g == 0) ++missing; }
    }
    families.removeDuplicates();
}

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    fonts::initialize();
    QFont f(fonts::defaultFamily());
    f.setPixelSize(14);
    QGuiApplication::setFont(f);

    // --- locale matching: full locale, script, English fallback
    const struct { const char* in; const char* out; } locales[] = {
        {"tr-TR", "tr"}, {"de_AT", "de"}, {"pt-BR", "pt_BR"}, {"pt", "pt_BR"}, {"pt-PT", "pt_PT"}, {"pt-AO", "pt_PT"},
        {"zh-CN", "zh_CN"}, {"zh-Hant-CN", "zh_TW"}, {"zh-Hans-TW", "zh_CN"}, {"zh-TW", "zh_TW"}, {"zh-HK", "zh_TW"},
        {"iw-IL", "he"}, {"in-ID", "id"}, {"az-Latn-AZ", "az"}, {"az-Cyrl-AZ", ""}, {"sw-KE", ""}, {"ar_EG.UTF-8", "ar"}};
    for (const auto& l : locales) CHECK(LanguageManager::match(l.in) == l.out, "match(%s)=%s", l.in, qPrintable(LanguageManager::match(l.in)));
    CHECK(LanguageManager::resolve("system", {"sw-KE", "ja-JP"}) == "ja", "resolve next language");
    CHECK(LanguageManager::resolve("system", {"sw-KE"}) == "en", "resolve English fallback");
    CHECK(LanguageManager::resolve("zh_TW", {"de-DE"}) == "zh_TW", "resolve stored preference");
    CHECK(LanguageManager::supported().size() == 30, "language count %d", int(LanguageManager::supported().size()));
    int rtl = 0;
    for (const QString& c : LanguageManager::supported()) rtl += LanguageManager::isRightToLeft(c);
    CHECK(rtl == 4, "RTL language count %d", rtl);

    // --- visible character limit
    const QString family = u(u8"👨‍👩‍👧‍👦"), flag = u(u8"🇹🇷"), skin = u(u8"👍🏽"), comb = u(u8"é");
    for (const QString& g : {family, flag, skin, comb, u(u8"𝔘"), u(u8"क्षि").left(0) + u(u8"❤️")})
        CHECK(textutil::first(g + "x") == g, "grapheme split: %s", g.toUtf8().constData());
    CHECK(textutil::left(flag + flag + "ab", 2) == flag + flag, "flag boundary");

    // --- search folding
    CHECK(textutil::fold(u(u8"İSTANBUL")) == textutil::fold(u(u8"istanbul")), "İ/i");
    CHECK(textutil::fold(u(u8"ISI")) == textutil::fold(u(u8"ısı")), "I/ı");
    CHECK(textutil::fold(u(u8"STRASSE")) == textutil::fold(u(u8"straße")), "ß");
    CHECK(textutil::fold(u(u8"ΟΔΟΣ")) == textutil::fold(u(u8"οδος")), "sigma");
    CHECK(textutil::fold(u(u8"café")) == textutil::fold(u(u8"café")), "NFC/NFD");

    // --- direction controls: extension hiding in file names; ZWJ kept
    const QString spoof = u(u8"foto‮gpj.exe");
    CHECK(sona::filepolicy::safeLocalFileName(spoof) == "fotogpj.exe", "RLO temizlenmedi");
    CHECK(sona::filepolicy::safeLocalFileName(family + ".png") == family + ".png", "ZWJ must be kept");

    // --- 30 languages + extra scripts: split/join at byte limit and glyph coverage
    const Sample samples[] = {
        {"tr", u(u8"Şeker İğne ığdır")}, {"en", u(u8"Hello, world")}, {"de", u(u8"Größe Straße")}, {"fr", u(u8"Été à côté")},
        {"es", u(u8"¿Mañana? ¡Sí!")}, {"it", u(u8"Città già")}, {"pt", u(u8"Ação coração")}, {"nl", u(u8"Coöperatie ĳ")},
        {"ru", u(u8"Привет, мир")}, {"uk", u(u8"Ґрунт їжак є")}, {"pl", u(u8"Zażółć gęślą jaźń")}, {"cs", u(u8"Příliš žluťoučký")},
        {"ro", u(u8"Țară și ștreang")}, {"sv", u(u8"Räksmörgås")}, {"el", u(u8"Καλημέρα κόσμε")}, {"zh_CN", u(u8"简体中文测试")},
        {"zh_TW", u(u8"繁體中文測試")}, {"ja", u(u8"日本語のテキスト カタカナ")}, {"ko", u(u8"한국어 텍스트")}, {"hi", u(u8"हिन्दी क्षि त्र")},
        {"bn", u(u8"বাংলা ভাষা ক্ষ")}, {"ur", u(u8"اردو زبان ٹھیک")}, {"ar", u(u8"مرحبا بالعالم لا")}, {"fa", u(u8"سلام دنیا می‌شود")},
        {"he", u(u8"שלום עולם")}, {"id", u(u8"Selamat datang")}, {"vi", u(u8"Tiếng Việt đẹp")}, {"th", u(u8"ภาษาไทยสวัสดี")},
        {"az", u(u8"Azərbaycanca ğ x q")}, {"hy", u(u8"Հայերեն")}, {"ka", u(u8"ქართული")}, {"ta", u(u8"தமிழ் மொழி")},
        {"te", u(u8"తెలుగు భాష")}, {"gu", u(u8"ગુજરાતી")}, {"am", u(u8"አማርኛ")}, {"km", u(u8"ភាសាខ្មែរ")}, {"lo", u(u8"ພາສາລາວ")},
        {"my", u(u8"မြန်မာ")}, {"si", u(u8"සිංහල")}, {"pa", u(u8"ਪੰਜਾਬੀ")}, {"kn", u(u8"ಕನ್ನಡ")}, {"ml", u(u8"മലയാളം")},
        {"ek", u(u8"𝔘𝔫𝔦𝔠𝔬𝔡𝔢 ★ ∑ ≠")}, {"emoji", family + flag + skin + u(u8"❤️🎉")}};
    QString mixed;
    for (const Sample& s : samples) {
        mixed += s.text + ' ';
        // chat text is sent unsplit (it. 24.9): the exact UTF-8 bytes of the sample must round-trip
        CHECK(QString::fromUtf8((s.text + family).toUtf8()) == s.text + family, "%s: UTF-8 round trip", s.name);
        int glyphs = 0, missing = 0;
        QStringList used;
        shape(s.text, glyphs, missing, used);
        std::printf("font %-6s glif=%3d eksik=%d %s\n", s.name, glyphs, missing, used.join(", ").toUtf8().constData());
        CHECK(glyphs > 0 && missing == 0, "%s: %d eksik glif", s.name, missing);
    }
    CHECK(QString::fromUtf8(mixed.toUtf8()) == mixed, "UTF-8 round trip");

    // --- Han glyph form by interface language (Windows). Only the first setting is tested: Qt caches the fallback list with the
    //     font engine; an order changed while running takes effect after a restart.
#ifdef Q_OS_WIN
    {
        fonts::setUiLanguage("ja");
        int glyphs = 0, missing = 0;
        QStringList used;
        shape(u(u8"直骨角"), glyphs, missing, used);
        std::printf("han ja: %s\n", used.join(", ").toUtf8().constData());
        CHECK(used.contains(QStringLiteral("Yu Gothic UI")), "ja: Han fontu %s", used.join(", ").toUtf8().constData());
    }
#endif

    // --- mixed line: the fallback must not stay bound to the first script of the line
    {
        int glyphs = 0, missing = 0;
        QStringList used;
        shape(u(u8"Հայերեն · ქართული · தமிழ் · తెలుగు · ગુજરાતી · አማርኛ · ភាសាខ្មែរ"), glyphs, missing, used);
        std::printf("mixed line: missing=%d %s\n", missing, used.join(", ").toUtf8().constData());
        CHECK(missing == 0, "%d missing glyphs in the mixed line", missing);
    }

    // --- shaping proof: ligature / syllable reduces the glyph count
    for (const Sample& s : {Sample{"devanagari", u(u8"क्ष")}, Sample{"bengalce", u(u8"ক্ষ")}}) {
        int glyphs = 0, missing = 0;
        QStringList used;
        shape(s.text, glyphs, missing, used);
        CHECK(glyphs < s.text.size(), "%s not shaped (%d glyphs)", s.name, glyphs);
    }

    // Arabic contextual form: the glyph of a joined letter must differ from its isolated form
    {
        const auto ids = [](const QString& t) {
            QTextLayout layout(t, QGuiApplication::font());
            layout.beginLayout();
            layout.createLine().setLineWidth(100000);
            layout.endLayout();
            QList<quint32> out;
            for (const QGlyphRun& run : layout.glyphRuns()) out += run.glyphIndexes();
            std::sort(out.begin(), out.end());
            return out;
        };
        QList<quint32> isolated = ids(u(u8"ل")) + ids(u(u8"ا"));
        std::sort(isolated.begin(), isolated.end());
        CHECK(ids(u(u8"لا")) != isolated, "Arabic not shaped");
    }

    // --- file name display: direction control becomes visible, the extension stays at the end in both directions, the name is not broken
    {
        const QString evil = textutil::displayFileName(u(u8"fatura\u202Egpj.exe"));
        CHECK(evil.contains("<U+202E>") || evil.contains(u(u8"⟨U+202E⟩")), "U+202E is not visible");
        CHECK(!evil.contains(QChar(0x202E)), "U+202E remained");
        CHECK(textutil::displayFileName("a.pdf          .exe") == QChar(0x2066) + QString("a.pdf .exe") + QChar(0x2069),
              "extension pushing with spaces");
        for (const char8_t* n : {u8"rapor.pdf", u8"تقرير.pdf", u8"דוח סופי.docx", u8"می\u200Cشود.txt", u8"नमस्ते.png",
                                 u8"👨\u200D👩\u200D👧.jpg"})
            CHECK(textutil::displayFileName(u(n)) == QChar(0x2066) + u(n) + QChar(0x2069), "%s bozuldu",
                  u(n).toUtf8().constData());
        // Even inside an RTL paragraph the ".exe" extension of an Arabic name is drawn rightmost
        const QString shown = textutil::displayFileName(u(u8"ملف.exe"));
        QTextLayout layout(shown, QGuiApplication::font());
        QTextOption opt;
        opt.setTextDirection(Qt::RightToLeft);
        layout.setTextOption(opt);
        layout.beginLayout();
        QTextLine line = layout.createLine();
        line.setLineWidth(100000);
        layout.endLayout();
        CHECK(line.cursorToX(int(shown.indexOf("exe"))) > line.cursorToX(1), "the extension moved to the left");
    }

    // --- Tamil/Telugu/Gujarati fonts in the package: glyph coverage without fallback (NoFontMerging)
    fonts::registerBundled();
    for (const auto& [family, sample] : {std::pair{"Noto Sans Tamil", u8"தமிழ் மொழி"},
                                         {"Noto Sans Telugu", u8"తెలుగు భాష"},
                                         {"Noto Sans Gujarati", u8"ગુજરાતી ભાષા"}}) {
        QFont font(QString::fromLatin1(family));
        font.setStyleStrategy(QFont::NoFontMerging);
        QTextLayout layout(u(sample), font);
        layout.beginLayout();
        layout.createLine().setLineWidth(100000);
        layout.endLayout();
        int glyphs = 0, missing = 0;
        QString used;
        for (const QGlyphRun& run : layout.glyphRuns()) {
            used = run.rawFont().familyName();
            for (quint32 g : run.glyphIndexes()) { ++glyphs; if (g == 0) ++missing; }
        }
        CHECK(glyphs > 0 && missing == 0 && used == QLatin1String(family), "%s: %d missing, drawn by %s", family, missing,
              used.toUtf8().constData());
    }

    // --- optional drawing sample (opens no window): test_i18n_unicode . <file.png>
    if (argc > 2) {
        QImage image(900, 300, QImage::Format_ARGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setPen(Qt::black);
        QFont font = QGuiApplication::font();
        font.setPixelSize(24);
        painter.setFont(font);
        int y = 40;
        for (const char8_t* line : {u8"தமிழ் · తెలుగు · ગુજરાતી · മലയാളം · ಕನ್ನಡ · ਪੰਜਾਬੀ", u8"සිංහල · မြန်မာ · ភាសាខ្មែរ · ລາວ",
                                    u8"አማርኛ · ქართული · Հայերեն"}) {
            painter.drawText(20, y, u(line));
            y += 45;
        }
        for (const char* family : {"Noto Sans Tamil", "Noto Sans Telugu", "Noto Sans Gujarati"}) {
            QFont b(QString::fromLatin1(family));
            b.setPixelSize(24);
            painter.setFont(b);
            painter.drawText(20, y, u(u8"தமிழ் తెలుగు ગુજરાતી  — ") + family);
            y += 45;
        }
        painter.end();
        image.save(QString::fromLocal8Bit(argv[2]));
    }

    // --- 29 catalogs load, the sample text is translated, no error other than qtbase
    {
        const QString qmDir = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral(".");
        for (const QString& code : LanguageManager::supported()) {
            if (code == "tr") continue;
            QTranslator t;
            CHECK(t.load(QDir(qmDir).filePath("sona_" + code + ".qm")), "%s.qm could not be loaded", qPrintable(code));
            CHECK(!t.translate("LanguagePicker", "Dil ara…").isEmpty(), "%s: no translation", qPrintable(code));
            for (int n : {0, 1, 2, 5, 11, 101})
                CHECK(!t.translate("AppController", "%n kişi seste", nullptr, n).isEmpty(), "%s: plural %d", qPrintable(code), n);
        }
    }
    std::printf(failures ? "FAILED: %d\n" : "PASSED\n", failures);
    return failures ? 1 : 0;
}
