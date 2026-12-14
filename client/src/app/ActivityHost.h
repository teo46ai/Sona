#pragma once
// =============================================================================
//  Separate environment the activity QML runs in: its own QQmlEngine and its own window.
//
//  Restrictions: only the package folder, session files and allowed Qt modules are loaded (URL filter);
//  network requests are refused; there is no path into the main application's object tree. When the object is destroyed
//  all QML objects, timers and JS callbacks of the activity die with the engine.
//
//  THIS IS NOT A SANDBOX: it runs in the same process with the same rights. An endless loop freezes the interface,
//  a memory explosion crashes the process; some Qt abilities such as clipboard or grabToImage().saveToFile()
//  cannot be blocked at engine level. Details: docs/PLUGIN_SDK_PLAN.md.
// =============================================================================

#include <QObject>
#include <QPointer>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlNetworkAccessManagerFactory>
#include <QQuickItem>
#include <QQuickView>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <memory>

class QQmlEngine;
class QQuickImageProvider;
class QQuickItem;
class QQuickView;
class QWindow;

class ActivityUrlGuard : public QQmlAbstractUrlInterceptor {
public:
    // readableDirs: package and session file folders. Fixed after construction (the loader thread reads it too).
    ActivityUrlGuard(const QStringList& readableDirs, const QString& qtQmlDir);
    QUrl intercept(const QUrl& url, DataType type) override;
    bool allowed(const QUrl& url) const;

private:
    static bool moduleAllowed(const QString& rel);
    QStringList dirs_;
    QString qmlDir_;
};

class ActivityDenyNetwork : public QQmlNetworkAccessManagerFactory {
public:
    QNetworkAccessManager* create(QObject* parent) override;
};

class ActivityHost : public QObject {
    Q_OBJECT
public:
    struct Config {
        QString packageDir;
        QString sessionDir;                 // downloaded activity files
        QUrl wrapper;                       // palette/background wrapper; a plain Item if empty
        QObject* api = nullptr;             // "activity"
        QObject* app = nullptr;             // "app" vekili
        std::function<void(QQmlEngine*)> prepare;   // image providers and theme
    };

    explicit ActivityHost(QObject* parent = nullptr);
    ~ActivityHost() override;

    // Loads the entry file. On failure returns false and error() gives the text to show the user.
    bool load(const Config& cfg, const QString& entry);
    QString error() const { return error_; }

    // Qt.openUrlExternally path while an activity lives: the operating system must NOT open the activity's files
    // (a .bat/.exe in the package or a download could be run).
    static const char* const kGuardedSchemes[5];

    QWindow* window() const;
    QQuickItem* item() const { return item_; }
    QQmlEngine* engine() const { return engine_.get(); }
    void hideWindow();

public slots:
    void openRequested(const QUrl& url);

signals:
    void openBlocked(const QUrl& url);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void fit();
public:
    void retranslate();   // wrapper interface in the activity engine
private:

    void guardDesktop(bool on);
    QStringList noOpen_;          // files below are not opened with the operating system
    bool guarding_ = false;
    std::unique_ptr<ActivityUrlGuard> guard_;
    ActivityDenyNetwork deny_;
    std::unique_ptr<QQmlEngine> engine_;
    QPointer<QQuickView> view_;
    QPointer<QQuickItem> item_;
    QString error_;
};
