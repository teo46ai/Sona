#pragma once
// =============================================================================
//  FileTransferManager - file upload/download
//   - Opens a SEPARATE TCP connection to the server (chat/voice signalling unaffected)
//   - Uploads can be paused and resumed; even across application restarts
//     they continue where the server left off (uploadKey persists)
//   - Downloads are written to a .part file and resume where they stopped
// =============================================================================

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QHash>
#include <QTimer>

#include <memory>
#include <vector>

#include "Protocol.h"

class QFile;
#include "SecureSocket.h"

class QSslSocket;
class Settings;

class FileTransferManager : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
public:
    enum State { Queued = 0, Active = 1, Paused = 2, Done = 3, Failed = 4 };
    Q_ENUM(State)
    quint64 bytesDownTotal() const { return bytesDown_; }   // Performance Monitor (GUI thread)
    quint64 bytesUpTotal() const { return bytesUp_; }
    bool hasActiveTransfers() const {
        for (const auto& t : items_)
            if (t->state == Queued || t->state == Active) return true;
        return false;
    }
    enum Roles {
        IdRole = Qt::UserRole + 1, NameRole, SizeRole, DoneBytesRole, ProgressRole, SpeedRole, StateRole,
        UploadRole, FileIdRole, LocalPathRole, ErrorRole, PreviewRole
    };

    FileTransferManager(Settings* settings, QObject* parent = nullptr);
    ~FileTransferManager() override;

    int rowCount(const QModelIndex& = {}) const override;
    QVariant data(const QModelIndex& idx, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int revision() const { return revision_; }

    void setTrust(const sona::net::ServerTrust& trust) { trust_ = trust; }
    void setSession(const QString& host, quint16 port, quint32 userId, quint64 token, const QString& serverKey);
    void clearSession();

    Q_INVOKABLE void upload(const QString& pathOrUrl, quint32 channelId, const QString& dmTo, const QString& caption);
    // Download to the default folder (Downloads/Sona)
    Q_INVOKABLE void download(quint64 fileId, const QString& name, quint64 size);
    // Save where the user chose: copy if cached/on disk, else download there
    Q_INVOKABLE void saveTo(quint64 fileId, const QString& name, quint64 size, const QString& destPathOrUrl);
    // Download the image preview into the cache (force: large images too — when clicked to open)
    Q_INVOKABLE void ensurePreview(quint64 fileId, const QString& name, quint64 size, bool force = false);
    Q_INVOKABLE void pause(int id);
    Q_INVOKABLE void resume(int id);
    Q_INVOKABLE void cancel(int id);
    Q_INVOKABLE void openFile(quint64 fileId, const QString& name = {}, quint64 size = 0);
    // Click on the file name: open if on disk; if deleted from the computer, download to the same place and open
    Q_INVOKABLE void openOrFetch(quint64 fileId, const QString& name, quint64 size);
    // Download again from the server to the same place (Downloads/Sona if unknown); overwrites
    Q_INVOKABLE void redownload(quint64 fileId, const QString& name, quint64 size);
    // Preview cache (images): size and clearing (Settings > General > Files)
    Q_INVOKABLE double previewCacheSize() const;
    Q_INVOKABLE void clearPreviewCache();
    Q_INVOKABLE void showInFolder(quint64 fileId, const QString& name = {}, quint64 size = 0);
    // AUD-CLIENT-001: open the local path with the default application; executables/scripts are not opened, shown in the folder
    Q_INVOKABLE void openLocalPath(const QString& path);
    Q_INVOKABLE void clearFinished();
    Q_INVOKABLE QString defaultSaveFolder() const;   // file:/// URL (last saved folder)

    // For chat cards: {state, progress, localPath, isPreview, id, ...}
    // name/size: file info from the message — used to verify the local copy really is this file
    Q_INVOKABLE QVariantMap fileState(quint64 fileId, const QString& name = {}, quint64 size = 0);
    Q_INVOKABLE static bool isImage(const QString& name);
    Q_INVOKABLE static QString formatSize(double bytes);

signals:
    void countChanged();
    void revisionChanged();
    void notify(const QString& message, bool isError);

private:
    struct Transfer {
        int id = 0;
        bool upload = true;
        QString name;
        quint64 size = 0;
        quint64 done = 0;
        State state = Queued;
        QString localPath;     // upload: source file; download: target file
        quint64 fileId = 0;
        QString uploadKey;
        quint32 channelId = 0;
        QString dmTo;
        QString caption;
        QString error;
        bool preview = false;  // image downloaded into the cache automatically
        QStringList saveTo;    // targets to copy to when the preview finishes (the user pressed "Save")
        bool openWhenDone = false;   // open with the default application when done (a deleted file was clicked)
        bool begun = false;    // Begin sent to the server, reply awaited/being processed
        bool ready = false;    // the server gave the offset, data can flow
        double speed = 0;
        quint64 speedMark = 0;
        std::unique_ptr<QFile> file;
    };

    void connectSocket();
    void onReadyRead();
    void handleFrame(proto::Msg type, const uint8_t* data, size_t len);
    void send(proto::Msg type, const std::vector<uint8_t>& payload);
    void pump();
    void pumpUpload(Transfer& t);
    void finish(Transfer& t, State st, const QString& err = {});
    Transfer* find(int id);
    Transfer* findUpload(const QString& key);
    Transfer* findDownload(quint64 fileId);
    int rowOf(int id) const;
    void touch(const Transfer& t);
    void persist();
    void restore();
    QString downloadDir() const;
    QString previewDir() const;
    QString uniquePath(const QString& dir, const QString& name) const;
    void openChecked(const QString& path);          // risky types are not opened directly
    void markDownloaded(const QString& path) const;  // Windows: Mark-of-the-Web (Zone.Identifier), best effort

    // ---- local copy records: "server#fileNo" -> {saved, preview, name, size}
    // File numbers can be reused after a server reset: every match is verified by name + size,
    // a record that does not match (belongs to another file) is deleted. Kept in memory, written to settings with a delay.
    struct LocalEntry {
        QString saved;     // copy the user downloaded / saved
        QString preview;   // preview copy in the cache
        QString name;
        quint64 size = 0;
        bool verified = false;
        bool savedExists = false;   // son denetimde kaydedilen kopya diskte miydi
        qint64 checkedMs = 0;       // disk check at most every 2 s (no stat on each card refresh)
    };
    QString regKey(quint64 fileId) const { return serverKey_ + "#" + QString::number(fileId); }
    // Verified local copy (saved first, then preview). isPreview: is the returned path the preview
    // missingSaved: path of a copy saved earlier but not on disk now (for re-download)
    QString knownLocal(quint64 fileId, const QString& name, quint64 size, bool* isPreview = nullptr,
                       QString* missingSaved = nullptr);
    void startDownload(quint64 fileId, const QString& name, quint64 size, const QString& dest, bool openWhenDone,
                       bool fresh);
    void rememberLocal(quint64 fileId, const QString& path, const QString& name, quint64 size, bool preview);
    void loadRegistry();
    void cleanupPreviewCache();   // so the preview cache does not grow without bound (oldest files deleted)
    void saveRegistrySoon();
    void saveRegistry();
    QString previewPath(quint64 fileId, const QString& name, quint64 size) const;
    bool copyInto(const QString& from, const QString& to);

    Settings* settings_;
    QSslSocket* sock_ = nullptr;
    sona::net::ServerTrust trust_;   // default: system trust (the safe side)
    bool secured_ = false;
    QByteArray buf_;
    bool ready_ = false;
    QString host_;
    quint16 port_ = 0;
    quint32 userId_ = 0;
    quint64 token_ = 0;
    QString serverKey_;
    std::vector<std::unique_ptr<Transfer>> items_;
    int nextId_ = 1;
    int revision_ = 0;
    QTimer tick_;
    QTimer reconnect_;
    QElapsedTimer speedClock_;
    quint64 bytesDown_ = 0, bytesUp_ = 0;   // Performance Monitor: file load over the session (GUI thread)
    bool dirty_ = false;
    QHash<QString, LocalEntry> registry_;
    QTimer registrySave_;
    int pingCounter_ = 0;
};
