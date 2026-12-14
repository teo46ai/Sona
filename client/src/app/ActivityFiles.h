#pragma once
// =============================================================================
//  ActivityFiles — upload/download of activity files
//
//  Opens a separate file connection to the server (independent of chat file transfers; not shown in the
//  transfer list). An upload is bound to the session with "UploadBegin(dmTo = #etkinlik)"; the server
//  announces the file (converted to a presentation if asked) with the shared state key "_dosya/<id>".
//  The connection closes by itself when there is no work.
// =============================================================================

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include <deque>
#include <memory>

#include "Protocol.h"

class QFile;
#include "net/SecureSocket.h"

class QSslSocket;

class ActivityFiles : public QObject {
    Q_OBJECT
public:
    explicit ActivityFiles(QObject* parent = nullptr);
    ~ActivityFiles() override;

    void setTrust(const sona::net::ServerTrust& trust) { trust_ = trust; }
    void setSession(const QString& host, quint16 port, quint32 userId, quint64 token);
    void clearSession();
    bool hasSession() const { return userId_ != 0; }

    // Upload: convert = "slides" (convert to a presentation) or "". The returned tag is used in the signals.
    // target: server side target ("#etkinlik" = activity session; "#eklenti" = admin panel plugin package, owner only)
    int upload(const QString& path, const QString& convert, const QString& target = QStringLiteral("#etkinlik"));
    void cancelUpload(int tag);   // drop the queued/running upload (the server discards the half .part)
    // dest: target file path (written as .part, renamed when done)
    void download(quint64 fileId, const QString& dest);
    bool isDownloading(quint64 fileId) const;
    void cancelAll();

signals:
    void uploadProgress(int tag, double fraction);
    void uploadFinished(int tag, quint64 fileId);
    void uploadFailed(int tag, const QString& error);
    void downloadProgress(quint64 fileId, double fraction);
    void downloadFinished(quint64 fileId, const QString& path);
    void downloadFailed(quint64 fileId, const QString& error);

private:
    struct Up {
        int tag = 0;
        QString key, path, name, convert, target;
        quint64 size = 0, sent = 0;
        bool begun = false, ready = false;
        std::unique_ptr<QFile> file;
    };
    struct Down {
        quint64 id = 0, size = 0, got = 0;
        QString dest;
        bool begun = false;
        std::unique_ptr<QFile> file;
    };

    void ensureConnected();
    void onReadyRead();
    void handleFrame(proto::Msg type, const uint8_t* data, size_t len);
    void send(proto::Msg type, const std::vector<uint8_t>& payload);
    void pump();
    void failUpload(const QString& err);
    void failDownload(const QString& err);
    void lost();
    bool idle() const { return ups_.empty() && downs_.empty(); }

    QSslSocket* sock_ = nullptr;
    sona::net::ServerTrust trust_;
    bool secured_ = false;
    QByteArray buf_;
    bool ready_ = false;
    QString host_;
    quint16 port_ = 0;
    quint32 userId_ = 0;
    quint64 token_ = 0;
    int nextTag_ = 1;
    int retries_ = 0;
    std::deque<std::unique_ptr<Up>> ups_;       // in order, one after another
    std::deque<std::unique_ptr<Down>> downs_;   // the server sends in order
    QTimer idle_;
    QTimer ping_;
    QTimer retry_;
    QElapsedTimer progressClock_;
};
