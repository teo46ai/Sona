#include "FileTransferManager.h"
#include "FilePolicy.h"

#include "app/Settings.h"

#include <QCryptographicHash>
#include <QDesktopServices>
#include <QSet>
#include <QDateTime>
#include <QDir>
#include <QLocale>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QSslSocket>
#include <QUrl>
#include <QUuid>

namespace {
std::string u8(const QString& s) { return s.toUtf8().toStdString(); }
constexpr qint64 kMaxInFlight = 2 * 1024 * 1024;   // at most 2 MB in the send buffer
}

FileTransferManager::FileTransferManager(Settings* settings, QObject* parent)
    : QAbstractListModel(parent), settings_(settings) {
    tick_.setInterval(250);
    connect(&tick_, &QTimer::timeout, this, [this] {
        const double dt = speedClock_.isValid() ? speedClock_.restart() / 1000.0 : 0;
        bool any = false;
        for (auto& t : items_) {
            if (t->state != Active) { t->speed = 0; continue; }
            any = true;
            if (dt > 0) t->speed = t->speed * 0.6 + 0.4 * double(t->done - t->speedMark) / dt;
            t->speedMark = t->done;
        }
        if (!speedClock_.isValid()) speedClock_.start();
        if (dirty_ || any) {
            dirty_ = false;
            if (!items_.empty()) emit dataChanged(index(0), index(int(items_.size()) - 1));
            ++revision_;
            emit revisionChanged();
        }
        // ping: the server closes an idle file connection after 45 s
        if (ready_ && ++pingCounter_ % 40 == 0) {
            proto::Writer w;
            w.u64(0);
            send(proto::Msg::Ping, w.buf);
        }
    });
    tick_.start();

    reconnect_.setSingleShot(true);
    reconnect_.setInterval(3000);
    connect(&reconnect_, &QTimer::timeout, this, &FileTransferManager::connectSocket);
    registrySave_.setSingleShot(true);
    registrySave_.setInterval(800);
    connect(&registrySave_, &QTimer::timeout, this, &FileTransferManager::saveRegistry);
    loadRegistry();
    restore();
    QTimer::singleShot(8000, this, &FileTransferManager::cleanupPreviewCache);
}

void FileTransferManager::cleanupPreviewCache() {
    // Delete previews older than 60 days; if the total exceeds 768 MB, trim to 512 MB starting from the oldest.
    // A record of a deleted preview drops by itself on first use (file missing); the image is downloaded again if needed.
    constexpr qint64 kMax = 768ll << 20, kTarget = 512ll << 20;
    const QDateTime old = QDateTime::currentDateTime().addDays(-60);
    QFileInfoList files = QDir(previewDir()).entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Time | QDir::Reversed);
    qint64 total = 0;
    for (const QFileInfo& fi : std::as_const(files)) total += fi.size();
    const bool trimming = total > kMax;
    for (const QFileInfo& fi : std::as_const(files)) {   // en eskiden yeniye
        const bool tooOld = fi.lastModified() < old;
        const bool overBudget = trimming && total > kTarget;
        if (!tooOld && !overBudget) break;                // the rest are newer and within budget
        if (fi.fileName().endsWith(".part")) continue;   // download in progress
        if (QFile::remove(fi.absoluteFilePath())) total -= fi.size();
    }
}

FileTransferManager::~FileTransferManager() {
    persist();
    saveRegistry();
    if (sock_) sock_->abort();
}

// ------------------------------------------------------------------- model
int FileTransferManager::rowCount(const QModelIndex&) const { return int(items_.size()); }

QHash<int, QByteArray> FileTransferManager::roleNames() const {
    return {{IdRole, "transferId"}, {NameRole, "name"},       {SizeRole, "size"},     {DoneBytesRole, "doneBytes"},
            {ProgressRole, "progress"}, {SpeedRole, "speed"}, {StateRole, "state"},   {UploadRole, "isUpload"},
            {FileIdRole, "fileId"},     {LocalPathRole, "localPath"}, {ErrorRole, "error"}, {PreviewRole, "preview"}};
}

QVariant FileTransferManager::data(const QModelIndex& idx, int role) const {
    if (!idx.isValid() || idx.row() >= int(items_.size())) return {};
    const Transfer& t = *items_[size_t(idx.row())];
    switch (role) {
    case IdRole: return t.id;
    case NameRole: return t.name;
    case SizeRole: return double(t.size);
    case DoneBytesRole: return double(t.done);
    case ProgressRole: return t.size ? double(t.done) / double(t.size) : 0.0;
    case SpeedRole: return t.speed;
    case StateRole: return int(t.state);
    case UploadRole: return t.upload;
    case FileIdRole: return double(t.fileId);
    case LocalPathRole: return t.localPath;
    case ErrorRole: return t.error;
    case PreviewRole: return t.preview;
    default: return {};
    }
}

int FileTransferManager::rowOf(int id) const {
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i]->id == id) return int(i);
    return -1;
}

FileTransferManager::Transfer* FileTransferManager::find(int id) {
    const int r = rowOf(id);
    return r < 0 ? nullptr : items_[size_t(r)].get();
}

FileTransferManager::Transfer* FileTransferManager::findUpload(const QString& key) {
    for (auto& t : items_)
        if (t->upload && t->uploadKey == key) return t.get();
    return nullptr;
}

FileTransferManager::Transfer* FileTransferManager::findDownload(quint64 fileId) {
    for (auto& t : items_)
        if (!t->upload && t->fileId == fileId && t->state != Done && t->state != Failed) return t.get();
    return nullptr;
}

void FileTransferManager::touch(const Transfer&) { dirty_ = true; }

// ---------------------------------------------------------------- oturum
void FileTransferManager::setSession(const QString& host, quint16 port, quint32 userId, quint64 token,
                                     const QString& serverKey) {
    host_ = host;
    port_ = port;
    userId_ = userId;
    token_ = token;
    serverKey_ = serverKey;
    connectSocket();
}

void FileTransferManager::clearSession() {
    userId_ = 0;
    reconnect_.stop();
    ready_ = false;
    if (sock_) {
        sock_->disconnect(this);
        sock_->abort();
        sock_->deleteLater();
        sock_ = nullptr;
    }
    for (auto& t : items_) {
        t->begun = t->ready = false;
        t->file.reset();
        if (t->state == Active) t->state = Queued; // resume automatically on reconnect
    }
    dirty_ = true;
    persist();
}

void FileTransferManager::connectSocket() {
    if (!userId_ || host_.isEmpty()) return;
    if (sock_) {
        sock_->disconnect(this);
        sock_->abort();
        sock_->deleteLater();
    }
    ready_ = false;
    secured_ = false;
    buf_.clear();
    sock_ = sona::net::makeSocket(this);
    sock_->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    sock_->setReadBufferSize(8 * 1024 * 1024);
    connect(sock_, &QTcpSocket::readyRead, this, &FileTransferManager::onReadyRead);
    connect(sock_, &QTcpSocket::bytesWritten, this, [this] { pump(); });
    connect(sock_, &QSslSocket::encryptedBytesWritten, this, [this] { pump(); });
    auto lost = [this] {
        ready_ = false;
        for (auto& t : items_) {
            t->begun = t->ready = false;
            t->file.reset();
            if (t->state == Active) t->state = Queued;
        }
        dirty_ = true;
        if (userId_) reconnect_.start();
    };
    connect(sock_, &QTcpSocket::disconnected, this, lost);
    connect(sock_, &QTcpSocket::errorOccurred, this, [lost](QAbstractSocket::SocketError) { lost(); });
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
        [](const QString& why) { qWarning("dosya bağlantısı reddedildi: %s", qUtf8Printable(why)); });
}

void FileTransferManager::send(proto::Msg type, const std::vector<uint8_t>& payload) {
    if (!sock_ || !secured_ || sock_->state() != QAbstractSocket::ConnectedState) return;
    const auto f = proto::makeFrame(type, payload);
    sock_->write(reinterpret_cast<const char*>(f.data()), qint64(f.size()));
}

void FileTransferManager::onReadyRead() {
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

// ------------------------------------------------------------- protokol
void FileTransferManager::handleFrame(proto::Msg type, const uint8_t* data, size_t len) {
    proto::Reader r(data, len);
    switch (type) {
    case proto::Msg::FileHelloOk:
        ready_ = true;
        pump();
        break;
    case proto::Msg::UploadReady: {
        const QString key = QString::fromStdString(r.str());
        const quint64 offset = r.u64();
        Transfer* t = findUpload(key);
        if (!t || !r.ok()) break;
        t->done = offset;
        t->ready = true;
        touch(*t);
        pump();
        break;
    }
    case proto::Msg::UploadRejected: {
        const QString key = QString::fromStdString(r.str());
        const QString why = QString::fromStdString(r.str());
        if (Transfer* t = findUpload(key)) finish(*t, Failed, why);
        break;
    }
    case proto::Msg::UploadDone: {
        const QString key = QString::fromStdString(r.str());
        const quint64 fileId = r.u64();
        if (Transfer* t = findUpload(key)) {
            t->done = t->size;
            t->fileId = fileId;
            rememberLocal(fileId, t->localPath, t->name, t->size, false); // a file we uploaded ourselves is already here
            finish(*t, Done);
        }
        break;
    }
    case proto::Msg::DownloadInfo: {
        const quint64 id = r.u64();
        const quint64 size = r.u64();
        Transfer* t = findDownload(id);
        if (!t || !r.ok()) break;
        t->size = size;
        t->ready = true;
        t->file = std::make_unique<QFile>(t->localPath + ".part");
        if (!t->file->open(QIODevice::ReadWrite)) {
            finish(*t, Failed, tr("Dosya yazılamıyor: %1").arg(t->localPath));
            break;
        }
        t->file->resize(qint64(t->done)); // truncate after the resume point
        t->file->seek(qint64(t->done));
        touch(*t);
        break;
    }
    case proto::Msg::DownloadChunk: {
        const quint64 id = r.u64();
        const quint64 offset = r.u64();
        size_t n = 0;
        const uint8_t* d = r.rest(n);
        Transfer* t = findDownload(id);
        if (!t || !t->file || !r.ok()) break;
        if (offset < t->done) break;              // late chunk of the previous request
        if (offset > t->done) {
            // gap: sync the resume point with the server again (else the download sticks forever)
            proto::Writer w;
            w.u64(t->fileId);
            w.u64(t->done);
            send(proto::Msg::DownloadBegin, w.buf);
            break;
        }
        if (t->file->write(reinterpret_cast<const char*>(d), qint64(n)) != qint64(n)) {
            proto::Writer w;
            w.u64(t->fileId);
            send(proto::Msg::DownloadCancel, w.buf);
            finish(*t, Failed, tr("Diske yazılamadı (disk dolu olabilir)"));
            break;
        }
        t->done += n;
        bytesDown_ += quint64(n);
        touch(*t);
        break;
    }
    case proto::Msg::DownloadDone: {
        const quint64 id = r.u64();
        Transfer* t = findDownload(id);
        if (!t || !t->file) break;
        t->file->flush();
        const quint64 got = quint64(t->file->size());
        t->file->close();
        t->file.reset();
        if (got != t->size) {
            // short/long: do not save a broken file, download from the start
            QFile::remove(t->localPath + ".part");
            t->done = 0;
            finish(*t, Failed, tr("Dosya eksik indi, yeniden deneyin"));
            break;
        }
        QFile::remove(t->localPath);
        if (!QFile::rename(t->localPath + ".part", t->localPath)) {
            finish(*t, Failed, tr("Dosya kaydedilemedi (başka bir programda açık olabilir)"));
            break;
        }
        markDownloaded(t->localPath);
        const bool preview = t->preview;
        const QString name = t->name, path = t->localPath;
        const quint64 size = t->size;
        const QStringList saveTo = t->saveTo;
        const bool openAfter = t->openWhenDone;
        rememberLocal(id, path, name, size, preview);
        finish(*t, Done);   // if it is a preview the item is removed from the list: t is now invalid
        for (const QString& dest : saveTo) {   // "Save" was pressed while the preview was running
            if (copyInto(path, dest)) {
                rememberLocal(id, dest, name, size, false);
                if (openAfter) openChecked(dest);
                emit notify(tr("Kaydedildi: %1").arg(QFileInfo(dest).fileName()), false);
            } else {
                emit notify(tr("Kaydedilemedi: %1").arg(QDir::toNativeSeparators(dest)), true);
            }
        }
        if (!preview) {
            if (openAfter) openChecked(path);
            emit notify(tr("İndirildi: %1").arg(QFileInfo(path).fileName()), false);
        }
        ++revision_;
        emit revisionChanged();
        break;
    }
    case proto::Msg::DownloadError: {
        const quint64 id = r.u64();
        const QString why = QString::fromStdString(r.str());
        if (Transfer* t = findDownload(id)) {
            if (t->file) { t->file->close(); t->file.reset(); }
            if (!t->saveTo.isEmpty()) emit notify(tr("%1 kaydedilemedi: %2").arg(t->name, why), true);
            finish(*t, Failed, why);
        }
        break;
    }
    default:
        break;
    }
}

void FileTransferManager::finish(Transfer& t, State st, const QString& err) {
    t.state = st;
    t.error = err;
    t.begun = t.ready = false;
    t.file.reset();
    t.speed = 0;
    touch(t);
    persist();
    if (st == Failed && !t.preview) emit notify(tr("%1: %2").arg(t.name, err), true);
    // Preview downloads do not take space in the list
    if (t.preview && st == Done) {
        const int row = rowOf(t.id);
        if (row >= 0) {
            beginRemoveRows({}, row, row);
            items_.erase(items_.begin() + row);
            endRemoveRows();
            emit countChanged();
        }
    }
    ++revision_;
    emit revisionChanged();
    QTimer::singleShot(0, this, &FileTransferManager::pump);
}

// Queue: at once 1 upload + 1 download (+ previews)
void FileTransferManager::pump() {
    if (!ready_ || !sock_) return;
    bool uploadActive = false, downloadActive = false;
    for (auto& t : items_) {
        if (t->state != Active) continue;
        if (t->upload) uploadActive = true;
        else if (!t->preview) downloadActive = true;
    }
    for (auto& t : items_) {
        if (t->state != Queued) continue;
        if (t->upload && !uploadActive) { t->state = Active; uploadActive = true; touch(*t); }
        else if (!t->upload && (t->preview || !downloadActive)) {
            t->state = Active;
            if (!t->preview) downloadActive = true;
            touch(*t);
        }
    }
    for (auto& t : items_) {
        if (t->state != Active) continue;
        if (t->upload) {
            if (!t->begun) {
                t->begun = true;
                proto::Writer w;
                w.str(u8(t->uploadKey));
                w.str(u8(t->name));
                w.u64(t->size);
                w.u32(t->channelId);
                w.str(u8(t->dmTo));
                w.str(u8(t->caption));
                send(proto::Msg::UploadBegin, w.buf);
            } else if (t->ready) {
                pumpUpload(*t);
            }
        } else if (!t->begun) {
            t->begun = true;
            const QFileInfo part(t->localPath + ".part");
            t->done = part.exists() ? quint64(part.size()) : 0;
            proto::Writer w;
            w.u64(t->fileId);
            w.u64(t->done);
            send(proto::Msg::DownloadBegin, w.buf);
        }
    }
}

void FileTransferManager::pumpUpload(Transfer& t) {
    if (!t.file) {
        t.file = std::make_unique<QFile>(t.localPath);
        if (!t.file->open(QIODevice::ReadOnly)) {
            finish(t, Failed, tr("Dosya okunamıyor (taşınmış veya silinmiş olabilir)"));
            return;
        }
    }
    if (quint64(t.file->size()) != t.size) {
        finish(t, Failed, tr("Dosya yükleme sırasında değişti"));
        return;
    }
    QByteArray chunk;
    while (t.done < t.size && sock_->bytesToWrite() + sock_->encryptedBytesToWrite() < kMaxInFlight) {
        const qint64 n = qint64(std::min<quint64>(proto::kFileChunk, t.size - t.done));
        t.file->seek(qint64(t.done));
        chunk = t.file->read(n);
        if (chunk.size() != n) {
            finish(t, Failed, tr("Dosya okunamadı"));
            return;
        }
        proto::Writer w;
        w.buf.reserve(size_t(n) + 64);
        w.str(u8(t.uploadKey));
        w.u64(t.done);
        w.raw(chunk.constData(), size_t(n));
        send(proto::Msg::UploadChunk, w.buf);
        t.done += quint64(n);
        bytesUp_ += quint64(n);
        touch(t);
    }
}

// --------------------------------------------------------------- operations
void FileTransferManager::upload(const QString& pathOrUrl, quint32 channelId, const QString& dmTo,
                                 const QString& caption) {
    QString path = pathOrUrl.trimmed();
    if (path.startsWith("file:", Qt::CaseInsensitive)) path = QUrl(path).toLocalFile();
#ifdef _WIN32
    if (path.size() > 3 && path[0] == '/' && path[2] == ':') path = path.mid(1);
#endif
    const QFileInfo fi(path);
    // At reparse points such as OneDrive "on demand" files isFile() may mislead: try to open
    QFile probe(path);
    if (path.isEmpty() || fi.isDir() || !probe.open(QIODevice::ReadOnly)) {
        emit notify(path.isEmpty() ? tr("Dosya yolu alınamadı") : tr("Dosya açılamadı: %1").arg(QDir::toNativeSeparators(path)), true);
        return;
    }
    const qint64 probeSize = probe.size();
    probe.close();
    if (probeSize <= 0) {
        emit notify(tr("Boş dosya gönderilemez"), true);
        return;
    }
    if (probeSize > qint64(1024) * 1024 * 1024) {
        emit notify(tr("%1 çok büyük (en fazla 1 GB)").arg(fi.fileName()), true);
        return;
    }
    auto t = std::make_unique<Transfer>();
    t->id = nextId_++;
    t->upload = true;
    t->name = fi.fileName();
    t->size = quint64(probeSize);
    t->localPath = fi.absoluteFilePath();
    t->uploadKey = QUuid::createUuid().toString(QUuid::Id128);
    t->channelId = channelId;
    t->dmTo = dmTo;
    t->caption = caption;
    beginInsertRows({}, int(items_.size()), int(items_.size()));
    items_.push_back(std::move(t));
    endInsertRows();
    emit countChanged();
    persist();
    pump();
}

void FileTransferManager::download(quint64 fileId, const QString& name, quint64 size) {
    bool isPreview = false;
    const QString known = knownLocal(fileId, name, size, &isPreview);
    if (!known.isEmpty() && !isPreview) {
        showInFolder(fileId, name, size);
        return;
    }
    saveTo(fileId, name, size, uniquePath(downloadDir(), name));
}

bool FileTransferManager::copyInto(const QString& from, const QString& to) {
    if (QFileInfo(from).canonicalFilePath() == QFileInfo(to).canonicalFilePath() && QFile::exists(to)) return true;
    const QString tmp = to + ".part";
    QFile::remove(tmp);
    if (!QFile::copy(from, tmp)) return false;
    QFile::remove(to);   // the save window already confirmed overwriting
    if (!QFile::rename(tmp, to)) { QFile::remove(tmp); return false; }
    markDownloaded(to);
    return true;
}

void FileTransferManager::saveTo(quint64 fileId, const QString& name, quint64 size, const QString& destPathOrUrl) {
    QString dest = destPathOrUrl.trimmed();
    if (dest.startsWith("file:", Qt::CaseInsensitive)) dest = QUrl(dest).toLocalFile();
    if (dest.isEmpty()) return;
    QDir().mkpath(QFileInfo(dest).absolutePath());
    settings_->setValue("files/saveDir", QFileInfo(dest).absolutePath());

    // 1) If it already exists on disk/in the cache, copy without going to the server
    const QString known = knownLocal(fileId, name, size);
    if (!known.isEmpty()) {
        if (copyInto(known, dest)) {
            rememberLocal(fileId, dest, name, size, false);
            ++revision_;
            emit revisionChanged();
            emit notify(tr("Kaydedildi: %1").arg(QFileInfo(dest).fileName()), false);
        } else {
            emit notify(tr("Kaydedilemedi: %1").arg(QDir::toNativeSeparators(dest)), true);
        }
        return;
    }
    startDownload(fileId, name, size, dest, false, false);
}

void FileTransferManager::startDownload(quint64 fileId, const QString& name, quint64 size, const QString& dest,
                                        bool openWhenDone, bool fresh) {
    // If the same file is downloading now, do not start a second one (same stream would mix on the server side)
    if (Transfer* t = findDownload(fileId)) {
        if (t->preview) {
            if (!t->saveTo.contains(dest)) t->saveTo << dest;
            t->openWhenDone = t->openWhenDone || openWhenDone;
            emit notify(tr("Önizleme bitince kaydedilecek: %1").arg(QFileInfo(dest).fileName()), false);
        } else {
            t->openWhenDone = t->openWhenDone || openWhenDone;
            if (t->state == Paused || t->state == Failed) resume(t->id);
            else emit notify(tr("%1 zaten indiriliyor").arg(t->name), false);
        }
        return;
    }
    // Download to the chosen place (a .part file is kept beside it, resumes if interrupted)
    auto t = std::make_unique<Transfer>();
    t->id = nextId_++;
    t->upload = false;
    t->name = name;
    t->size = size;
    t->fileId = fileId;
    t->localPath = dest;
    t->openWhenDone = openWhenDone;
    // re-download or .part left from an old/different file: start over
    if (fresh || QFileInfo(dest + ".part").size() > qint64(size)) QFile::remove(dest + ".part");
    beginInsertRows({}, int(items_.size()), int(items_.size()));
    items_.push_back(std::move(t));
    endInsertRows();
    emit countChanged();
    persist();
    pump();
}

void FileTransferManager::openOrFetch(quint64 fileId, const QString& name, quint64 size) {
    bool isPreview = false;
    QString missing;
    const QString p = knownLocal(fileId, name, size, &isPreview, &missing);
    if (!p.isEmpty() && !isPreview && QFile::exists(p)) {
        openChecked(p);
        return;
    }
    if (!missing.isEmpty()) {
        emit notify(tr("%1 bilgisayarda yok, yeniden indirilip açılacak").arg(textutil::displayFileName(name)), false);
        QDir().mkpath(QFileInfo(missing).absolutePath());
        startDownload(fileId, name, size, missing, true, true);
        return;
    }
    if (!p.isEmpty()) {   // only a preview (image) exists: open it
        openChecked(p);
        return;
    }
    startDownload(fileId, name, size, uniquePath(downloadDir(), name), true, false);
}

void FileTransferManager::redownload(quint64 fileId, const QString& name, quint64 size) {
    bool isPreview = false;
    QString missing;
    const QString p = knownLocal(fileId, name, size, &isPreview, &missing);
    QString dest = !p.isEmpty() && !isPreview ? p : missing;
    if (dest.isEmpty()) dest = uniquePath(downloadDir(), name);
    QDir().mkpath(QFileInfo(dest).absolutePath());
    startDownload(fileId, name, size, dest, false, true);
}

double FileTransferManager::previewCacheSize() const {
    qint64 total = 0;
    const QFileInfoList files = QDir(previewDir()).entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : files) total += fi.size();
    return double(total);
}

void FileTransferManager::clearPreviewCache() {
    // do not touch the files of running preview downloads
    QSet<QString> busy;
    for (const auto& t : items_)
        if (t->preview && (t->state == Active || t->state == Queued)) busy << QFileInfo(t->localPath + ".part").fileName();
    const QFileInfoList files = QDir(previewDir()).entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : files)
        if (!busy.contains(fi.fileName())) QFile::remove(fi.absoluteFilePath());
    for (auto& le : registry_) {   // drop preview paths in records on the next check
        le.checkedMs = 0;
    }
    ++revision_;
    emit revisionChanged();
    emit notify(tr("Önbellek temizlendi"), false);
}

QString FileTransferManager::defaultSaveFolder() const {
    QString d = settings_->value("files/saveDir").toString();
    if (d.isEmpty() || !QFileInfo(d).isDir()) d = downloadDir();
    return QUrl::fromLocalFile(d).toString();
}

QString FileTransferManager::previewPath(quint64 fileId, const QString& name, quint64 size) const {
    // server + file number + size: equal numbers on different / reset servers do not collide
    const QString srv = QString::fromLatin1(QCryptographicHash::hash(serverKey_.toUtf8(), QCryptographicHash::Md5).toHex().left(10));
    return previewDir() + "/" + srv + "_" + QString::number(fileId) + "_" + QString::number(size) + "_" +
           QFileInfo(name).fileName();
}

void FileTransferManager::ensurePreview(quint64 fileId, const QString& name, quint64 size, bool force) {
    if (!isImage(name) || size == 0) return;
    if (size > (force ? 512ull : 30ull) * 1024 * 1024) return;
    if (!knownLocal(fileId, name, size).isEmpty() || findDownload(fileId)) return;
    for (size_t i = 0; i < items_.size(); ++i) {
        Transfer& t = *items_[i];
        if (t.upload || t.fileId != fileId || t.state != Failed || !t.preview) continue;
        if (!force) return;   // if the automatic preview failed once, do not force it again
        beginRemoveRows({}, int(i), int(i));   // the user clicked: retry
        items_.erase(items_.begin() + qsizetype(i));
        endRemoveRows();
        emit countChanged();
        break;
    }
    auto t = std::make_unique<Transfer>();
    t->id = nextId_++;
    t->upload = false;
    t->preview = true;
    t->name = name;
    t->size = size;
    t->fileId = fileId;
    QDir().mkpath(previewDir());
    t->localPath = previewPath(fileId, name, size);
    beginInsertRows({}, int(items_.size()), int(items_.size()));
    items_.push_back(std::move(t));
    endInsertRows();
    emit countChanged();
    pump();
}

void FileTransferManager::pause(int id) {
    Transfer* t = find(id);
    if (!t || (t->state != Active && t->state != Queued)) return;
    if (!t->upload && t->begun) {
        proto::Writer w;
        w.u64(t->fileId);
        send(proto::Msg::DownloadCancel, w.buf);
        if (t->file) { t->file->close(); t->file.reset(); }
    }
    t->state = Paused;
    t->begun = t->ready = false;
    t->file.reset();
    touch(*t);
    persist();
    pump();
}

void FileTransferManager::resume(int id) {
    Transfer* t = find(id);
    if (!t || (t->state != Paused && t->state != Failed)) return;
    t->state = Queued;
    t->error.clear();
    touch(*t);
    persist();
    pump();
}

void FileTransferManager::cancel(int id) {
    const int row = rowOf(id);
    if (row < 0) return;
    Transfer& t = *items_[size_t(row)];
    if (t.state != Done) {
        if (t.upload) {
            proto::Writer w;
            w.str(u8(t.uploadKey));
            send(proto::Msg::UploadCancel, w.buf);
        } else {
            if (t.begun) {
                proto::Writer w;
                w.u64(t.fileId);
                send(proto::Msg::DownloadCancel, w.buf);
            }
            t.file.reset();
            QFile::remove(t.localPath + ".part");
        }
    }
    beginRemoveRows({}, row, row);
    items_.erase(items_.begin() + row);
    endRemoveRows();
    emit countChanged();
    ++revision_;
    emit revisionChanged();
    persist();
    pump();
}

void FileTransferManager::clearFinished() {
    for (int i = int(items_.size()) - 1; i >= 0; --i) {
        if (items_[size_t(i)]->state == Done || items_[size_t(i)]->state == Failed) {
            beginRemoveRows({}, i, i);
            items_.erase(items_.begin() + i);
            endRemoveRows();
        }
    }
    emit countChanged();
    persist();
}

void FileTransferManager::openFile(quint64 fileId, const QString& name, quint64 size) {
    const QString p = knownLocal(fileId, name, size);
    if (p.isEmpty() || !QFile::exists(p)) {
        emit notify(tr("Dosya bu bilgisayarda bulunamadı (taşınmış ya da silinmiş olabilir)"), true);
        ++revision_;
        emit revisionChanged();
        return;
    }
    openChecked(p);
}

// AUD-CLIENT-001: an .exe/.bat/.lnk... sent by another user must not run directly on "open".
void FileTransferManager::openChecked(const QString& path) {
    if (sona::filepolicy::isRiskyFileName(path)) {
        emit notify(tr("Güvenlik: \"%1\" çalıştırılabilir bir dosya türü; doğrudan açılmadı. Klasörde gösteriliyor, "
                       "yalnızca güvendiğin kişiden geldiyse kendin çalıştır.").arg(textutil::displayFileName(QFileInfo(path).fileName())), true);
#ifdef _WIN32
        QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(path)});
#else
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void FileTransferManager::openLocalPath(const QString& path) {
    QString p = path.trimmed();
    if (p.startsWith("file:", Qt::CaseInsensitive)) p = QUrl(p).toLocalFile();
    if (p.isEmpty() || !QFile::exists(p)) return;
    openChecked(p);
}

// Windows: the downloaded file is marked as coming from the "Internet zone" (SmartScreen / Explorer warning). Silently skipped
// on non-NTFS volumes; the content does not change.
void FileTransferManager::markDownloaded(const QString& path) const {
#ifdef _WIN32
    QFile ads(path + QStringLiteral(":Zone.Identifier"));
    if (ads.open(QIODevice::WriteOnly)) ads.write("[ZoneTransfer]\r\nZoneId=3\r\n");
#else
    Q_UNUSED(path)
#endif
}

void FileTransferManager::showInFolder(quint64 fileId, const QString& name, quint64 size) {
    const QString p = knownLocal(fileId, name, size);
    if (p.isEmpty() || !QFile::exists(p)) {
        emit notify(tr("Dosya bu bilgisayarda bulunamadı (taşınmış ya da silinmiş olabilir)"), true);
        ++revision_;
        emit revisionChanged();
        return;
    }
#ifdef _WIN32
    QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(p)});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(p).absolutePath()));
#endif
}

QVariantMap FileTransferManager::fileState(quint64 fileId, const QString& name, quint64 size) {
    QVariantMap m;
    for (const auto& t : items_) {
        if (t->upload || t->fileId != fileId || !t->preview) continue;
        m["previewing"] = t->state == Active || t->state == Queued;
        m["previewFailed"] = t->state == Failed;
        m["previewProgress"] = t->size ? double(t->done) / double(t->size) : 0.0;
        m["pendingSave"] = !t->saveTo.isEmpty();
    }
    bool isPreview = false;
    QString missing;
    const QString p = knownLocal(fileId, name, size, &isPreview, &missing);
    if (!p.isEmpty()) {
        m["localPath"] = QUrl::fromLocalFile(p).toString();
        m["isPreview"] = isPreview;
    }
    if (!missing.isEmpty()) m["missing"] = true;   // it had been saved but was deleted from the computer
    for (const auto& t : items_) {
        if (t->upload || t->fileId != fileId || t->preview) continue;
        if (t->state == Done) continue;
        m["state"] = int(t->state);
        m["progress"] = t->size ? double(t->done) / double(t->size) : 0.0;
        m["id"] = t->id;
        m["error"] = t->error;
        return m;
    }
    m["state"] = p.isEmpty() ? -1 : int(Done);   // -1: not downloaded
    return m;
}

bool FileTransferManager::isImage(const QString& name) {
    const QString ext = QFileInfo(name).suffix().toLower();
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" || ext == "webp" || ext == "bmp";
}

QString FileTransferManager::formatSize(double b) {
    if (b < 1024) return QString::number(qint64(b)) + " B";
    if (b < 1024 * 1024) return QLocale().toString(b / 1024, 'f', 1) + " KB";
    if (b < 1024.0 * 1024 * 1024) return QLocale().toString(b / 1048576, 'f', 1) + " MB";
    return QLocale().toString(b / 1073741824, 'f', 2) + " GB";
}

// --------------------------------------------------------- persistence
QString FileTransferManager::downloadDir() const {
    QString d = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (d.isEmpty()) d = QDir::homePath();
    d += "/Sona";
    QDir().mkpath(d);
    return d;
}

QString FileTransferManager::previewDir() const {
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/previews";
}

QString FileTransferManager::uniquePath(const QString& dir, const QString& name) const {
    const QFileInfo fi(sona::filepolicy::safeLocalFileName(QFileInfo(name).fileName()));   // device name / ADS (AUD-CLIENT-002)
    QString base = fi.completeBaseName(), ext = fi.suffix();
    if (base.isEmpty()) base = "dosya";
    QString p = dir + "/" + fi.fileName();
    for (int i = 2; QFile::exists(p) || QFile::exists(p + ".part"); ++i)
        p = dir + "/" + base + " (" + QString::number(i) + ")" + (ext.isEmpty() ? "" : "." + ext);
    return p;
}

// ------------------------------------------------------------ local copy records
void FileTransferManager::loadRegistry() {
    const QJsonObject o = QJsonDocument::fromJson(settings_->value("files/registry").toString().toUtf8()).object();
    for (auto it = o.begin(); it != o.end(); ++it) {
        const QJsonObject e = it.value().toObject();
        LocalEntry le;
        le.saved = e["s"].toString();
        le.preview = e["p"].toString();
        le.name = e["n"].toString();
        le.size = quint64(e["z"].toDouble());
        // record verified by name+size: the path is remembered even if the file is deleted (re-download to the same place)
        le.verified = e["v"].toBool() && !le.name.isEmpty() && le.size > 0;
        registry_.insert(it.key(), le);
    }
    // 2.5 and earlier: path only (no name/size) — the size is verified with the message size on first use
    const QVariantMap old = settings_->value("files/local").toMap();
    if (!old.isEmpty()) {
        const QString pdir = previewDir();
        for (auto it = old.begin(); it != old.end(); ++it) {
            if (registry_.contains(it.key())) continue;
            LocalEntry le;
            const QString path = it.value().toString();
            (path.startsWith(pdir) ? le.preview : le.saved) = path;
            registry_.insert(it.key(), le);
        }
        settings_->setValue("files/local", QVariant());
        saveRegistrySoon();
    }
}

void FileTransferManager::saveRegistrySoon() { registrySave_.start(); }

void FileTransferManager::saveRegistry() {
    registrySave_.stop();
    QJsonObject o;
    for (auto it = registry_.cbegin(); it != registry_.cend(); ++it) {
        const LocalEntry& le = it.value();
        if (le.saved.isEmpty() && le.preview.isEmpty()) continue;
        QJsonObject e;
        if (!le.saved.isEmpty()) e["s"] = le.saved;
        if (!le.preview.isEmpty()) e["p"] = le.preview;
        if (!le.name.isEmpty()) e["n"] = le.name;
        if (le.size) e["z"] = double(le.size);
        if (le.verified) e["v"] = true;
        o.insert(it.key(), e);
    }
    settings_->setValue("files/registry", QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

QString FileTransferManager::knownLocal(quint64 fileId, const QString& name, quint64 size, bool* isPreview,
                                        QString* missingSaved) {
    if (isPreview) *isPreview = false;
    auto it = registry_.find(regKey(fileId));
    if (it == registry_.end()) return {};
    LocalEntry& le = it.value();
    // Does the record belong to another file? (if the server was reset the same number means a different file)
    const bool nameClash = !name.isEmpty() && !le.name.isEmpty() && le.name != name;
    const bool sizeClash = size && le.size && le.size != size;
    if (nameClash || sizeClash) {
        registry_.erase(it);
        saveRegistrySoon();
        return {};
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!le.verified || now - le.checkedMs > 2000) {
        le.checkedMs = now;
        const quint64 want = size ? size : le.size;
        // 0: not on disk, 1: present and size matches, 2: present but size differs
        auto state = [want](const QString& p) {
            if (p.isEmpty()) return 0;
            const QFileInfo fi(p);
            if (!fi.exists() || !fi.isFile()) return 0;
            return want == 0 || quint64(fi.size()) == want ? 1 : 2;
        };
        bool changed = false;
        const int ss = state(le.saved);
        if (!le.verified && ss != 1 && !le.saved.isEmpty()) {
            le.saved.clear();   // unverified old record (another file or none): forget
            changed = true;
        }
        // the user may have edited the verified copy (size changed): still count it as their file
        le.savedExists = !le.saved.isEmpty() && (ss == 1 || (ss == 2 && le.verified));
        if (!le.preview.isEmpty() && state(le.preview) != 1) { le.preview.clear(); changed = true; }
        if (le.saved.isEmpty() && le.preview.isEmpty()) {
            registry_.erase(it);
            saveRegistrySoon();
            return {};
        }
        if (size && !le.size) { le.size = size; changed = true; }
        if (!name.isEmpty() && le.name.isEmpty()) { le.name = name; changed = true; }
        if (!le.verified) le.verified = (size != 0 || le.size != 0) && (le.savedExists || !le.preview.isEmpty());
        if (changed) saveRegistrySoon();
    }
    if (le.savedExists) return le.saved;
    if (missingSaved && !le.saved.isEmpty()) *missingSaved = le.saved;
    if (le.preview.isEmpty()) return {};
    if (isPreview) *isPreview = true;
    return le.preview;
}

void FileTransferManager::rememberLocal(quint64 fileId, const QString& path, const QString& name, quint64 size,
                                        bool preview) {
    LocalEntry& le = registry_[regKey(fileId)];
    if (!le.name.isEmpty() && !name.isEmpty() && le.name != name) le = LocalEntry{};   // old, another file
    if (le.size && size && le.size != size) le = LocalEntry{};
    (preview ? le.preview : le.saved) = path;
    if (!preview) le.savedExists = true;
    if (!name.isEmpty()) le.name = name;
    if (size) le.size = size;
    le.verified = true;
    le.checkedMs = QDateTime::currentMSecsSinceEpoch();
    saveRegistrySoon();
}

void FileTransferManager::persist() {
    QJsonArray arr;
    for (const auto& t : items_) {
        if (t->preview || t->state == Done) continue;
        QJsonObject o;
        o["upload"] = t->upload;
        o["name"] = t->name;
        o["size"] = double(t->size);
        o["path"] = t->localPath;
        o["fileId"] = double(t->fileId);
        o["key"] = t->uploadKey;
        o["channel"] = double(t->channelId);
        o["dmTo"] = t->dmTo;
        o["caption"] = t->caption;
        o["paused"] = t->state == Paused;
        o["failed"] = t->state == Failed;
        o["error"] = t->error;
        arr.append(o);
    }
    settings_->setValue("transfers/pending", QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
}

void FileTransferManager::restore() {
    const QJsonArray arr =
        QJsonDocument::fromJson(settings_->value("transfers/pending").toString().toUtf8()).array();
    for (const auto& v : arr) {
        const QJsonObject o = v.toObject();
        auto t = std::make_unique<Transfer>();
        t->id = nextId_++;
        t->upload = o["upload"].toBool();
        t->name = o["name"].toString();
        t->size = quint64(o["size"].toDouble());
        t->localPath = o["path"].toString();
        t->fileId = quint64(o["fileId"].toDouble());
        t->uploadKey = o["key"].toString();
        t->channelId = quint32(o["channel"].toDouble());
        t->dmTo = o["dmTo"].toString();
        t->caption = o["caption"].toString();
        t->state = o["failed"].toBool() ? Failed : o["paused"].toBool() ? Paused : Queued;
        t->error = o["error"].toString();
        if (!t->upload) {
            const QFileInfo part(t->localPath + ".part");
            t->done = part.exists() ? quint64(part.size()) : 0;
        }
        items_.push_back(std::move(t));
    }
}
