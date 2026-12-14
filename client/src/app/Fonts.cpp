#include "Fonts.h"

#include "TextUtil.h"

#include <QChar>
#include <QLocale>
#include <QCoreApplication>
#include <QDir>
#include <QFontDatabase>
#include <QGuiApplication>

namespace fonts {
namespace {

QString systemDefault;   // family before the QApplication font is changed

struct ScriptFamilies { QChar::Script script; const char* windows; const char* linux_; const char* bundled; };
// Order: the operating system font, then the bundled Noto (only if registered).
constexpr ScriptFamilies kScripts[] = {
    {QChar::Script_Latin, "Segoe UI", "Noto Sans", "Noto Sans"},
    {QChar::Script_Cyrillic, "Segoe UI", "Noto Sans", "Noto Sans"},
    {QChar::Script_Greek, "Segoe UI", "Noto Sans", "Noto Sans"},
    {QChar::Script_Arabic, "Segoe UI", "Noto Sans Arabic", "Noto Sans Arabic"},
    {QChar::Script_Hebrew, "Segoe UI", "Noto Sans Hebrew", "Noto Sans Hebrew"},
    {QChar::Script_Armenian, "Segoe UI", "Noto Sans Armenian", nullptr},
    {QChar::Script_Georgian, "Segoe UI", "Noto Sans Georgian", nullptr},
    {QChar::Script_Devanagari, "Nirmala UI", "Noto Sans Devanagari", "Noto Sans Devanagari"},
    {QChar::Script_Bengali, "Nirmala UI", "Noto Sans Bengali", "Noto Sans Bengali"},
    {QChar::Script_Tamil, "Nirmala UI", "Noto Sans Tamil", "Noto Sans Tamil"},
    {QChar::Script_Telugu, "Nirmala UI", "Noto Sans Telugu", "Noto Sans Telugu"},
    {QChar::Script_Gujarati, "Nirmala UI", "Noto Sans Gujarati", "Noto Sans Gujarati"},
    {QChar::Script_Gurmukhi, "Nirmala UI", "Noto Sans Gurmukhi", nullptr},
    {QChar::Script_Kannada, "Nirmala UI", "Noto Sans Kannada", nullptr},
    {QChar::Script_Malayalam, "Nirmala UI", "Noto Sans Malayalam", nullptr},
    {QChar::Script_Oriya, "Nirmala UI", "Noto Sans Oriya", nullptr},
    {QChar::Script_Sinhala, "Nirmala UI", "Noto Sans Sinhala", nullptr},
    {QChar::Script_Thai, "Leelawadee UI", "Noto Sans Thai", "Noto Sans Thai"},
    {QChar::Script_Lao, "Leelawadee UI", "Noto Sans Lao", nullptr},
    {QChar::Script_Khmer, "Leelawadee UI", "Noto Sans Khmer", nullptr},
    {QChar::Script_Myanmar, "Myanmar Text", "Noto Sans Myanmar", nullptr},
    {QChar::Script_Ethiopic, "Ebrima", "Noto Sans Ethiopic", nullptr},
    {QChar::Script_Hiragana, "Yu Gothic UI", "Noto Sans CJK JP", nullptr},
    {QChar::Script_Katakana, "Yu Gothic UI", "Noto Sans CJK JP", nullptr},
    {QChar::Script_Hangul, "Malgun Gothic", "Noto Sans CJK KR", nullptr},
    {QChar::Script_Bopomofo, "Microsoft JhengHei UI", "Noto Sans CJK TC", nullptr},
};

const char* systemName(const ScriptFamilies& s) {
#ifdef Q_OS_WIN
    return s.windows;
#else
    return s.linux_;
#endif
}

void setFallbacks(QChar::Script script, const QStringList& families) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QFontDatabase::setApplicationFallbackFontFamilies(script, families);
#else
    Q_UNUSED(script) Q_UNUSED(families)   // old Qt: the operating system's own fallback chain
#endif
}

void applyScripts(const QStringList& bundled) {
    for (const ScriptFamilies& s : kScripts) {
        QStringList f{QString::fromLatin1(systemName(s))};
        if (s.bundled && bundled.contains(QLatin1String(s.bundled))) f << QString::fromLatin1(s.bundled);
        f.removeDuplicates();
        setFallbacks(s.script, f);
    }
}

}  // namespace

QStringList registerBundled() {
    static QStringList families;
    static bool done = false;
    if (done) return families;
    done = true;
    const QDir dir(QCoreApplication::applicationDirPath() + QStringLiteral("/fonts"));
    for (const QString& file : dir.entryList({QStringLiteral("*.ttf"), QStringLiteral("*.otf")}, QDir::Files)) {
        const int id = QFontDatabase::addApplicationFont(dir.filePath(file));
        if (id < 0) { qWarning("font yüklenemedi: %s", qPrintable(file)); continue; }
        families << QFontDatabase::applicationFontFamilies(id);
    }
    families.removeDuplicates();
    applyScripts(families);
    return families;
}

void initialize() {
    systemDefault = QGuiApplication::font().family();
    bool missing = false;
#ifdef Q_OS_WIN
    for (const char* name : {"Segoe UI", "Nirmala UI", "Leelawadee UI"})
        missing = missing || !QFontDatabase::hasFamily(QString::fromLatin1(name));
#else
    missing = true;   // script coverage varies across Linux distributions
#endif
    applyScripts({});
    if (missing) registerBundled();
}

void setUiLanguage(const QString& code) {
#ifdef Q_OS_WIN
    const QString sc = "Microsoft YaHei UI", tc = "Microsoft JhengHei UI", jp = "Yu Gothic UI", kr = "Malgun Gothic";
#else
    const QString sc = "Noto Sans CJK SC", tc = "Noto Sans CJK TC", jp = "Noto Sans CJK JP", kr = "Noto Sans CJK KR";
#endif
    QStringList han{sc, tc, jp, kr};
    if (code == "zh_TW") han = {tc, sc, jp, kr};
    else if (code == "ja") han = {jp, sc, tc, kr};
    else if (code == "ko") han = {kr, sc, tc, jp};
    setFallbacks(QChar::Script_Han, han);
}

QString defaultFamily() {
#ifdef Q_OS_WIN
    return QStringLiteral("Segoe UI");
#else
    return systemDefault.isEmpty() ? QGuiApplication::font().family() : systemDefault;
#endif
}

QString resolveFamily(const QString& preference) {
    if (preference.isEmpty()) return defaultFamily();
    if (preference == QLatin1String("system"))
        return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    if (preference == QLatin1String("Noto Sans")) registerBundled();
    return QFontDatabase::hasFamily(preference) ? preference : defaultFamily();
}

}  // namespace fonts

QString Typography::initial(const QString& name) const { return QLocale().toUpper(textutil::first(name)); }
QString Typography::fold(const QString& text) const { return textutil::fold(text); }
QString Typography::fileLabel(const QString& name) const { return textutil::displayFileName(name); }
QString Typography::ltr(const QString& text) const { return textutil::isolateLtr(text); }

QStringList Typography::uiFamilies() const {
    fonts::registerBundled();
    QStringList out;
    for (const char* name : {"Noto Sans", "Segoe UI Variable Text", "Arial", "Calibri", "Verdana", "Tahoma",
                             "DejaVu Sans", "Liberation Sans", "Ubuntu", "Cantarell"})
        if (QFontDatabase::hasFamily(QString::fromLatin1(name))) out << QString::fromLatin1(name);
    return out;
}

QString Typography::chatFamily(const QString& preference) const {
    if (preference == QLatin1String("system")) return fonts::resolveFamily(QStringLiteral("system"));
    if (preference == QLatin1String("noto")) return fonts::resolveFamily(QStringLiteral("Noto Sans"));
    if (preference == QLatin1String("mono")) return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    return {};
}
