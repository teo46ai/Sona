#pragma once

#include <QObject>
#include <QString>
#include <memory>

class QLocalServer;
class QLockFile;
class QLocalSocket;

// Only one Sona copy runs on a computer (per user + settings folder).
// 16.2: on a normal start the new copy does NOT close the running one: it says "activate" (raise the window)
// and exits at once. The primary is chosen with QLockFile (the lock of a crashed copy is stale).
// The old "quit" command (takeOver) is kept for an explicitly authorized restart/update.
// 16.3: with an old lock-less version (≤16.1) running, a normal start does not close it either (activateLegacy).
class SingleInstance : public QObject {
    Q_OBJECT
public:
    explicit SingleInstance(QObject* parent = nullptr);
    ~SingleInstance() override;

    // Tries to become primary. true: this copy should keep running (it started listening).
    // false: another copy is running, the activation request was sent to it (or it does not answer): this process must exit.
    // Call after QApplication is created, BEFORE heavy components (QML, audio, network).
    // openPath: a connection file to hand over to the running copy instead of only raising its window.
    bool claimOrActivate(const QString& openPath = {});

    // Old behaviour: tells the running copy to "quit", waits for it (forces if needed) and takes its place.
    // NOT used on a normal start; only for an explicitly authorized restart/update.
    void takeOver();

signals:
    void quitRequested();       // explicit restart: this copy must close
    void openRequested(const QString& path);
    void activateRequested();   // second start: show/raise the window

private:
    static bool waitForProcessExit(qint64 pid, int timeoutMs);
    // When an old lock-less version (≤16.1) is primary: tries to raise its window without closing it (Win32),
    // informs if hidden. true: the window was raised.
    bool activateLegacy(QLocalSocket& s);
    void listen();
    void onNewConnection();

    QString name_;
    QString lockPath_;
    std::unique_ptr<QLockFile> lock_;
    QLocalServer* server_ = nullptr;
};
