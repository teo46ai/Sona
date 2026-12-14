#pragma once
// Sole owner of the update state (QML: "updates"). Network asynchronous; digest/archive work on a pool thread.
// The trust root is compiled in; without a key or repository no network request is made (fail closed).

#include "ReleaseProvider.h"
#include "update/Manifest.h"
#include "update/UpdatePolicy.h"

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <atomic>
#include <functional>
#include <memory>

class Settings;

class UpdateManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(int state READ state NOTIFY changed)
    Q_PROPERTY(bool configured READ configured CONSTANT)
    Q_PROPERTY(bool canInstall READ canInstall NOTIFY changed)
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(double lastCheck READ lastCheck NOTIFY changed)   // ms; 0: never
    Q_PROPERTY(QString newVersion READ newVersion NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(double packageSize READ packageSize NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)        // e.g. a rolled back update
    Q_PROPERTY(QUrl pageUrl READ pageUrl NOTIFY changed)

public:
    enum State { Unconfigured, Idle, Checking, UpToDate, Available, Downloading, Verifying, Ready, Installing, Error };
    Q_ENUM(State)

    UpdateManager(Settings* settings, QObject* parent = nullptr);
    ~UpdateManager() override;

    // Starts the timer (called after the window opens; does not block startup).
    void start();
    void reportRolledBack(quint64 sequence);
    void setBusyProvider(std::function<QStringList()> f) { busy_ = std::move(f); }

    Q_INVOKABLE void checkNow();
    Q_INVOKABLE void download();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void dismiss();                          // "Later"
    Q_INVOKABLE QStringList busyReasons() const { return busy_ ? busy_() : QStringList(); }
    Q_INVOKABLE void installAndRestart();                // user confirmation is taken in QML
    Q_INVOKABLE QString sizeText(double bytes) const;
    Q_INVOKABLE QString timeText(double ms) const;

    int state() const { return state_; }
    bool configured() const { return provider_ != nullptr; }
    bool canInstall() const { return canInstall_; }
    QString currentVersion() const;
    double lastCheck() const;
    QString newVersion() const { return hasOffer() ? QString::fromStdString(offer_.version) : QString(); }
    QString notes() const;
    double packageSize() const { return hasOffer() ? double(offer_.packageSize) : 0; }
    double progress() const { return progress_; }
    QString errorText() const { return error_; }
    QString notice() const { return notice_; }
    QUrl pageUrl() const { return page_; }

signals:
    void changed();
    void progressChanged();
    void updateOffered(const QString& version);   // once per session for a version
    void quitRequested();                         // the updater was started; exit the normal way

private:
    bool hasOffer() const { return state_ >= Available && state_ != Error && offer_.sequence != 0; }
    void setState(State s, const QString& error = {});
    void schedule(int seconds);
    void check(bool manual);
    void handle(const sona::update::FetchResult& r, bool manual);
    void verifyPackage(bool downloaded);
    void detectInstall();
    QString stagingDir() const;
    sona::update::Context context(bool manual) const;

    Settings* settings_;
    std::unique_ptr<sona::update::ReleaseProvider> provider_;
    std::vector<sona::update::TrustedKey> keys_;
    std::function<QStringList()> busy_;
    QTimer timer_;
    State state_ = Unconfigured;
    bool canInstall_ = false;
    sona::update::Manifest offer_;
    QByteArray rawManifest_, rawSignature_;
    QUrl packageUrl_, page_;
    QString error_, notice_, offeredVersion_;
    double progress_ = 0;
    int failures_ = 0;
    std::shared_ptr<std::atomic_bool> cancel_;
};
