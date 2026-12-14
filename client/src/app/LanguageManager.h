#pragma once
// Interface language (ui/language: system | tr | en | de | … | pt_BR | zh_TW). The source language is Turkish; other languages are
// loaded from embedded .qm catalogs. Only the active catalog (and Qt's qtbase catalog if present) is kept in memory.
// The language changes while running: QQmlEngine::retranslate() refreshes only qsTr bindings, no object is rebuilt.

#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QStringList>
#include <QTranslator>

class QSettings;

class LanguageManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString effective READ effective NOTIFY changed)
    Q_PROPERTY(bool rightToLeft READ rightToLeft NOTIFY changed)
public:
    explicit LanguageManager(QObject* parent = nullptr);

    static QStringList supported();   // catalog codes (tr included)
    // writes ui/language once if missing: old install (other settings exist) -> "tr", new install -> "system".
    static void migratePreference(QSettings& s);
    // System locale ("zh-Hant-TW", "pt-PT") -> supported code; empty if no match.
    static QString match(const QString& localeName);
    // Preference + system language list -> supported code ("en" if none fits).
    static QString resolve(const QString& preference, const QStringList& systemLanguages);
    static bool isRightToLeft(const QString& code);

    void apply(const QString& preference);
    void setEngine(QQmlEngine* engine) { engine_ = engine; }
    QString effective() const { return effective_; }
    bool rightToLeft() const { return isRightToLeft(effective_); }

signals:
    void changed();   // the language changed while running: texts produced in C++ must be refreshed

private:
    QTranslator translator_;
    QTranslator qtTranslator_;
    QPointer<QQmlEngine> engine_;
    QString effective_;
};
