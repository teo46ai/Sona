#pragma once
// =============================================================================
//  AdminController - bridge of the server administration panel.
//  Principle: authorization lives ONLY on the server. The "loggedIn/role" kept here only mirrors the server's last
//  AdminState notice (to show the interface); no request is authorized by trusting it. The password is stored
//  nowhere, never written to settings/logs, not kept after sending. State resets when the connection drops
//  (after a reconnect the server grants the new session nothing; the password is asked again).
//  Idle cost: no timer/thread; works only when a request arrives.
// =============================================================================
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

class ControlClient;
class ActivityFiles;

class AdminController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool loggedIn READ loggedIn NOTIFY stateChanged)
    Q_PROPERTY(QString role READ role NOTIFY stateChanged)
    Q_PROPERTY(QString adminName READ adminName NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    // Plugin package upload: -1 = none, 0..1 = progress
    Q_PROPERTY(double packageProgress READ packageProgress NOTIFY packageProgressChanged)
public:
    AdminController(ControlClient* control, QObject* parent = nullptr);
    bool loggedIn() const { return loggedIn_; }
    QString role() const { return role_; }
    QString adminName() const { return name_; }
    bool busy() const { return loginPending_; }
    double packageProgress() const { return pkgProgress_; }
    void setFiles(ActivityFiles* files);

    Q_INVOKABLE void login(const QString& name, const QString& password);
    Q_INVOKABLE void logout();
    Q_INVOKABLE int call(const QString& op, const QVariantMap& args = {});   // request id; the result comes with finished
    Q_INVOKABLE void reset();                                                // connection lost / application closing
    // Upload a package: the .zip of an SDK package folder or the folder itself (packed as an uncompressed ZIP).
    // Validation and authorization happen on the SERVER; here only a pre-check for an early, clear error. Returns the error text ("" = started).
    Q_INVOKABLE QString uploadPackage(const QString& pathOrUrl);
    Q_INVOKABLE void cancelPackageUpload();

signals:
    void stateChanged();
    void loginFailed(const QString& note);   // wrong password, waiting, busy...
    void revoked(const QString& note);       // the session was closed/revoked by the server
    void finished(int reqId, bool ok, const QString& message, const QVariantList& rows);
    void packageProgressChanged();
    void packageUploaded();                       // the server has it; verification continues there (act.staged)
    void packageUploadFailed(const QString& error);

private:
    ControlClient* control_;
    bool loggedIn_ = false, loginPending_ = false;
    quint32 loginAttempt_ = 0;   // the timeout applies to its own attempt only
    QString role_, name_;
    quint32 nextId_ = 1;
    ActivityFiles* files_ = nullptr;
    int pkgTag_ = 0;
    double pkgProgress_ = -1;
    QString pkgTemp_;            // temporary ZIP made from the folder (deleted when done)
    void endPackage();
};
