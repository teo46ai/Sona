#include "ActivityFiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSslSocket>
#include <QUuid>

namespace {
constexpr int kMaxParallelDownloads = 6;
constexpr qint64 kWriteWindow = 2 * qint64(proto::kFileChunk);
std::string u8(const QString& s) { return s.toStdString(); }
}  // namespace

ActivityFiles::ActivityFiles(QObject* parent) : QObject(parent) {
    idle_.setSingleShot(true);
    idle_.setInterval(30000);
    connect(&idle_, &QTimer::timeout, this, [this] {
        if (idle() && sock_) {
            sock_->disconnect(this);
            sock_->disconnectFromHost();
            sock_->deleteLater();
            sock_ = nullptr;
            ready_ = false;
        }
    });
    ping_.setInterval(15000);
    connect(&ping_, &QTimer::timeout, this, [this] {
        if (!ready_) return;
        proto::Writer w;
        w.u64(0);
        send(proto::Msg::Ping, w.buf);
    });
    retry_.setSingleShot(true);
    retry_.setInterval(2000);
    connect(&retry_, &QTimer::timeout, this, &ActivityFiles::ensureConnected);
    progressClock_.start();
}

ActivityFiles::~ActivityFiles() { cancelAll(); }

void ActivityFiles::setSession(const QString& host, quint16 port, quint32 userId, quint64 token) {
    if (host == host_ && port == port_ && userId == userId_ && token == token_) return;
    clearSession();
    host_ = host;
    port_ = port;
    userId_ = userId;
    token_ = token;
}

void ActivityFiles::clearSession() {
    cancelAll();
    userId_ = 0;
    token_ = 0;
}

void ActivityFiles::cancelAll() {
    for (auto& u : ups_) {
        if (u->begun) {
            proto::Writer w;
            w.str(u8(u->key));
            send(proto::Msg::UploadCancel, w.buf);
        }
    }
    for (auto& d : downs_) {
        if (d->begun) {
            proto::Writer w;
            w.u64(d->id);
            send(proto::Msg::DownloadCancel, w.buf);
        }
        if (d->file) {
            d->file->close();
            QFile::remove(d->file->fileName());
        }
    }
    ups_.clear();
    downs_.clear();
    retry_.stop();
    if (sock_) {
        sock_->disconnect(this);
        sock_->abort();
        sock_->deleteLater();
        sock_ = nullptr;
    }
    ready_ = false;
    ping_.stop();
}

int ActivityFiles::upload(const QString& path, const QString& convert, const QString& target) {
    auto u = std::make_unique<Up>();
    u->target = target;
    u->tag = nextTag_++;
    u->path = path;
    u->name = QFileInfo(path).fileName();
    u->size = quint64(QFileInfo(path).size());
    u->convert = convert;
    u->key = "e" + QUuid::createUuid().toString(QUuid::Id128).left(24);
    const int tag = u->tag;
    ups_.push_back(std::move(u));
    retries_ = 0;
    ensureConnected();
    pump();
    return tag;
}

void ActivityFiles::cancelUpload(int tag) {
    for (auto it = ups_.begin(); it != ups_.end(); ++it) {
        if ((*it)->tag != tag) continue;
        const bool active = it == ups_.begin() && (*it)->begun;
        ups_.erase(it);
        // Transfer in progress: close the connection (the server does not finish a half upload); the queued ones continue on reconnect
        if (active && sock_) sock_->abort();
        else pump();
        return;
    }
}

void ActivityFiles::download(quint64 fileId, const QString& dest) {
    if (isDownloading(fileId)) return;
    auto d = std::make_unique<Down>();
    d->id = fileId;
    d->dest = dest;
    downs_.push_back(std::move(d));
    retries_ = 0;
    ensureConnected();
    pump();
}

bool ActivityFiles::isDownloading(quint64 fileId) const {
    for (const auto& d : downs_)
        if (d->id == fileId) return true;
    return false;
}

void ActivityFiles::ensureConnected() {
    idle_.stop();
    if (!userId_ || host_.isEmpty() || idle()) return;
    if (sock_) return;
    ready_ = false;
    secured_ = false;
    buf_.clear();
    sock_ = sona::net::makeSocket(this);
    sock_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    sock_->setReadBufferSize(8 * 1024 * 1024);
    connect(sock_, &QTcpSocket::readyRead, this, &ActivityFiles::onReadyRead);
    connect(sock_, &QTcpSocket::bytesWritten, this, [this] { pump(); });
    connect(sock_, &QSslSocket::encryptedBytesWritten, this, [this] { pump(); });
    connect(sock_, &QTcpSocket::disconnected, this, &ActivityFiles::lost);
    connect(sock_, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) { lost(); });
    sona::net::connectSocket(
        sock_, host_, port_, trust_,
        [this] {
            secured_ = true;
            proto::Writer w;
            w.u32(userId_);
            if (trust_.legacy) {
                w.u64(token_);
                send(proto::Msg::FileHello, w.buf);
            } else {
                w.raw(trust_.fileToken.constData(), size_t(trust_.fileToken.size()));
                send(proto::Msg::FileHelloV5, w.buf);
            }
        },
        [](const QString& why) { qWarning("etkinlik dosya bağlantısı reddedildi: %s", qUtf8Printable(why)); });
}

void ActivityFiles::lost() {
    if (!sock_) return;
    sock_->disconnect(this);
    sock_->deleteLater();
    sock_ = nullptr;
    ready_ = false;
    ping_.stop();
    for (auto& u : ups_) {
        u->begun = u->ready = false;
        u->file.reset();
    }
    for (auto& d : downs_) {   // downloads restart from the beginning (pages are small)
        d->begun = false;
        d->got = 0;
        if (d->file) {
            d->file->close();
            QFile::remove(d->file->fileName());
            d->file.reset();
        }
    }
    if (idle()) return;
    if (++retries_ > 5) {
        failUpload(tr("Sunucuya bağlanılamadı"));
        while (!downs_.empty()) failDownload(tr("Sunucuya bağlanılamadı"));
        while (!ups_.empty()) failUpload(tr("Sunucuya bağlanılamadı"));
        return;
    }
    retry_.start();
}

void ActivityFiles::send(proto::Msg type, const std::vector<uint8_t>& payload) {
    if (!sock_ || !secured_ || sock_->state() != QAbstractSocket::ConnectedState) return;
    const auto f = proto::makeFrame(type, payload);
    sock_->write(reinterpret_cast<const char*>(f.data()), qint64(f.size()));
}

void ActivityFiles::onReadyRead() {
    buf_.append(sock_->readAll());
    while (buf_.size() >= 6) {
        const auto* p = reinterpret_cast<const uint8_t*>(buf_.constData());
        const uint32_t len = proto::getU32(p);
        if (len < 2 || len > proto::kMaxTcpFrame) {
            sock_->abort();
            return;
        }
        if (uint32_t(buf_.size()) < 4 + len) break;
        handleFrame(proto::Msg(proto::getU16(p + 4)), p + 6, len - 2);
        if (!sock_) return;
        buf_.remove(0, int(4 + len));
    }
}

void ActivityFiles::pump() {
    if (!ready_ || !sock_) return;
    // downloads: the server sends in order; request a few at once
    int begun = 0;
    for (auto& d : downs_) {
        if (d->begun) { ++begun; continue; }
        if (begun >= kMaxParallelDownloads) break;
        proto::Writer w;
        w.u64(d->id);
        w.u64(0);
        send(proto::Msg::DownloadBegin, w.buf);
        d->begun = true;
        ++begun;
    }
    // upload: one file at a time
    if (ups_.empty()) return;
    Up& u = *ups_.front();
    if (!u.begun) {
        u.begun = true;
        proto::Writer w;
        w.str(u8(u.key));
        w.str(u8(u.name));
        w.u64(u.size);
        w.u32(0);
        w.str(u8(u.target));
        w.str(u8(u.convert));
        send(proto::Msg::UploadBegin, w.buf);
        return;
    }
    if (!u.ready) return;
    if (!u.file) {
        u.file = std::make_unique<QFile>(u.path);
        if (!u.file->open(QIODevice::ReadOnly) || !u.file->seek(qint64(u.sent))) {
            failUpload(tr("Dosya okunamadı: %1").arg(u.name));
            return;
        }
    }
    while (u.sent < u.size && sock_->bytesToWrite() + sock_->encryptedBytesToWrite() < kWriteWindow) {
        const QByteArray chunk = u.file->read(qint64(std::min<quint64>(proto::kFileChunk, u.size - u.sent)));
        if (chunk.isEmpty()) {
            failUpload(tr("Dosya okunamadı: %1").arg(u.name));
            return;
        }
        proto::Writer w;
        w.str(u8(u.key));
        w.u64(u.sent);
        w.raw(reinterpret_cast<const uint8_t*>(chunk.constData()), size_t(chunk.size()));
        send(proto::Msg::UploadChunk, w.buf);
        u.sent += quint64(chunk.size());
        if (progressClock_.elapsed() > 100 || u.sent == u.size) {
            progressClock_.restart();
            emit uploadProgress(u.tag, u.size ? double(u.sent) / double(u.size) : 1.0);
        }
    }
}

void ActivityFiles::failUpload(const QString& err) {
    if (ups_.empty()) return;
    const int tag = ups_.front()->tag;
    ups_.pop_front();
    emit uploadFailed(tag, err);
    pump();
    if (idle()) idle_.start();
}

void ActivityFiles::failDownload(const QString& err) {
    if (downs_.empty()) return;
    const quint64 id = downs_.front()->id;
    if (downs_.front()->file) QFile::remove(downs_.front()->file->fileName());
    downs_.pop_front();
    emit downloadFailed(id, err);
    if (idle()) idle_.start();
}

void ActivityFiles::handleFrame(proto::Msg type, const uint8_t* data, size_t len) {
    proto::Reader r(data, len);
    auto findDown = [this](quint64 id) -> decltype(downs_.begin()) {
        for (auto it = downs_.begin(); it != downs_.end(); ++it)
            if ((*it)->id == id) return it;
        return downs_.end();
    };
    switch (type) {
    case proto::Msg::FileHelloOk:
        ready_ = true;
        retries_ = 0;
        ping_.start();
        pump();
        break;
    case proto::Msg::UploadReady: {
        const QString key = QString::fromStdString(r.str());
        const quint64 off = r.u64();
        if (!r.ok() || ups_.empty() || ups_.front()->key != key) break;
        Up& u = *ups_.front();
        u.ready = true;
        u.sent = off;
        if (u.file && !u.file->seek(qint64(off))) u.file.reset();
        pump();
        break;
    }
    case proto::Msg::UploadRejected: {
        const QString key = QString::fromStdString(r.str());
        const QString why = QString::fromStdString(r.str());
        if (!ups_.empty() && ups_.front()->key == key) failUpload(why);
        break;
    }
    case proto::Msg::UploadDone: {
        const QString key = QString::fromStdString(r.str());
        const quint64 id = r.u64();
        if (!r.ok() || ups_.empty() || ups_.front()->key != key) break;
        const int tag = ups_.front()->tag;
        ups_.pop_front();
        emit uploadProgress(tag, 1.0);
        emit uploadFinished(tag, id);
        pump();
        if (idle()) idle_.start();
        break;
    }
    case proto::Msg::DownloadInfo: {
        const quint64 id = r.u64(), size = r.u64();
        if (!r.ok()) break;
        auto it = findDown(id);
        if (it == downs_.end()) break;
        const QString name = QString::fromStdString(r.str());
        Down& d = **it;
        d.size = size;
        d.got = 0;
        // The extension of the server's name is added to the target only for harmless data types (no .exe/.bat is created);
        // others are saved without an extension.
        static const QStringList kDataExt = {"png", "jpg", "jpeg", "webp", "gif", "bmp", "pdf",
                                             "txt", "json", "mp3", "wav", "ogg", "mp4"};
        const QString suffix = QFileInfo(name).suffix().toLower();
        if (kDataExt.contains(suffix) && !d.dest.endsWith("." + suffix)) d.dest += "." + suffix;
        QDir().mkpath(QFileInfo(d.dest).absolutePath());
        d.file = std::make_unique<QFile>(d.dest + ".part");
        if (!d.file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            const QString err = tr("Önbelleğe yazılamadı: %1").arg(d.file->errorString());
            proto::Writer w;
            w.u64(id);
            send(proto::Msg::DownloadCancel, w.buf);
            d.file.reset();
            const quint64 fid = d.id;
            downs_.erase(it);
            emit downloadFailed(fid, err);
            pump();                    // start the next download
            if (idle()) idle_.start();
        }
        break;
    }
    case proto::Msg::DownloadChunk: {
        const quint64 id = r.u64(), off = r.u64();
        size_t n = 0;
        const uint8_t* p = r.rest(n);
        if (!r.ok()) break;
        auto it = findDown(id);
        if (it == downs_.end() || !(*it)->file || off != (*it)->got) break;
        Down& d = **it;
        // A short write (disk full / I/O error) must not count as success: prevent the half file from being
        // moved over .dest and the activity opening corrupt content.
        if (d.file->write(reinterpret_cast<const char*>(p), qint64(n)) != qint64(n)) {
            const quint64 fid = d.id;
            const QString err = tr("Diske yazılamadı: %1").arg(d.file->errorString());
            proto::Writer w;
            w.u64(fid);
            send(proto::Msg::DownloadCancel, w.buf);
            d.file.reset();
            downs_.erase(it);
            emit downloadFailed(fid, err);
            pump();
            if (idle()) idle_.start();
            break;
        }
        d.got += n;
        if (progressClock_.elapsed() > 100) {
            progressClock_.restart();
            emit downloadProgress(id, d.size ? double(d.got) / double(d.size) : 1.0);
        }
        break;
    }
    case proto::Msg::DownloadDone: {
        const quint64 id = r.u64();
        auto it = findDown(id);
        if (it == downs_.end()) break;
        std::unique_ptr<Down> d = std::move(*it);
        downs_.erase(it);
        bool ok = d->file && d->got == d->size;
        if (d->file) d->file->close();
        if (ok) {
            QFile::remove(d->dest);
            ok = QFile::rename(d->dest + ".part", d->dest);
        }
        if (ok) {
            emit downloadProgress(id, 1.0);
            emit downloadFinished(id, d->dest);
        } else {
            if (d->file) QFile::remove(d->file->fileName());
            emit downloadFailed(id, tr("İndirme tamamlanamadı"));
        }
        pump();
        if (idle()) idle_.start();
        break;
    }
    case proto::Msg::DownloadError: {
        const quint64 id = r.u64();
        const QString why = QString::fromStdString(r.str());
        auto it = findDown(id);
        if (it == downs_.end()) break;
        if ((*it)->file) {
            (*it)->file->close();
            QFile::remove((*it)->file->fileName());
        }
        downs_.erase(it);
        emit downloadFailed(id, why);
        pump();
        if (idle()) idle_.start();
        break;
    }
    default:
        break;
    }
}
