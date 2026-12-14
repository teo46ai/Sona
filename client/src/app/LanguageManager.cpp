#include "LanguageManager.h"

#include "Fonts.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QSettings>

namespace {
// Desteklenen diller. Yeni dil: buraya kod + client/i18n/sona_<kod>.ts + CMake TS_FILES + LanguagePicker.qml.
const QStringList kSupported = {
    "tr", "en", "de", "fr", "es", "it", "pt_BR", "pt_PT", "nl", "ru", "uk", "pl", "cs", "ro", "sv", "el",
    "zh_CN", "zh_TW", "ja", "ko", "hi", "bn", "ur", "ar", "fa", "he", "id", "vi", "th", "az"};
constexpr char kSourceLanguage[] = "tr";   // kaynak dil: katalog gerekmez

QStringList systemLanguages() {
    const QString forced = qEnvironmentVariable("TELSIZ_SYSTEM_LANG");   // development/test
    return forced.isEmpty() ? QLocale::system().uiLanguages() : QStringList{forced};
}

// ComboBoxes reset the selection to 0 when the model (translated list) changes: save/restore the indexes.
void collectCombos(QObject* o, QSet<QObject*>& seen, QList<QPair<QPointer<QObject>, int>>& out) {
    if (!o || seen.contains(o)) return;
    seen.insert(o);
    if (o->inherits("QQuickComboBox")) out.push_back({o, o->property("currentIndex").toInt()});
    for (QObject* c : o->children()) collectCombos(c, seen, out);
    if (auto* item = qobject_cast<QQuickItem*>(o))
        for (QQuickItem* c : item->childItems()) collectCombos(c, seen, out);
    if (auto* win = qobject_cast<QQuickWindow*>(o)) collectCombos(win->contentItem(), seen, out);
}
}

LanguageManager::LanguageManager(QObject* parent) : QObject(parent) {}

void LanguageManager::migratePreference(QSettings& s) {
    if (s.contains(QStringLiteral("ui/language"))) return;
    s.setValue(QStringLiteral("ui/language"), s.allKeys().isEmpty() ? QStringLiteral("system") : QStringLiteral("tr"));
    s.sync();
}

QStringList LanguageManager::supported() { return kSupported; }

bool LanguageManager::isRightToLeft(const QString& code) {
    return code == "ar" || code == "fa" || code == "ur" || code == "he";
}

QString LanguageManager::match(const QString& localeName) {
    const QStringList parts = QString(localeName).replace('_', '-').section('.', 0, 0).split('-', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return {};
    QString lang = parts.first().toLower();
    if (lang == "iw") lang = "he";
    if (lang == "in") lang = "id";
    QString script, region;
    for (int i = 1; i < parts.size(); ++i) {
        if (parts[i].size() == 4 && script.isEmpty()) script = parts[i].toLower();
        else if (parts[i].size() == 2 && region.isEmpty()) region = parts[i].toUpper();
    }
    if (lang == "zh") {   // the script comes before the region
        if (script == "hant") return "zh_TW";
        if (script == "hans") return "zh_CN";
        return region == "TW" || region == "HK" || region == "MO" ? "zh_TW" : "zh_CN";
    }
    if (lang == "pt") return region.isEmpty() || region == "BR" ? "pt_BR" : "pt_PT";
    if (lang == "az" && !script.isEmpty() && script != "latn") return {};   // no Cyrillic/Arabic Azerbaijani catalog
    return kSupported.contains(lang) ? lang : QString();
}

QString LanguageManager::resolve(const QString& preference, const QStringList& languages) {
    if (kSupported.contains(preference)) return preference;
    for (const QString& l : languages) {
        const QString code = match(l);
        if (!code.isEmpty()) return code;
    }
    return QStringLiteral("en");
}

void LanguageManager::apply(const QString& preference) {
    const QString code = resolve(preference, systemLanguages());
    if (code == effective_) return;
    const bool running = !effective_.isEmpty();
    effective_ = code;
    qInfo("arayüz dili: %s", qPrintable(code));

    QList<QPair<QPointer<QObject>, int>> combos;
    if (running) {
        if (auto* e = qobject_cast<QQmlApplicationEngine*>(engine_.data())) {
            QSet<QObject*> seen;
            for (QObject* root : e->rootObjects()) collectCombos(root, seen, combos);
        }
    }

    // Number/date/size format: the system locale if it is the same language (regional formats kept).
    // The time zone is independent of language; protocol and machine values do not depend on the locale.
    const QLocale system = QLocale::system();
    QLocale::setDefault(match(system.name()) == code ? system : QLocale(code));

    QCoreApplication::removeTranslator(&qtTranslator_);
    QCoreApplication::removeTranslator(&translator_);
    if (code != QLatin1String(kSourceLanguage)) {
        if (translator_.load(QStringLiteral(":/i18n/sona_%1.qm").arg(code))) QCoreApplication::installTranslator(&translator_);
        else qWarning("dil kataloğu yüklenemedi: %s", qPrintable(code));
    }
    // Qt's own texts (a catalog is embedded only for languages Qt provides)
    if (qtTranslator_.load(QStringLiteral(":/qtbase/qtbase_%1.qm").arg(code))) QCoreApplication::installTranslator(&qtTranslator_);

    QGuiApplication::setLayoutDirection(isRightToLeft(code) ? Qt::RightToLeft : Qt::LeftToRight);
    fonts::setUiLanguage(code);

    if (!running) return;
    if (engine_) engine_->retranslate();
    for (const auto& c : combos)
        if (c.first) c.first->setProperty("currentIndex", c.second);
    emit changed();
}
