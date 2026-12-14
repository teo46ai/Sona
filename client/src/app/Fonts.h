#pragma once
// Central font management: fallback chain per script, a small non-embedded Noto set
// (fonts/ in the application folder) and the interface/chat font choice. Details: docs/FONT_ARCHITECTURE.md.
// No font is downloaded; no timer or thread is used.

#include <QObject>
#include <QStringList>

namespace fonts {

// Sets up the script fallbacks (once). The bundled set is registered only when needed.
void initialize();
// The glyph form of Han characters (ja / ko / zh_TW / zh_CN) is ordered by the interface language.
void setUiLanguage(const QString& code);
// Registers the bundled Noto files once; returns the registered family names.
QStringList registerBundled();
// Saved preference -> real family name. "" = Sona default, "system" = system font; default if not installed.
QString resolveFamily(const QString& preference);
QString defaultFamily();

}  // namespace fonts

// QML bridge ("typography")
class Typography : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    // List in settings; system fonts are queried only when first requested.
    Q_INVOKABLE QStringList uiFamilies() const;
    // Chat preference ("" | system | noto | mono) -> family name; "" = same as the interface.
    Q_INVOKABLE QString chatFamily(const QString& preference) const;
    // Avatar letter: first visible character (emoji/combining marks not split), uppercased per interface language.
    Q_INVOKABLE QString initial(const QString& name) const;
    Q_INVOKABLE QString fold(const QString& text) const;   // search folding (TextUtil.h)
    Q_INVOKABLE QString fileLabel(const QString& name) const;   // display only: displayFileName
    Q_INVOKABLE QString ltr(const QString& text) const;          // display only: LTR isolation
};
