#pragma once

#include "net/SecureSocket.h"
// =============================================================================
//  Activities (client)
//
//  One activity session runs on the server at a time. On joining, the package files
//  (QML/JS, images, sounds...) are downloaded into the cache: <AppData>/activities/<id>/<version>/.
//  Every file is verified with SHA-256; not downloaded again unless the version changes.
//
//  The package's entry file (main.qml) is created in a separate QML context and placed into the
//  activity tile on the stage. The view lives in the background until the person presses "Leave".
//  Activity code gets only the "activity" API and, for drawing avatars, a safe "app"
//  proxy (it cannot reach the application's real controller).
// =============================================================================

#include <QByteArray>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <memory>

class AppController;
class ControlClient;
class QFileSystemWatcher;
class ActivityFiles;
class ActivityHost;
class QSoundEffect;
class QQuickItem;
#include <QWindow>
class ActivityManager;

// Activity API version: increased when a capability is added. A package asks for the lowest version with "api = N" in activity.conf.
// 4 (experimental SDK): capabilities, rate limit notice (limited), result of set/remove/removePrefix/saveLocal, playSound.
inline constexpr int kActivityApiVersion = 4;

// Safe proxy given to activity QML as "app": only what avatar/profile pictures need
class ActivityAppProxy : public QObject {
    Q_OBJECT
    Q_PROPERTY(int imagesRevision READ imagesRevision NOTIFY imagesChanged)
public:
    ActivityAppProxy(AppController* app, QObject* parent);
    int imagesRevision() const;
    Q_INVOKABLE QString profileUrl(const QString& name, int kind, const QString& descriptor, int revision);
    Q_INVOKABLE QString avatarFor(const QString& name) const;
signals:
    void imagesChanged();
private:
    AppController* app_;
};

// Etkinlik koduna verilen API ("activity")
class ActivityApi : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString name READ name CONSTANT)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString me READ me CONSTANT)
    Q_PROPERTY(QString host READ host NOTIFY hostChanged)
    Q_PROPERTY(bool isHost READ isHost NOTIFY hostChanged)
    Q_PROPERTY(QString starter READ starter CONSTANT)
    Q_PROPERTY(QStringList participants READ participants NOTIFY participantsChanged)
    Q_PROPERTY(int maxPlayers READ maxPlayers CONSTANT)
    Q_PROPERTY(QVariantMap store READ store NOTIFY storeChanged)
    Q_PROPERTY(QString baseUrl READ baseUrl CONSTANT)
    Q_PROPERTY(int apiVersion READ apiVersion CONSTANT)
    Q_PROPERTY(bool visible READ visible NOTIFY visibleChanged)
    Q_PROPERTY(bool testMode READ testMode CONSTANT)
    Q_PROPERTY(QStringList capabilities READ capabilities CONSTANT)
public:
    explicit ActivityApi(ActivityManager* mgr);

    QString id() const;
    QString name() const;
    QString version() const;
    QString me() const;
    QString host() const;
    bool isHost() const;
    QString starter() const;
    QStringList participants() const;
    int maxPlayers() const;
    QVariantMap store() const;
    QString baseUrl() const;
    int apiVersion() const { return kActivityApiVersion; }
    bool visible() const;
    bool testMode() const;
    QStringList capabilities() const;   // capabilities granted to this package

    // Shared state (kept on the server, sent to later joiners too). Values are stored as JSON.
    Q_INVOKABLE QVariant get(const QString& key, const QVariant& fallback = QVariant()) const;
    Q_INVOKABLE bool set(const QString& key, const QVariant& value);
    Q_INVOKABLE bool remove(const QString& key);
    Q_INVOKABLE QStringList keys(const QString& prefix = QString()) const;
    // Live event: to all participants (sender included) if to is empty, else to that person only
    Q_INVOKABLE bool send(const QString& type, const QVariant& data = QVariant(), const QString& to = QString());
    Q_INVOKABLE void leave();
    Q_INVOKABLE void toast(const QString& text);
    Q_INVOKABLE QString avatarFor(const QString& name) const;
    Q_INVOKABLE bool isMe(const QString& name) const;
    // Clock synced with the server (ms, Unix) — countdowns end at the same moment for everyone
    Q_INVOKABLE double now() const;
    // Files inside the package (relative path)
    Q_INVOKABLE QString readText(const QString& path) const;
    Q_INVOKABLE QVariant readJson(const QString& path) const;
    Q_INVOKABLE QString fileUrl(const QString& path) const;
    // Persistent setting on this computer for this activity (e.g. a personal record)
    Q_INVOKABLE bool saveLocal(const QString& key, const QVariant& value);   // kota: 256 anahtar, 256 KB
    Q_INVOKABLE QVariant loadLocal(const QString& key, const QVariant& fallback = QVariant()) const;
    // Write a line to the activity console (seen with the console button in the tile)
    Q_INVOKABLE void log(const QString& text);
    // ---- files (API 3)
    // Lets the user pick a file and uploads it to the activity. options: { title, filters: ["Sunum (*.pptx *.ppt)"], convert: "slides" | "" }
    // The returned tag arrives with the upload* signals. The server announces the file to everyone with the key "_dosya/<id>".
    Q_INVOKABLE int pickAndUpload(const QVariantMap& options = QVariantMap());
    // Download an activity file (or a presentation page) from the server into the cache → fileReady(id, url)
    Q_INVOKABLE void downloadFile(double fileId);
    Q_INVOKABLE QString localFileUrl(double fileId) const;     // its address if downloaded, else ""
    Q_INVOKABLE void deleteFile(double fileId);                // uploader, starter or host
    // Plays a short .wav from the package (QtMultimedia cannot be imported)
    Q_INVOKABLE bool playSound(const QString& path);
    Q_INVOKABLE bool removePrefix(const QString& prefix);      // delete all state keys with the prefix at once

signals:
    void visibleChanged();
    void uploadProgress(int tag, double fraction);
    void uploadFinished(int tag, double fileId);
    void uploadFailed(int tag, const QString& error);
    void uploadCanceled(int tag);
    void downloadProgress(double fileId, double fraction);
    void fileReady(double fileId, const QString& url);
    void downloadFailed(double fileId, const QString& error);
    void eventReceived(const QString& from, const QString& type, const QVariant& data);
    void stateChanged(const QString& key, const QVariant& value, const QString& by);
    void participantsChanged();
    void hostChanged();
    void storeChanged();
    void participantJoined(const QString& name);
    void participantLeft(const QString& name);
    void limited();   // set/send hit the rate limit (60/s), the call was not sent

private:
    friend class ActivityManager;
    bool allowed(unsigned cap, const char* what) const;
    bool takeToken();
    ActivityManager* m_;
    QElapsedTimer clock_;
    QList<qint64> sent_, toasts_;
    QHash<QString, QSoundEffect*> sounds_;
    mutable unsigned warned_ = 0;
};

class ActivityManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY statusChanged)
    Q_PROPERTY(QString activityId READ activityId NOTIFY statusChanged)
    Q_PROPERTY(QString name READ name NOTIFY statusChanged)
    Q_PROPERTY(QString icon READ icon NOTIFY statusChanged)
    Q_PROPERTY(QString host READ host NOTIFY statusChanged)
    Q_PROPERTY(QString starter READ starter NOTIFY statusChanged)
    Q_PROPERTY(qint64 startedMs READ startedMs NOTIFY statusChanged)
    Q_PROPERTY(int maxPlayers READ maxPlayers NOTIFY statusChanged)
    Q_PROPERTY(QStringList participants READ participants NOTIFY statusChanged)
    Q_PROPERTY(bool joined READ joined NOTIFY statusChanged)
    Q_PROPERTY(bool canStop READ canStop NOTIFY statusChanged)
    Q_PROPERTY(bool full READ full NOTIFY statusChanged)
    Q_PROPERTY(QVariantList catalog READ catalog NOTIFY catalogChanged)
    Q_PROPERTY(bool catalogLoading READ catalogLoading NOTIFY catalogChanged)
    Q_PROPERTY(int phase READ phase NOTIFY phaseChanged)           // 0 idle, 1 downloading, 2 ready, 3 error, 4 waiting for approval
    Q_PROPERTY(QString consentText READ consentText NOTIFY phaseChanged)
    Q_PROPERTY(qreal progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString progressText READ progressText NOTIFY progressChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY phaseChanged)
    Q_PROPERTY(bool testMode READ testMode NOTIFY statusChanged)
    Q_PROPERTY(QString testFolder READ testFolder NOTIFY statusChanged)
    Q_PROPERTY(QVariantList consoleLines READ consoleLines NOTIFY consoleChanged)
    Q_PROPERTY(int errorCount READ errorCount NOTIFY consoleChanged)
    Q_PROPERTY(int apiVersion READ apiVersion CONSTANT)
    Q_PROPERTY(QWindow* viewWindow READ viewWindow NOTIFY viewWindowChanged)
public:
    ActivityManager(ControlClient* control, AppController* app, QObject* parent = nullptr);
    ~ActivityManager() override;

    QWindow* viewWindow() const;   // the activity's separate window (the tile embeds it with WindowContainer)

    bool active() const { return active_; }
    QString activityId() const { return id_; }
    QString name() const { return builtinLabel(name_); }
    QString icon() const { return icon_; }
    QString host() const { return host_; }
    QString starter() const { return starter_; }
    qint64 startedMs() const { return startedMs_; }
    int maxPlayers() const { return maxPlayers_; }
    QStringList participants() const { return participants_; }
    bool joined() const { return joined_; }
    bool canStop() const;
    bool full() const { return active_ && participants_.size() >= maxPlayers_; }
    QVariantList catalog() const;
    bool catalogLoading() const { return catalogLoading_; }
    int phase() const { return phase_; }
    qreal progress() const;
    QString progressText() const;
    QString errorText() const { return error_; }
    QString consentText() const;
    // Allow this package version from the server to run (remembered; asked again if the package changes)
    Q_INVOKABLE void approve();
    QString me() const;
    bool testMode() const { return local_; }
    QString testFolder() const { return localSrc_; }
    QVariantList consoleLines() const { return console_; }
    int errorCount() const { return errorCount_; }
    int apiVersion() const { return kActivityApiVersion; }

    Q_INVOKABLE void refreshCatalog();
    Q_INVOKABLE void start(const QString& id);
    Q_INVOKABLE void join();
    Q_INVOKABLE void leave();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void retry();
    // The tile on the stage reports the item that will carry the view (null: left)
    Q_INVOKABLE void setHost(QQuickItem* host);
    // The known Turkish name/description of built-in activities on the server is shown in the interface language; other texts stay as they are
    static QString builtinLabel(const QString& serverText);
    void retranslate();   // the interface language changed
    Q_INVOKABLE bool isMe(const QString& name) const;
    Q_INVOKABLE void clearCache();
    Q_INVOKABLE double cacheSize() const;
    // Developer: open a folder on this computer as a single player test without uploading it (reloads on change)
    Q_INVOKABLE bool startLocal(const QString& folderOrUrl);
    Q_INVOKABLE void reload();                  // test: reload from the folder; server: download the new version
    Q_INVOKABLE void clearConsole();
    void setFileTrust(const sona::net::ServerTrust& trust);
    void setFileSession(const QString& ip, quint16 port, quint32 userId, quint64 token, const QString& serverName);
    void clearFileSession();
    ActivityFiles* files() const { return afiles_; }   // Admin panel plugin upload uses the same TLS file connection
    Q_INVOKABLE QString consoleText() const;
    void addConsole(int level, const QString& text);   // 0 info, 1 warning, 2 error
    void shutdown() { teardown(true); purgeSessionFiles(true); }   // session files (presentation pages) must not stay on the computer

    void onMessage(int type, const QByteArray& body);
    void onConnected();
    void onDisconnected();

signals:
    void statusChanged();
    void catalogChanged();
    void phaseChanged();
    void progressChanged();
    void startedByOther(const QString& who, const QString& activityName);
    void notice(const QString& text, bool isError);
    void consoleChanged();
    void viewWindowChanged();

private:
    friend class ActivityApi;
    struct MFile {
        QString path;
        quint32 size = 0;
        QByteArray sha;   // hex
    };

    void handleStatus(const QByteArray& b);
    void handleCatalog(const QByteArray& b);
    void handleManifest(const QByteArray& b);
    void handleChunk(const QByteArray& b);
    void handleEvent(const QByteArray& b);
    void handleStateKey(const QByteArray& b);
    void handleSnapshot(const QByteArray& b);

    void prepare();             // joined: check the cache / download
    void nextFile();
    void requestMore();
    void finishDownload();
    void loadView();
    void teardown(bool immediate = false);   // drop the view and the download
    void setPhase(int p, const QString& err = QString());
    void openPicker(int tag, const QString& title, const QStringList& filters);
    // Called only from the C++ file picker (or TELSIZ_PICKFILE): activity code cannot pass a path
    void filePicked(int tag, const QString& url);
    void applyTheme();
    void fail(const QString& why);
    QString cacheBase() const;
    QString cacheRoot() const;          // per server: <AppData>/activities/@server_port
    QString sessionFilesDir() const;    // session files (presentation pages): deleted when the session ends
    void purgeSessionFiles(bool all);
    void putState(const QString& key, const QString& raw);
    void forgetDocFiles(const QString& raw);
    QString versionDir() const;
    static bool safeRel(const QString& rel);
    static QString encode(const QVariant& v);
    static QVariant decode(const QString& s);
    void sendStr(int type, const QStringList& parts);
    void endLocal();
    void loadLocalCopy();
    void watchLocal();
    void localSet(const QString& key, const QString& enc);
    void localSend(const QString& type, const QString& to, const QString& enc);
    void updateVisible();
    bool viewVisible() const;

    ControlClient* control_;
    AppController* app_;
    // oturum durumu (sunucudan)
    bool active_ = false;
    bool haveStatus_ = false;
    QString id_, name_, icon_, version_, entry_, host_, starter_;
    qint64 startedMs_ = 0;
    int maxPlayers_ = 0;
    QStringList participants_;
    bool joined_ = false;
    QString sessionKey_;        // id + start time
    QString rejoinKey_;         // to rejoin if the connection drops

    QVariantList catalog_;
    bool catalogLoading_ = false;

    // shared state (raw JSON)
    QHash<QString, QString> state_;
    QHash<QString, QVariant> decoded_;   // decoded form of state_ (so the store is not decoded on every read)
    bool haveSnapshot_ = false;

    // indirme
    int phase_ = 0;
    QString error_;
    QString mVersion_, mEntry_;
    QVector<MFile> files_;
    QVector<int> todo_;
    int cur_ = -1;              // position within todo_
    quint32 reqOffset_ = 0, recvOffset_ = 0;
    int inflight_ = 0;
    std::unique_ptr<QFile> out_;
    std::unique_ptr<QCryptographicHash> hash_;
    qint64 totalBytes_ = 0, doneBytes_ = 0;
    QTimer stall_;

    // view
    QPointer<QQuickItem> hostItem_;
    QPointer<QQuickItem> view_;
    ActivityHost* actHost_ = nullptr;
    QPointer<QObject> picker_;      // open file picker
    int gen_ = 0;               // view generation: teardown increases it, old callbacks are ignored
    ActivityApi* api_ = nullptr;
    ActivityAppProxy* proxy_ = nullptr;
    struct PendingEvent { QString from, type, data; };
    QVector<PendingEvent> pending_;
    unsigned caps_ = 0;
    QString digest_;            // content digest of the downloaded package (computed by the client; approval is bound to it)
    QString approvalKey() const;
    QString loadDir_;           // folder the view was loaded from (cache or test copy)
    bool lastVisible_ = false;

    // test (local folder) mode
    bool local_ = false;
    QString localSrc_;
    int localGen_ = 0;
    QFileSystemWatcher* watcher_ = nullptr;
    QTimer reloadDebounce_;
    QByteArray lastStatus_;     // server state received during a test (applied when the test ends)

    // dosyalar
    ActivityFiles* afiles_ = nullptr;
    sona::net::ServerTrust trust_;   // approval identity and refusal for an old (unencrypted) server
    QString identity_;               // "spki:<parmak izi>" ya da "ca:<ad>:<port>"
    QString stage_;                  // temporary download directory; becomes versionDir() once all is verified
    QString serverTag_;
    int nextPickTag_ = 1;
    QHash<int, QString> pendingPick_;      // picker open: tag -> convert
    QHash<int, int> uploadTags_;           // ActivityFiles etiketi -> API etiketi
    QHash<quint64, QString> localFiles_;   // downloaded activity files
    int localDocSeq_ = 0;

    // konsol
    QVariantList console_;
    int errorCount_ = 0;
};
