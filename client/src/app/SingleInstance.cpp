#include "SingleInstance.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QLockFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <cerrno>
#  include <csignal>
#  include <sys/types.h>
#  include <unistd.h>
#endif

SingleInstance::SingleInstance(QObject* parent) : QObject(parent) {
    // The name is per user and settings folder: different Windows users on one computer do not close each other
    QByteArray key = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation).toUtf8();
    key += '|' + qgetenv("USERNAME") + qgetenv("USER");
    // Isolated test/development profile (TELSIZ_PROFILE_DIR): in test mode AppConfigLocation is shared by all profiles,
    // so the profile folder is mixed into the key and lock path (one copy per profile).
    const QString profileDir = qEnvironmentVariable("TELSIZ_PROFILE_DIR");
    if (!profileDir.isEmpty()) key += '|' + profileDir.toUtf8();   // in a real profile the name stays the same as in older versions
    name_ = QStringLiteral("sona-tek-") +
            QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex().left(16));
    const QString dir = profileDir.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) : profileDir;
    QDir().mkpath(dir);
    lockPath_ = dir + QStringLiteral("/sona-instance.lock");
}

SingleInstance::~SingleInstance() {
    if (server_) server_->close();
}

bool SingleInstance::waitForProcessExit(qint64 pid, int timeoutMs) {
    if (pid <= 0 || pid == QCoreApplication::applicationPid()) return true;
#ifdef _WIN32
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, DWORD(pid));
    if (!h) return true; // already gone
    bool exited = WaitForSingleObject(h, DWORD(timeoutMs)) == WAIT_OBJECT_0;
    if (!exited) {
        // Stuck while closing: force terminate
        TerminateProcess(h, 1);
        exited = WaitForSingleObject(h, 3000) == WAIT_OBJECT_0;
    }
    CloseHandle(h);
    return exited;
#else
    QDeadlineTimer dl(timeoutMs);
    while (!dl.hasExpired()) {
        if (::kill(pid_t(pid), 0) != 0 && errno == ESRCH) return true;
        QThread::msleep(40);
    }
    ::kill(pid_t(pid), SIGKILL);
    QThread::msleep(200);
    return ::kill(pid_t(pid), 0) != 0;
#endif
}

bool SingleInstance::claimOrActivate(const QString& openPath) {
    lock_ = std::make_unique<QLockFile>(lockPath_);
    // 0: not considered stale by lock age; removed only if the owning process no longer exists (crash)
    lock_->setStaleLockTime(0);
    QDeadlineTimer dl(4000);
    for (;;) {
        if (lock_->tryLock(0)) {
            // Primary: we took the lock. An old version that uses no lock may still be listening.
            // H2: a normal start does NOT close an old version either (a call may be running). The old version does not know
            // "activate": try to raise its window with Win32, else inform the user and exit.
            {
                QLocalSocket s;
                s.connectToServer(name_);
                if (s.waitForConnected(150)) {
                    activateLegacy(s);
                    s.disconnectFromServer();
                    lock_->unlock();   // the old version is primary; this copy does not hold the lock
                    return false;
                }
            }
            listen();
            return true;
        }
        if (lock_->error() != QLockFile::LockFailedError) {
            // the lock file cannot be written (permission/disk): start normally without the single copy guarantee
            qWarning("SingleInstance: kilit dosyası kullanılamıyor (%d)", int(lock_->error()));
            listen();
            return true;
        }
        // Secondary: send an activation request to the primary copy
        qint64 pid = 0;
        QString host, app;
        lock_->getLockInfo(&pid, &host, &app);
#ifdef _WIN32
        // Foreground rule: this process (just started by the user, in the foreground) lets the primary take the foreground
        if (pid > 0) AllowSetForegroundWindow(DWORD(pid));
#endif
        QLocalSocket s;
        s.connectToServer(name_);
        if (s.waitForConnected(300)) {
            // the running copy reads and validates the file itself; only the path is sent
            s.write(openPath.isEmpty() ? QByteArray("activate\n") : "open " + openPath.toUtf8().toBase64() + "\n");
            s.flush();
            s.waitForBytesWritten(300);
            QDeadlineTimer rd(1500);
            while (!rd.hasExpired() && !s.canReadLine())
                if (!s.waitForReadyRead(int(qMax<qint64>(1, rd.remainingTime())))) break;
            if (s.canReadLine() && s.readLine().startsWith("ok")) return false;
        }
        // the primary is not listening yet (starting) or did not answer: retry after a short while
        if (dl.hasExpired()) {
            qWarning("SingleInstance: çalışan kopya (pid %lld) yanıt vermiyor; bu kopya çıkıyor", pid);
            return false;
        }
        QThread::msleep(50);
    }
}

#ifdef _WIN32
namespace {
struct FindWin {
    DWORD pid;
    HWND hwnd;
};
BOOL CALLBACK findVisibleTopLevel(HWND h, LPARAM lp) {
    auto* f = reinterpret_cast<FindWin*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || GetWindow(h, GW_OWNER) || !IsWindowVisible(h)) return TRUE;
    f->hwnd = h;
    return FALSE;
}
}  // namespace
#endif

bool SingleInstance::activateLegacy(QLocalSocket& s) {
    bool shown = false;
#ifdef _WIN32
    // server process of the local socket (named pipe) = the running old Sona
    ULONG pid = 0;
    if (GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(s.socketDescriptor()), &pid) && pid) {
        FindWin f{DWORD(pid), nullptr};
        EnumWindows(findVisibleTopLevel, reinterpret_cast<LPARAM>(&f));
        if (f.hwnd) {   // visible (maybe minimized) window: restore and raise. Not touched if hidden in the tray.
            AllowSetForegroundWindow(DWORD(pid));
            if (IsIconic(f.hwnd)) ShowWindow(f.hwnd, SW_RESTORE);
            SetForegroundWindow(f.hwnd);
            shown = true;
        }
    }
#else
    (void)s;
#endif
    qWarning("SingleInstance: eski sürüm Sona çalışıyor (tek kopya kilidi yok); kapatılmadı, %s",
             shown ? "penceresi öne getirildi" : "penceresi tepside gizli, kullanıcı bilgilendirildi");
#ifdef _WIN32
    // The info box only on a real desktop (not shown in offscreen test/measurement)
    if (!shown && qEnvironmentVariable("QT_QPA_PLATFORM") != QLatin1String("offscreen")) {
        const QString text = tr("Sona zaten açık (önceki sürüm). Görüşmeniz kesilmesin diye kapatılmadı.\n\n"
                                "Penceresini sistem tepsisindeki Sona simgesinden açabilirsiniz. Yeni sürümü kullanmak "
                                "için önce tepsideki Sona'dan çıkın, ardından yeniden başlatın.");
        MessageBoxW(nullptr, reinterpret_cast<LPCWSTR>(text.utf16()), L"Sona", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    }
#endif
    return shown;
}

void SingleInstance::listen() {
    server_ = new QLocalServer(this);
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(name_); // Unix: socket file left over from an earlier crash
    if (!server_->listen(name_)) {
        QLocalServer::removeServer(name_);
        server_->listen(name_);
    }
    connect(server_, &QLocalServer::newConnection, this, &SingleInstance::onNewConnection);
}

void SingleInstance::takeOver() {
    {
        QLocalSocket s;
        s.connectToServer(name_);
        if (s.waitForConnected(600)) {
            s.write("quit " + QByteArray::number(QCoreApplication::applicationPid()) + "\n");
            s.flush();
            s.waitForBytesWritten(500);
            qint64 oldPid = 0;
            QDeadlineTimer dl(2500);
            while (!dl.hasExpired() && !s.canReadLine()) {
                if (!s.waitForReadyRead(int(qMax<qint64>(1, dl.remainingTime())))) break;
            }
            if (s.canReadLine()) {
                const QList<QByteArray> parts = s.readLine().trimmed().split(' ');
                if (parts.size() >= 2 && parts[0] == "ok") oldPid = parts[1].toLongLong();
            }
            if (oldPid > 0) {
                waitForProcessExit(oldPid, 8000);
            } else if (s.state() == QLocalSocket::ConnectedState) {
                s.waitForDisconnected(8000); // if no answer, wait for the connection to close
            }
        }
    }
    listen();
}

void SingleInstance::onNewConnection() {
    while (QLocalSocket* c = server_->nextPendingConnection()) {
        connect(c, &QLocalSocket::disconnected, c, &QObject::deleteLater);
        connect(c, &QLocalSocket::readyRead, this, [this, c] {
            if (!c->canReadLine()) return;
            const QByteArray line = c->readLine().trimmed();
            if (line.startsWith("open ") && line.size() < 6000) {
                c->write("ok " + QByteArray::number(QCoreApplication::applicationPid()) + "\n");
                c->flush();
                emit activateRequested();
                emit openRequested(QString::fromUtf8(QByteArray::fromBase64(line.mid(5))));
                return;
            }
            if (line == "activate") {
                // second start: only raise the window (session, media, settings stay as they are)
                c->write("ok " + QByteArray::number(QCoreApplication::applicationPid()) + "\n");
                c->flush();
                emit activateRequested();
                return;
            }
            if (!line.startsWith("quit")) return;
            c->write("ok " + QByteArray::number(QCoreApplication::applicationPid()) + "\n");
            c->flush();
            c->waitForBytesWritten(300);
            server_->close();      // so the new copy can start listening at once
            emit quitRequested();
        });
    }
}
