#include "AdminController.h"

#include "../net/ControlClient.h"

#include "ActivityFiles.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUuid>

#include <array>

namespace {
// Package pre-check with the same limits as the server validator (server/src/PluginPackage.h): for an early, clear error.
constexpr int kMaxFiles = 256;
constexpr qint64 kMaxFile = 8ll << 20, kMaxTotal = 32ll << 20, kMaxArchive = 40ll << 20;

quint32 crc32(const QByteArray& d) {
    static const auto table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    quint32 c = ~0u;
    for (char ch : d) c = table[(c ^ quint8(ch)) & 0xFF] ^ (c >> 8);
    return ~c;
}
void le16(QByteArray& b, quint16 v) { b.append(char(v & 0xFF)); b.append(char(v >> 8)); }
void le32(QByteArray& b, quint32 v) { for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xFF)); }

bool safeName(const QString& rel) {
    for (QChar c : rel) {
        const ushort u = c.unicode();
        if (u < 0x20 || u > 0x7E || QStringLiteral("\\:*?\"<>|").contains(c)) return false;
    }
    return !rel.isEmpty() && rel.size() <= 160;
}

// Writes a package folder into an uncompressed ZIP ("<folder>/<relative path>"); hidden files skipped. Returns the error text.
QString zipFolder(const QString& dir, const QString& out) {
    const QString root = QFileInfo(dir).fileName();
    if (!QFileInfo::exists(dir + "/activity.conf")) return QObject::tr("Seçilen klasörde activity.conf yok (SDK paket klasörünü seçin)");
    QFile f(out);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QObject::tr("Geçici paket dosyası yazılamadı");
    QByteArray central;
    int count = 0;
    qint64 total = 0;
    QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString rel = QDir(dir).relativeFilePath(path);
        if (rel.startsWith('.') || rel.contains("/.")) continue;
        if (QFileInfo(path).isSymLink()) return QObject::tr("Pakette sembolik bağ var: %1").arg(rel);
        if (!safeName(rel)) return QObject::tr("Dosya adı desteklenmiyor (yalnız ASCII): %1").arg(rel);
        QFile in(path);
        if (in.size() > kMaxFile) return QObject::tr("Dosya 8 MB sınırını aşıyor: %1").arg(rel);
        if (++count > kMaxFiles || (total += in.size()) > kMaxTotal) return QObject::tr("Paket sınırı aşıldı (256 dosya / 32 MB)");
        if (!in.open(QIODevice::ReadOnly)) return QObject::tr("Dosya okunamadı: %1").arg(rel);
        const QByteArray data = in.readAll();
        const QByteArray name = (root + "/" + rel).toLatin1();
        const quint32 crc = crc32(data), off = quint32(f.pos());
        QByteArray h;
        le32(h, 0x04034b50); le16(h, 20); le16(h, 0); le16(h, 0); le16(h, 0); le16(h, 0x21);
        le32(h, crc); le32(h, quint32(data.size())); le32(h, quint32(data.size())); le16(h, quint16(name.size())); le16(h, 0);
        f.write(h + name);
        f.write(data);
        le32(central, 0x02014b50); le16(central, 20); le16(central, 20); le16(central, 0); le16(central, 0); le16(central, 0);
        le16(central, 0x21); le32(central, crc); le32(central, quint32(data.size())); le32(central, quint32(data.size()));
        le16(central, quint16(name.size())); le16(central, 0); le16(central, 0); le16(central, 0); le16(central, 0);
        le32(central, 0); le32(central, off);
        central += name;
    }
    if (count == 0) return QObject::tr("Klasörde dosya yok");
    const quint32 cdOff = quint32(f.pos());
    QByteArray e;
    le32(e, 0x06054b50); le16(e, 0); le16(e, 0); le16(e, quint16(count)); le16(e, quint16(count));
    le32(e, quint32(central.size())); le32(e, cdOff); le16(e, 0);
    f.write(central + e);
    return f.error() == QFileDevice::NoError ? QString() : QObject::tr("Geçici paket dosyası yazılamadı");
}
}  // namespace

AdminController::AdminController(ControlClient* control, QObject* parent) : QObject(parent), control_(control) {
    connect(control_, &ControlClient::adminState, this, [this](bool in, const QString& name, const QString& role, const QString& note) {
        const bool was = loggedIn_;
        const bool wasPending = loginPending_;
        loggedIn_ = in;
        name_ = in ? name : QString();
        role_ = in ? role : QString();
        loginPending_ = false;
        emit stateChanged();
        if (!in && wasPending) emit loginFailed(note);
        else if (!in && was) emit revoked(note);
    });
    connect(control_, &ControlClient::adminResult, this,
            [this](quint32 id, bool ok, const QString& msg, const QVariantList& rows) { emit finished(int(id), ok, msg, rows); });
    connect(control_, &ControlClient::disconnected, this, [this] { reset(); });
}

void AdminController::login(const QString& name, const QString& password) {
    if (loginPending_ || !control_->isConnected()) return;
    const QString n = name.trimmed();
    if (n.isEmpty() || password.isEmpty()) { emit loginFailed(tr("Yönetici adı ve parolayı gir")); return; }
    loginPending_ = true;
    const quint32 attempt = ++loginAttempt_;
    emit stateChanged();
    control_->adminLogin(n, password);   // the password is not kept here
    // An old server (before the admin panel) leaves the unknown message unanswered: sign-in must not wait forever
    QTimer::singleShot(10000, this, [this, attempt] {
        if (!loginPending_ || attempt != loginAttempt_) return;
        loginPending_ = false;
        emit stateChanged();
        emit loginFailed(tr("Sunucu yanıt vermedi. Bu sunucu Admin Panelini desteklemiyor olabilir (eski sürüm)."));
    });
}

void AdminController::logout() {
    if (!loggedIn_) return;
    control_->adminLogout();
}

int AdminController::call(const QString& op, const QVariantMap& args) {
    if (!loggedIn_ || !control_->isConnected()) return 0;
    const quint32 id = nextId_++;
    control_->adminRequest(id, op, args);
    return int(id);
}

void AdminController::setFiles(ActivityFiles* files) {
    files_ = files;
    if (!files_) return;
    connect(files_, &ActivityFiles::uploadProgress, this, [this](int tag, double f) {
        if (tag != pkgTag_) return;
        pkgProgress_ = f;
        emit packageProgressChanged();
    });
    connect(files_, &ActivityFiles::uploadFinished, this, [this](int tag, quint64) {
        if (tag != pkgTag_) return;
        endPackage();
        emit packageUploaded();
    });
    connect(files_, &ActivityFiles::uploadFailed, this, [this](int tag, const QString& err) {
        if (tag != pkgTag_) return;
        endPackage();
        emit packageUploadFailed(err);
    });
}

QString AdminController::uploadPackage(const QString& pathOrUrl) {
    if (!files_) return tr("Dosya aktarımı hazır değil");
    if (!loggedIn_ || role_ != QLatin1String("owner")) return tr("Eklenti yüklemek için 'owner' yönetici oturumu gerekir");
    if (pkgTag_) return tr("Bir paket zaten yükleniyor");
    const QUrl u(pathOrUrl);
    const QString path = u.isLocalFile() ? u.toLocalFile() : pathOrUrl;
    const QFileInfo fi(path);
    QString file = path;
    if (fi.isDir()) {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/sona-pkg-" +
                            QUuid::createUuid().toString(QUuid::Id128).left(12);
        QDir().mkpath(dir);
        file = dir + "/" + fi.fileName() + ".zip";
        const QString err = zipFolder(fi.absoluteFilePath(), file);
        if (!err.isEmpty()) { QDir(dir).removeRecursively(); return err; }
        pkgTemp_ = dir;
    } else if (!fi.isFile() || fi.suffix().compare("zip", Qt::CaseInsensitive) != 0) {
        return tr("Paket klasörünü ya da onun .zip arşivini seçin");
    }
    if (QFileInfo(file).size() > kMaxArchive) { endPackage(); return tr("Paket çok büyük (en çok 40 MB)"); }
    pkgProgress_ = 0;
    emit packageProgressChanged();
    pkgTag_ = files_->upload(file, QString(), QStringLiteral("#eklenti"));
    return {};
}

void AdminController::cancelPackageUpload() {
    if (!pkgTag_ || !files_) return;
    files_->cancelUpload(pkgTag_);
    endPackage();
    emit packageUploadFailed(tr("Yükleme iptal edildi"));
}

void AdminController::endPackage() {
    pkgTag_ = 0;
    pkgProgress_ = -1;
    if (!pkgTemp_.isEmpty()) QDir(pkgTemp_).removeRecursively();
    pkgTemp_.clear();
    emit packageProgressChanged();
}

void AdminController::reset() {
    if (pkgTag_) cancelPackageUpload();   // an administrator session belongs to this connection only
    const bool was = loggedIn_ || loginPending_;
    loggedIn_ = loginPending_ = false;
    name_.clear();
    role_.clear();
    if (was) emit stateChanged();
}
