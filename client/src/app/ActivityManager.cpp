#include "ActivityManager.h"

#include <QUuid>

#include "AppController.h"
#include "ActivityFiles.h"
#include "ActivityHost.h"
#include "ImageProviders.h"
#include "Settings.h"
#include "ActivityPackage.h"
#include "../net/ControlClient.h"
#include "Protocol.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QMutex>
#include <QQuickWindow>
#include <QSettings>
#include <QSoundEffect>
#include <algorithm>
#include <QDirIterator>
#include <QFileInfo>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQmlEngine>
#include <QQuickItem>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QSet>
#include <QUrl>

namespace {
constexpr int kWindow = 4;                  // chunks requested at once (4 x 128 KB)
constexpr int kMaxPending = 256;            // events buffered while the view loads
constexpr int kStallMs = 20000;

std::string u8(const QString& s) { return s.toStdString(); }
QString qs(const std::string& s) { return QString::fromStdString(s); }

// ---- activity console: QML warnings/errors and console.log output
// Messages coming from activity files (address starting with the cache/test folder) go to the console in the tile.
QtMessageHandler g_prevHandler = nullptr;
ActivityManager* g_mgr = nullptr;
QMutex g_baseMutex;
QString g_logBase;   // e.g. file:///C:/Users/.../activities/xox/1a2b3c/

void activityMessageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    if (g_prevHandler) g_prevHandler(type, ctx, msg);
    QString base;
    {
        QMutexLocker lk(&g_baseMutex);
        base = g_logBase;
    }
    if (base.isEmpty() || !g_mgr) return;
    const QString file = ctx.file ? QString::fromUtf8(ctx.file) : QString();
    const bool fromFile = file.startsWith(base);
    if (!fromFile && !msg.contains(base)) return;
    QString text = msg;
    text.replace(base, QString());
    if (fromFile && !msg.contains(base)) text = QString("%1:%2: %3").arg(file.mid(base.size())).arg(ctx.line).arg(msg);
    const int level = (type == QtDebugMsg || type == QtInfoMsg) ? 0 : type == QtWarningMsg ? 1 : 2;
    QMetaObject::invokeMethod(g_mgr, [level, text] { if (g_mgr) g_mgr->addConsole(level, text); }, Qt::QueuedConnection);
}

void setLogBase(const QString& b) {
    QMutexLocker lk(&g_baseMutex);
    g_logBase = b;
}

QString normalizeIcon(const QString& icon) {
    if (icon.isEmpty()) return QStringLiteral("preset:gamepad");
    if (icon.startsWith("preset:") || icon.startsWith("emoji:")) return icon;
    for (const QChar c : icon)
        if (c.unicode() > 0x7f) return "emoji:" + icon;
    return "preset:" + icon;
}
}  // namespace

// =============================================================================
//  ActivityAppProxy
// =============================================================================
ActivityAppProxy::ActivityAppProxy(AppController* app, QObject* parent) : QObject(parent), app_(app) {
    connect(app_, &AppController::imagesChanged, this, &ActivityAppProxy::imagesChanged);
}
int ActivityAppProxy::imagesRevision() const { return app_->imagesRevision(); }
QString ActivityAppProxy::profileUrl(const QString& name, int kind, const QString& descriptor, int revision) {
    return app_->profileUrl(name, kind, descriptor, revision);
}
QString ActivityAppProxy::avatarFor(const QString& name) const { return app_->avatarFor(name); }

// =============================================================================
//  ActivityApi
// =============================================================================
ActivityApi::ActivityApi(ActivityManager* mgr) : QObject(mgr), m_(mgr) {}

QString ActivityApi::id() const { return m_->id_; }
QString ActivityApi::name() const { return m_->name_; }
QString ActivityApi::version() const { return m_->mVersion_; }
QString ActivityApi::me() const {
    // use the spelling in the participant list (the name shown on the server), else the sign-in name
    for (const QString& p : m_->participants_)
        if (m_->isMe(p)) return p;
    return m_->me();
}
QString ActivityApi::host() const { return m_->host_; }
bool ActivityApi::isHost() const { return m_->isMe(m_->host_); }
QString ActivityApi::starter() const { return m_->starter_; }
QStringList ActivityApi::participants() const { return m_->participants_; }
int ActivityApi::maxPlayers() const { return m_->maxPlayers_; }
QString ActivityApi::baseUrl() const { return QUrl::fromLocalFile(m_->loadDir_ + "/").toString(); }
bool ActivityApi::visible() const { return m_->viewVisible(); }
bool ActivityApi::testMode() const { return m_->local_; }
double ActivityApi::now() const { return double(m_->control_->serverTimeMs()); }
QString ActivityApi::fileUrl(const QString& path) const {
    return ActivityManager::safeRel(path) ? QUrl::fromLocalFile(m_->loadDir_ + "/" + path).toString() : QString();
}

QString ActivityApi::readText(const QString& path) const {
    if (!ActivityManager::safeRel(path)) { m_->addConsole(2, tr("readText: geçersiz yol: %1").arg(path)); return {}; }
    QFile f(m_->loadDir_ + "/" + path);
    if (f.size() > (8 << 20) || !f.open(QIODevice::ReadOnly)) { m_->addConsole(2, tr("readText: okunamadı: %1").arg(path)); return {}; }
    return QString::fromUtf8(f.readAll());
}

QVariant ActivityApi::readJson(const QString& path) const {
    const QString text = readText(path);
    if (text.isEmpty()) return {};
    QJsonParseError err;
    const QJsonDocument d = QJsonDocument::fromJson(text.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError) {
        m_->addConsole(2, tr("readJson: %1 (konum %2): %3").arg(path).arg(err.offset).arg(err.errorString()));
        return {};
    }
    return d.toVariant();
}

static QSettings& localStore() {
    static QSettings st(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Etkinlikler");
    return st;
}
QStringList ActivityApi::capabilities() const {
    QStringList out;
    const std::pair<unsigned, const char*> all[] = {{actpkg::CapState, "state"}, {actpkg::CapEvents, "events"},
        {actpkg::CapFiles, "files"}, {actpkg::CapStorage, "storage"}, {actpkg::CapNotify, "notify"}};
    for (const auto& [bit, name] : all)
        if (m_->caps_ & bit) out << QString::fromLatin1(name);
    return out;
}

bool ActivityApi::allowed(unsigned cap, const char* what) const {
    if (m_->caps_ & cap) return true;
    if (!(warned_ & cap)) {   // once per capability
        warned_ |= cap;
        m_->addConsole(2, tr("%1: activity.conf 'capabilities' bu yeteneği istemiyor").arg(QString::fromLatin1(what)));
    }
    return false;
}

// The server silently drops above 60/s per person: the client applies the same limit with a sliding window and says so
bool ActivityApi::takeToken() {
    if (!clock_.isValid()) clock_.start();
    const qint64 now = clock_.elapsed();
    while (!sent_.isEmpty() && now - sent_.first() > 1050) sent_.removeFirst();
    if (sent_.size() >= 60) {
        QMetaObject::invokeMethod(this, [this] { emit limited(); }, Qt::QueuedConnection);
        return false;
    }
    sent_.append(now);
    return true;
}

bool ActivityApi::saveLocal(const QString& key, const QVariant& value) {
    if (!allowed(actpkg::CapStorage, "saveLocal") || key.isEmpty() || key.size() > 128) return false;
    const QString enc = ActivityManager::encode(value);
    QSettings& st = localStore();
    const QString full = m_->id_ + "/" + key;
    st.beginGroup(m_->id_);
    const QStringList keys = st.allKeys();
    qint64 bytes = enc.toUtf8().size() + key.size();
    for (const QString& k : keys)
        if (k != key) bytes += st.value(k).toString().toUtf8().size() + k.size();
    st.endGroup();
    if ((keys.size() >= 256 && !st.contains(full)) || bytes > 256 * 1024) {
        m_->addConsole(2, tr("saveLocal: kota doldu (256 anahtar, 256 KB)"));
        return false;
    }
    st.setValue(full, enc);
    st.sync();
    if (st.status() != QSettings::NoError) {
        m_->addConsole(2, tr("saveLocal: diske yazılamadı"));
        return false;
    }
    return true;
}
QVariant ActivityApi::loadLocal(const QString& key, const QVariant& fallback) const {
    if (!allowed(actpkg::CapStorage, "loadLocal")) return fallback;
    const QVariant v = localStore().value(m_->id_ + "/" + key);
    return v.isValid() ? ActivityManager::decode(v.toString()) : fallback;
}
void ActivityApi::log(const QString& text) { m_->addConsole(0, text.left(2000)); }

bool ActivityApi::playSound(const QString& path) {
    if (!ActivityManager::safeRel(path) || !path.endsWith(".wav", Qt::CaseInsensitive)) return false;
    const QString file = m_->loadDir_ + "/" + path;
    if (!QFile::exists(file)) return false;
    QSoundEffect* s = sounds_.value(path);
    if (!s) {
        if (sounds_.size() >= 16) return false;
        s = new QSoundEffect(this);
        s->setSource(QUrl::fromLocalFile(file));
        sounds_.insert(path, s);
    }
    s->play();
    return true;
}

int ActivityApi::pickAndUpload(const QVariantMap& options) {
    if (!allowed(actpkg::CapFiles, "pickAndUpload") || !m_->joined_) return 0;
    const int tag = m_->nextPickTag_++;
    m_->pendingPick_.insert(tag, options.value("convert").toString());
    QStringList filters = options.value("filters").toStringList();
    if (filters.isEmpty()) filters << tr("Tüm dosyalar (*)");
    // test aid: with TELSIZ_PICKFILE set that file counts as chosen without opening the picker
    if (const QString auto_ = qEnvironmentVariable("TELSIZ_PICKFILE"); !auto_.isEmpty()) {
        QTimer::singleShot(300, m_, [m = m_, tag, auto_] { m->filePicked(tag, auto_); });
        return tag;
    }
    m_->openPicker(tag, options.value("title", tr("Dosya seç")).toString(), filters);
    return tag;
}

void ActivityApi::downloadFile(double fileId) {
    if (!allowed(actpkg::CapFiles, "downloadFile")) {
        QMetaObject::invokeMethod(this, [this, fileId] { emit downloadFailed(fileId, tr("Yetenek yok: files")); },
                                  Qt::QueuedConnection);
        return;
    }
    const quint64 id = quint64(fileId);
    auto it = m_->localFiles_.constFind(id);
    if (it != m_->localFiles_.constEnd() && QFile::exists(it.value())) {
        const QString url = QUrl::fromLocalFile(it.value()).toString();
        QMetaObject::invokeMethod(this, [this, fileId, url] { emit fileReady(fileId, url); }, Qt::QueuedConnection);
        return;
    }
    if (m_->local_ || !m_->afiles_->hasSession()) {
        QMetaObject::invokeMethod(this, [this, fileId] { emit downloadFailed(fileId, tr("Sunucuya bağlı değil")); },
                                  Qt::QueuedConnection);
        return;
    }
    m_->afiles_->download(id, m_->sessionFilesDir() + "/" + QString::number(id));
}

QString ActivityApi::localFileUrl(double fileId) const {
    const QString p = m_->localFiles_.value(quint64(fileId));
    return !p.isEmpty() && QFile::exists(p) ? QUrl::fromLocalFile(p).toString() : QString();
}

void ActivityApi::deleteFile(double fileId) {
    if (!allowed(actpkg::CapFiles, "deleteFile") || !m_->joined_) return;
    if (m_->local_) {   // test: remove from local state only
        m_->localSet("_dosya/" + QString::number(quint64(fileId)), QString());
        return;
    }
    proto::Writer w;
    w.u64(quint64(fileId));
    m_->control_->send(proto::Msg::ActivityDeleteFile, w.buf);
}

bool ActivityApi::removePrefix(const QString& prefix) {
    if (!allowed(actpkg::CapState, "removePrefix") || !m_->joined_ || prefix.isEmpty() || prefix.startsWith('_') ||
        !takeToken())
        return false;
    if (m_->local_) {
        for (const QString& k : m_->state_.keys())
            if (k.startsWith(prefix)) m_->localSet(k, QString());
        return true;
    }
    m_->sendStr(int(proto::Msg::ActivityClearPrefix), {prefix});
    return true;
}
bool ActivityApi::isMe(const QString& name) const { return m_->isMe(name); }
QString ActivityApi::avatarFor(const QString& name) const { return m_->app_->avatarFor(name); }

QVariantMap ActivityApi::store() const {
    QVariantMap out;
    for (auto it = m_->decoded_.constBegin(); it != m_->decoded_.constEnd(); ++it) out.insert(it.key(), it.value());
    return out;
}

QVariant ActivityApi::get(const QString& key, const QVariant& fallback) const {
    auto it = m_->decoded_.constFind(key);
    return it == m_->decoded_.constEnd() ? fallback : it.value();
}

QStringList ActivityApi::keys(const QString& prefix) const {
    QStringList out;
    for (auto it = m_->state_.constBegin(); it != m_->state_.constEnd(); ++it)
        if (prefix.isEmpty() || it.key().startsWith(prefix)) out << it.key();
    out.sort();
    return out;
}

bool ActivityApi::set(const QString& key, const QVariant& value) {
    if (!allowed(actpkg::CapState, "set") || !m_->joined_ || key.isEmpty() || key.size() > 128) return false;
    const QString enc = ActivityManager::encode(value);
    if (enc.toUtf8().size() > int(proto::kActivityValueMax)) {
        qWarning("etkinlik: '%s' değeri çok büyük", qPrintable(key));
        return false;
    }
    if (!takeToken()) return false;
    if (m_->local_) m_->localSet(key, enc);
    else m_->sendStr(int(proto::Msg::ActivitySet), {key, enc});
    return true;
}

bool ActivityApi::remove(const QString& key) {
    if (!allowed(actpkg::CapState, "remove") || !m_->joined_ || key.isEmpty() || !takeToken()) return false;
    if (m_->local_) m_->localSet(key, QString());
    else m_->sendStr(int(proto::Msg::ActivitySet), {key, QString()});
    return true;
}

bool ActivityApi::send(const QString& type, const QVariant& data, const QString& to) {
    if (!allowed(actpkg::CapEvents, "send") || !m_->joined_ || type.isEmpty() || type.size() > 64) return false;
    const QString enc = ActivityManager::encode(data);
    if (enc.toUtf8().size() > int(proto::kActivityValueMax) || !takeToken()) return false;
    if (m_->local_) m_->localSend(type, to, enc);
    else m_->sendStr(int(proto::Msg::ActivitySend), {type, to, enc});
    return true;
}

void ActivityApi::leave() { QMetaObject::invokeMethod(m_, &ActivityManager::leave, Qt::QueuedConnection); }
void ActivityApi::toast(const QString& text) {
    if (!allowed(actpkg::CapNotify, "toast")) return;
    if (!clock_.isValid()) clock_.start();
    const qint64 now = clock_.elapsed();
    while (!toasts_.isEmpty() && now - toasts_.first() > 3000) toasts_.removeFirst();
    if (toasts_.size() >= 3) return;   // at most 3 notifications in 3 s
    toasts_.append(now);
    emit m_->notice(QStringLiteral("%1: %2").arg(m_->name_, text.left(300)), false);
}

// =============================================================================
//  ActivityManager
// =============================================================================
ActivityManager::ActivityManager(ControlClient* control, AppController* app, QObject* parent)
    : QObject(parent), control_(control), app_(app) {
    stall_.setSingleShot(true);
    stall_.setInterval(kStallMs);
    connect(&stall_, &QTimer::timeout, this, [this] {
        if (phase_ == 1) fail(tr("İndirme zaman aşımına uğradı"));
    });
    afiles_ = new ActivityFiles(this);
    connect(afiles_, &ActivityFiles::uploadProgress, this, [this](int ftag, double f) {
        if (api_ && uploadTags_.contains(ftag)) emit api_->uploadProgress(uploadTags_.value(ftag), f);
    });
    connect(afiles_, &ActivityFiles::uploadFinished, this, [this](int ftag, quint64 id) {
        const int tag = uploadTags_.take(ftag);
        if (api_ && tag) emit api_->uploadFinished(tag, double(id));
    });
    connect(afiles_, &ActivityFiles::uploadFailed, this, [this](int ftag, const QString& err) {
        const int tag = uploadTags_.take(ftag);
        addConsole(1, tr("yükleme başarısız: %1").arg(err));
        if (api_ && tag) emit api_->uploadFailed(tag, err);
    });
    connect(afiles_, &ActivityFiles::downloadProgress, this, [this](quint64 id, double f) {
        if (api_) emit api_->downloadProgress(double(id), f);
    });
    connect(afiles_, &ActivityFiles::downloadFinished, this, [this](quint64 id, const QString& path) {
        localFiles_.insert(id, path);
        if (api_) emit api_->fileReady(double(id), QUrl::fromLocalFile(path).toString());
    });
    connect(afiles_, &ActivityFiles::downloadFailed, this, [this](quint64 id, const QString& err) {
        if (api_) emit api_->downloadFailed(double(id), err);
    });
    reloadDebounce_.setSingleShot(true);
    reloadDebounce_.setInterval(450);
    connect(&reloadDebounce_, &QTimer::timeout, this, [this] { if (local_) reload(); });
    connect(app_->settingsObject(), &Settings::revisionChanged, this, &ActivityManager::applyTheme);
    g_mgr = this;
    g_prevHandler = qInstallMessageHandler(activityMessageHandler);
}

ActivityManager::~ActivityManager() {
    teardown(true);
    setLogBase({});
    g_mgr = nullptr;
    qInstallMessageHandler(g_prevHandler);
}

QString ActivityManager::me() const { return app_->myName(); }
bool ActivityManager::isMe(const QString& name) const { return !name.isEmpty() && name.compare(me(), Qt::CaseInsensitive) == 0; }
bool ActivityManager::canStop() const { return active_ && (local_ || (joined_ && (isMe(host_) || isMe(starter_)))); }

qreal ActivityManager::progress() const {
    if (phase_ == 2 || phase_ == 4) return 1.0;
    return totalBytes_ > 0 ? qreal(doneBytes_) / qreal(totalBytes_) : 0.0;
}

QString ActivityManager::progressText() const {
    auto mb = [](qint64 b) { return QString::number(double(b) / (1024.0 * 1024.0), 'f', b < 10 * 1024 * 1024 ? 1 : 0); };
    if (phase_ != 1) return {};
    if (totalBytes_ <= 0) return tr("Hazırlanıyor…");
    return tr("%1 / %2 MB indiriliyor").arg(mb(doneBytes_), mb(totalBytes_));
}

QString ActivityManager::cacheBase() const {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/activities";
}
QString ActivityManager::cacheRoot() const { return cacheBase() + "/" + (serverTag_.isEmpty() ? QStringLiteral("@yerel") : serverTag_); }
QString ActivityManager::sessionFilesDir() const {
    const QByteArray h = QCryptographicHash::hash((serverTag_ + "|" + sessionKey_).toUtf8(), QCryptographicHash::Sha1).toHex().left(12);
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/activity-files/" + QString::fromLatin1(h);
}

void ActivityManager::purgeSessionFiles(bool all) {
    // session files (presentation pages) are for that session only: delete those of other sessions
    afiles_->cancelAll();
    localFiles_.clear();
    QDir root(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/activity-files");
    const QString keep = all ? QString() : QFileInfo(sessionFilesDir()).fileName();
    for (const QString& d : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (d != keep) QDir(root.filePath(d)).removeRecursively();
}

void ActivityManager::setFileTrust(const sona::net::ServerTrust& trust) {
    trust_ = trust;
    afiles_->setTrust(trust);
}

void ActivityManager::setFileSession(const QString& ip, quint16 port, quint32 userId, quint64 token, const QString& serverName) {
    afiles_->setSession(ip, port, userId, token);
    // Cache and approval are bound to the verified server identity, not to the name the user typed
    QString tag = trust_.pin.isEmpty() ? "@" + serverName.toLower() + "_" + QString::number(port)
                                       : "@" + QString::fromLatin1(trust_.pin.left(12));
    tag.replace(QRegularExpression("[^@a-z0-9._-]"), "-");
    serverTag_ = tag;
    identity_ = trust_.pin.isEmpty() ? "ca:" + serverName.toLower() + ":" + QString::number(port)
                                     : "spki:" + QString::fromLatin1(trust_.pin);
    // clean up the old cache layout (not separated by server)
    QDir base(cacheBase());
    for (const QString& d : base.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (!d.startsWith('@') && !d.startsWith('_')) QDir(base.filePath(d)).removeRecursively();
}

void ActivityManager::clearFileSession() { afiles_->clearSession(); }

void ActivityManager::putState(const QString& key, const QString& raw) {
    if (raw.isEmpty()) {
        if (key.startsWith("_dosya/")) forgetDocFiles(state_.value(key));
        state_.remove(key);
        decoded_.remove(key);
    } else {
        state_.insert(key, raw);
        decoded_.insert(key, decode(raw));
    }
}

void ActivityManager::forgetDocFiles(const QString& raw) {
    // delete the local copies of a deleted activity file too
    const QVariantMap doc = decode(raw).toMap();
    QList<quint64> ids{quint64(doc.value("id").toDouble())};
    for (const QVariant& p : doc.value("pages").toList()) ids << quint64(p.toMap().value("id").toDouble());
    for (quint64 id : ids) {
        const QString path = localFiles_.take(id);
        if (!path.isEmpty()) QFile::remove(path);
    }
}

void ActivityManager::filePicked(int tag, const QString& url) {
    if (!pendingPick_.contains(tag)) return;
    const QString convert = pendingPick_.take(tag);
    if (url.isEmpty()) {
        if (api_) emit api_->uploadCanceled(tag);
        return;
    }
    const QUrl u(url);
    const QString path = u.isLocalFile() ? u.toLocalFile() : url;
    const QFileInfo fi(path);
    auto fail = [this, tag](const QString& why) {
        addConsole(1, why);
        if (api_) QMetaObject::invokeMethod(api_, [api = api_, tag, why] { emit api->uploadFailed(tag, why); }, Qt::QueuedConnection);
    };
    if (!fi.isFile()) { fail(tr("Dosya bulunamadı")); return; }
    if (fi.size() > (200ll << 20)) { fail(tr("Dosya çok büyük (en fazla 200 MB)")); return; }
    if (!joined_) { fail(tr("Etkinliğe katılmadınız")); return; }
    if (local_) {
        if (convert == "slides") {
            fail(tr("Test kipinde sunum dönüştürülemez (dönüştürme sunucuda yapılır). Etkinliği sunucuya yükleyip deneyin."));
            return;
        }
        // test: copy the file into the session folder and imitate the server's announcement
        const quint64 id = quint64(++localDocSeq_);
        const QString dest = sessionFilesDir() + "/" + QString::number(id) + "." + fi.suffix();
        QDir().mkpath(sessionFilesDir());
        QFile::copy(path, dest);
        localFiles_.insert(id, dest);
        QVariantMap doc{{"id", double(id)}, {"name", fi.fileName()}, {"size", double(fi.size())}, {"uploader", me()},
                        {"kind", "raw"}, {"status", "hazir"}, {"error", ""}, {"width", 0}, {"height", 0},
                        {"pages", QVariantList{QVariantMap{{"id", double(id)}, {"size", double(fi.size())}}}}};
        localSet("_dosya/" + QString::number(id), encode(doc));
        if (api_) QMetaObject::invokeMethod(api_, [api = api_, tag, id] { emit api->uploadFinished(tag, double(id)); }, Qt::QueuedConnection);
        return;
    }
    if (!afiles_->hasSession()) { fail(tr("Sunucuya bağlı değil")); return; }
    uploadTags_.insert(afiles_->upload(path, convert), tag);
}
QString ActivityManager::versionDir() const { return cacheRoot() + "/" + id_ + "/" + mVersion_ + "-" + digest_.left(12); }

bool ActivityManager::safeRel(const QString& rel) { return actpkg::safeRel(rel); }

QString ActivityManager::encode(const QVariant& in) {
    QVariant v = in;
    if (v.metaType() == QMetaType::fromType<QJSValue>()) v = v.value<QJSValue>().toVariant();
    if (!v.isValid()) return QStringLiteral("null");
    const QByteArray arr = QJsonDocument(QJsonArray{QJsonValue::fromVariant(v)}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(arr.mid(1, arr.size() - 2));   // "[...]" -> "..."
}

QVariant ActivityManager::decode(const QString& s) {
    QJsonParseError err;
    const QJsonDocument d = QJsonDocument::fromJson(("[" + s + "]").toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !d.isArray() || d.array().size() != 1) return s;   // plain text
    return d.array().at(0).toVariant();
}

void ActivityManager::sendStr(int type, const QStringList& parts) {
    if (!control_->isConnected()) return;
    proto::Writer w;
    for (const QString& p : parts) w.str(u8(p));
    control_->send(proto::Msg(type), w.buf);
}

// ----------------------------------------------------------------- komutlar
void ActivityManager::refreshCatalog() {
    if (!control_->isConnected()) return;
    catalogLoading_ = true;
    emit catalogChanged();
    control_->send(proto::Msg::ActivityList);
}

void ActivityManager::start(const QString& id) {
    if (active_) { emit notice(tr("Zaten aktif bir etkinlik var: %1").arg(name_), true); return; }
    sendStr(int(proto::Msg::ActivityStart), {id});
}

void ActivityManager::join() {
    if (!active_ || joined_) return;
    control_->send(proto::Msg::ActivityJoin);
}

void ActivityManager::leave() {
    if (local_) { endLocal(); return; }
    rejoinKey_.clear();
    if (joined_) control_->send(proto::Msg::ActivityLeave);
    // close the view without waiting for the server's reply
    if (joined_) {
        joined_ = false;
        teardown();
        emit statusChanged();
    }
}

void ActivityManager::stop() {
    if (local_) { endLocal(); return; }
    if (!canStop()) return;
    rejoinKey_.clear();
    control_->send(proto::Msg::ActivityStop);
}

void ActivityManager::retry() {
    if (local_) { reload(); return; }
    if (!joined_) { join(); return; }
    teardown();
    prepare();
}

void ActivityManager::onConnected() {}

void ActivityManager::onDisconnected() {
    if (local_) {   // test mode is not connected to a server: keeps running
        lastStatus_.clear();
        haveStatus_ = false;
        catalog_.clear();
        catalogLoading_ = false;
        emit catalogChanged();
        return;
    }
    // the server removed us from the participants; if the same session continues, rejoin automatically on reconnect
    if (joined_) rejoinKey_ = sessionKey_;
    teardown();
    active_ = joined_ = haveStatus_ = false;
    participants_.clear();
    host_.clear();
    starter_.clear();
    sessionKey_.clear();
    catalog_.clear();
    catalogLoading_ = false;
    emit catalogChanged();
    emit statusChanged();
}

// ----------------------------------------------------------------- iletiler
void ActivityManager::onMessage(int type, const QByteArray& body) {
    switch (proto::Msg(type)) {
    case proto::Msg::ActivityStatus: handleStatus(body); break;
    case proto::Msg::ActivityCatalog: handleCatalog(body); break;
    case proto::Msg::ActivityManifest: handleManifest(body); break;
    case proto::Msg::ActivityFileChunk: handleChunk(body); break;
    case proto::Msg::ActivityEvent: handleEvent(body); break;
    case proto::Msg::ActivityStateKey: handleStateKey(body); break;
    case proto::Msg::ActivitySnapshot: handleSnapshot(body); break;
    default: break;
    }
}

void ActivityManager::handleStatus(const QByteArray& b) {
    lastStatus_ = b;
    if (local_) return;   // applied when the test ends
    proto::Reader r(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
    bool active = r.u8() != 0;
    QString id = qs(r.str()), name = qs(r.str()), icon = qs(r.str()), version = qs(r.str()), entry = qs(r.str());
    const QString host = qs(r.str()), starter = qs(r.str());
    const qint64 started = qint64(r.u64());
    const int maxPlayers = r.u16();
    const int n = r.u16();
    QStringList parts;
    for (int i = 0; i < n && r.ok(); ++i) parts << qs(r.str());
    if (!r.ok()) return;
    // The id goes into a cache path: if invalid (e.g. "../..") the session is ignored
    if (active && !actpkg::validId(id)) {
        qWarning("etkinlik: sunucudan geçersiz kimlik geldi, yok sayıldı");
        active = false;
    }
    if (!active) id.clear();

    const QString key = active ? id + "@" + QString::number(started) : QString();
    const bool newSession = key != sessionKey_;
    if (newSession && (joined_ || view_ || phase_ != 0)) {
        joined_ = false;
        teardown();   // the view of the previous session closes
    }
    if (newSession) {
        state_.clear();
    decoded_.clear();
        haveSnapshot_ = false;
    }
    const bool wasJoined = joined_;
    const QStringList oldParts = participants_;
    const QString oldHost = host_;

    active_ = active;
    id_ = id;
    name_ = name.isEmpty() ? id : name;
    icon_ = normalizeIcon(icon);
    version_ = version;
    entry_ = entry;
    host_ = host;
    starter_ = starter;
    startedMs_ = started;
    maxPlayers_ = maxPlayers;
    participants_ = parts;
    sessionKey_ = key;
    if (newSession) purgeSessionFiles(!active);   // the files of the previous session (presentation pages) are deleted
    joined_ = false;
    for (const QString& p : parts)
        if (isMe(p)) joined_ = true;

    // someone else started a new activity -> notify (except the first state after connecting)
    if (active && newSession && haveStatus_ && !isMe(starter)) emit startedByOther(starter, name_);
    haveStatus_ = true;

    if (!active) rejoinKey_.clear();
    const bool autoRejoin = active && !joined_ && !rejoinKey_.isEmpty() && rejoinKey_ == key;
    if (!joined_ && !autoRejoin) rejoinKey_.clear();

    if (joined_ && !wasJoined) prepare();
    else if (!joined_ && wasJoined) teardown();

    if (api_ && joined_) {
        if (oldParts != participants_) {
            for (const QString& p : participants_)
                if (!oldParts.contains(p)) emit api_->participantJoined(p);
            for (const QString& p : oldParts)
                if (!participants_.contains(p)) emit api_->participantLeft(p);
            emit api_->participantsChanged();
        }
        if (oldHost != host_) emit api_->hostChanged();
    }
    emit statusChanged();
    if (autoRejoin) join();
}

void ActivityManager::handleCatalog(const QByteArray& b) {
    proto::Reader r(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
    const int n = r.u16();
    QVariantList list;
    for (int i = 0; i < n && r.ok(); ++i) {
        QVariantMap m;
        m["id"] = qs(r.str());
        m["name"] = qs(r.str());
        m["description"] = qs(r.str());
        m["icon"] = normalizeIcon(qs(r.str()));
        m["version"] = qs(r.str());
        m["minPlayers"] = int(r.u16());
        m["maxPlayers"] = int(r.u16());
        if (r.ok() && actpkg::validId(m.value("id").toString())) list << m;
    }
    std::sort(list.begin(), list.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value("name").toString().localeAwareCompare(b.toMap().value("name").toString()) < 0;
    });
    catalog_ = list;
    catalogLoading_ = false;
    emit catalogChanged();

    // Cache: delete the files of activities removed from the server (unchanged ones stay, not downloaded again)
    QSet<QString> ids;
    for (const QVariant& v : list) ids.insert(v.toMap().value("id").toString());
    QDir root(cacheRoot());
    for (const QString& d : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (!ids.contains(d) && !(d == id_ && (view_ || phase_ == 1))) QDir(root.filePath(d)).removeRecursively();
}

// ----------------------------------------------------------------- indirme
void ActivityManager::setPhase(int p, const QString& err) {
    if (phase_ == p && error_ == err) return;
    phase_ = p;
    error_ = err;
    emit phaseChanged();
    emit progressChanged();
}

void ActivityManager::fail(const QString& why) {
    qWarning("etkinlik: %s", qPrintable(why));
    stall_.stop();
    out_.reset();
    hash_.reset();
    todo_.clear();
    cur_ = -1;
    if (!stage_.isEmpty()) {
        QDir(stage_).removeRecursively();
        stage_.clear();
    }
    setPhase(3, why);
}

void ActivityManager::prepare() {
    if (!joined_ || phase_ == 1 || phase_ == 4 || view_) return;
    totalBytes_ = doneBytes_ = 0;
    setPhase(1);
    sendStr(int(proto::Msg::ActivityManifestReq), {id_});
    stall_.start();
}

void ActivityManager::handleManifest(const QByteArray& b) {
    if (phase_ != 1) return;
    proto::Reader r(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
    const QString id = qs(r.str());
    const QString version = qs(r.str());
    const QString entry = qs(r.str());
    const int n = r.u16();
    // A foreign/late manifest must not disturb the file list of the current download:
    // no member changes before the id matches (files_.clear() afterwards).
    if (id != id_) return;
    mVersion_ = version;
    mEntry_ = entry;
    files_.clear();
    for (int i = 0; i < n && r.ok(); ++i) {
        MFile f;
        f.path = qs(r.str());
        f.size = r.u32();
        f.sha = QByteArray::fromStdString(r.str()).toLower();
        files_ << f;
    }
    if (!r.ok() || id != id_) return;
    if (!actpkg::validId(id_) || !actpkg::validVersionTag(mVersion_) || !safeRel(mEntry_)) {
        fail(tr("Etkinlik paketi bozuk"));
        return;
    }
    QVector<actpkg::File> list;
    list.reserve(files_.size());
    for (const MFile& f : files_) list.push_back({f.path, qint64(f.size)});
    if (const QString err = actpkg::checkFiles(list, mEntry_); !err.isEmpty()) { fail(err); return; }

    todo_.clear();
    totalBytes_ = doneBytes_ = 0;
    if (!stage_.isEmpty()) QDir(stage_).removeRecursively();
    stage_.clear();
    // Content digest the approval is bound to: computed by the client, the server's version label is not trusted
    {
        QStringList lines;
        for (const MFile& f : files_) lines << f.path + QChar(0) + QString::fromLatin1(f.sha);
        lines.sort();
        lines.prepend(mEntry_);
        digest_ = QString::fromLatin1(QCryptographicHash::hash(lines.join('\n').toUtf8(), QCryptographicHash::Sha256).toHex());
    }
    // The cache is used only if complete and exactly right (every file by digest, nothing extra);
    // otherwise the package is downloaded again into a temporary directory
    const QString dir = versionDir();
    bool cached = QFileInfo(dir).isDir();
    {
        QSet<QString> keep;
        for (const MFile& f : files_) keep.insert(f.path.toLower());
        QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (cached && it.hasNext())
            cached = keep.contains(QDir(dir).relativeFilePath(it.next()).toLower());
    }
    for (int i = 0; cached && i < files_.size(); ++i) {
        const MFile& f = files_[i];
        QFileInfo fi(dir + "/" + f.path);
        bool ok = fi.exists() && fi.size() == qint64(f.size);
        if (ok) {
            // every cached file is verified against the manifest digest
            QFile in(fi.filePath());
            QCryptographicHash h(QCryptographicHash::Sha256);
            ok = in.open(QIODevice::ReadOnly) && h.addData(&in) && h.result().toHex() == f.sha;
        }
        cached = ok;
    }
    if (!cached) {
        QDir(dir).removeRecursively();
        stage_ = cacheRoot() + "/" + id_ + "/.staging-" + QUuid::createUuid().toString(QUuid::Id128).left(12);
        if (!QDir().mkpath(stage_)) { fail(tr("Önbelleğe yazılamadı: %1").arg(id_)); return; }
        for (int i = 0; i < files_.size(); ++i) {
            todo_ << i;
            totalBytes_ += files_[i].size;
        }
    }
    emit progressChanged();
    if (todo_.isEmpty()) {
        finishDownload();
        return;
    }
    cur_ = -1;
    nextFile();
}

void ActivityManager::nextFile() {
    out_.reset();
    hash_.reset();
    if (++cur_ >= todo_.size()) {
        finishDownload();
        return;
    }
    const MFile& f = files_[todo_[cur_]];
    const QString path = stage_ + "/" + f.path;
    QDir().mkpath(QFileInfo(path).absolutePath());
    out_ = std::make_unique<QFile>(path + ".part");
    if (!out_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(tr("Önbelleğe yazılamadı: %1").arg(out_->errorString()));
        return;
    }
    hash_ = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    reqOffset_ = recvOffset_ = 0;
    inflight_ = 0;
    if (f.size == 0) {
        // empty file: no request needed
        out_->close();
        QFile::remove(path);
        if (hash_->result().toHex() != f.sha || !QFile::rename(path + ".part", path)) { fail(tr("Dosya doğrulanamadı: %1").arg(f.path)); return; }
        nextFile();
        return;
    }
    requestMore();
}

void ActivityManager::requestMore() {
    if (cur_ < 0 || cur_ >= todo_.size()) return;
    const MFile& f = files_[todo_[cur_]];
    while (inflight_ < kWindow && reqOffset_ < f.size) {
        proto::Writer w;
        w.str(u8(id_));
        w.str(u8(f.path));
        w.u32(reqOffset_);
        control_->send(proto::Msg::ActivityFileReq, w.buf);
        reqOffset_ += std::min<quint32>(proto::kActivityChunk, f.size - reqOffset_);
        ++inflight_;
    }
    stall_.start();
}

void ActivityManager::handleChunk(const QByteArray& b) {
    if (phase_ != 1 || !out_ || cur_ < 0 || cur_ >= todo_.size()) return;
    if (todo_[cur_] < 0 || todo_[cur_] >= files_.size()) return;   // the index is invalid if the manifest changed
    proto::Reader r(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
    const QString id = qs(r.str()), path = qs(r.str());
    const quint32 offset = r.u32(), total = r.u32(), n = r.u32();
    size_t avail = 0;
    const uint8_t* data = r.rest(avail);
    const MFile& f = files_[todo_[cur_]];
    if (id != id_ || path != f.path || offset != recvOffset_) return;   // old/foreign chunk
    if (total != f.size || avail != n || n == 0 || offset + n > f.size) {
        fail(tr("Sunucudaki etkinlik paketi değişti, yeniden deneyin"));
        return;
    }
    if (out_->write(reinterpret_cast<const char*>(data), qint64(n)) != qint64(n)) {
        fail(tr("Önbelleğe yazılamadı: %1").arg(out_->errorString()));
        return;
    }
    hash_->addData(QByteArrayView(reinterpret_cast<const char*>(data), qsizetype(n)));
    recvOffset_ += n;
    doneBytes_ += n;
    --inflight_;
    emit progressChanged();

    if (recvOffset_ >= f.size) {
        out_->close();
        const QString final = stage_ + "/" + f.path;
        if (hash_->result().toHex() != f.sha) {
            QFile::remove(final + ".part");
            fail(tr("Dosya doğrulanamadı: %1").arg(f.path));
            return;
        }
        QFile::remove(final);
        if (!QFile::rename(final + ".part", final)) { fail(tr("Önbelleğe yazılamadı: %1").arg(f.path)); return; }
        nextFile();
        return;
    }
    requestMore();
}

void ActivityManager::finishDownload() {
    stall_.stop();
    out_.reset();
    hash_.reset();
    todo_.clear();
    cur_ = -1;
    const QString dir = versionDir();
    if (!stage_.isEmpty()) {   // all files verified: put in place in one step
        if (!QDir().rename(stage_, dir)) { fail(tr("Önbelleğe yazılamadı: %1").arg(id_)); return; }
        stage_.clear();
    }
    loadDir_ = dir;
    // clean up old versions of the same activity
    QDir parent(cacheRoot() + "/" + id_);
    for (const QString& d : parent.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (d != QFileInfo(dir).fileName()) QDir(parent.filePath(d)).removeRecursively();

    loadView();
}

// ----------------------------------------------------------------- view
void ActivityManager::loadView() {
    if (!joined_) { setPhase(0); return; }

    actpkg::Info info;
    if (const QString err = actpkg::parseInfo(actpkg::readConf(loadDir_ + "/activity.conf"), kActivityApiVersion,
                                              QCoreApplication::applicationVersion(), info);
        !err.isEmpty()) {
        fail(err);
        return;
    }
    for (const QString& w : info.warnings) addConsole(1, w);
    caps_ = info.capabilities;
    // On an unencrypted connection the package may have been altered on the way: not run even with approval
    if (!local_ && trust_.legacy) {
        fail(tr("Şifresiz (eski sunucu) bağlantıda sunucu etkinlikleri çalıştırılmaz."));
        return;
    }
    // Code from the server does not run before the user approves this content (a local test folder is their own code)
    if (!local_ && !app_->settingsObject()->value("activities/approved").toStringList().contains(approvalKey())) {
        setPhase(4);
        return;
    }
    setLogBase(QUrl::fromLocalFile(loadDir_ + "/").toString());

    api_ = new ActivityApi(this);
    proxy_ = new ActivityAppProxy(app_, this);
    actHost_ = new ActivityHost(this);

    ActivityHost::Config cfg;
    cfg.packageDir = loadDir_;
    cfg.sessionDir = sessionFilesDir();
    cfg.wrapper = QUrl(QStringLiteral("qrc:/qt/qml/Telsiz/ActivityRoot.qml"));
    cfg.api = api_;
    cfg.app = proxy_;
    cfg.prepare = [this](QQmlEngine* e) {
        e->addImageProvider("icon", new IconProvider);
        e->addImageProvider("profile", new ProfileImageProvider(app_->imageStore()));
        e->addImageProvider("glow", new GlowProvider);
    };
    if (!actHost_->load(cfg, mEntry_)) {
        const QString err = actHost_->error();
        delete actHost_; actHost_ = nullptr;
        delete api_; api_ = nullptr;
        delete proxy_; proxy_ = nullptr;
        fail(tr("Etkinlik açılamadı: %1").arg(err));
        return;
    }
    view_ = actHost_->item();
    applyTheme();
    if (hostItem_ && actHost_->window()) actHost_->window()->resize(hostItem_->size().toSize());
    emit viewWindowChanged();
    setPhase(2);
    lastVisible_ = viewVisible();

    // forward the events that arrived during loading
    const auto queued = std::move(pending_);
    pending_.clear();
    for (const PendingEvent& e : queued) emit api_->eventReceived(e.from, e.type, decode(e.data));
}

QString ActivityManager::approvalKey() const { return identity_ + "|" + id_ + "|" + mVersion_ + "|" + digest_; }

QString ActivityManager::consentText() const {
    if (phase_ != 4) return {};
    const QStringList names = {tr("ortak durum"), tr("anlık olay"), tr("dosya"), tr("yerel kayıt"), tr("bildirim")};
    QStringList caps;
    for (int i = 0; i < names.size(); ++i)
        if (caps_ & (1u << i)) caps << names[i];
    return tr("Bu etkinlik sunucudan indirilen ve bilgisayarında çalışacak koddur. Korumalı alan (sandbox) YOKTUR: "
              "dosya yazabilir, panoyu okuyabilir ya da uygulamayı dondurabilir. Sunucuya bağlanmak bu koda güvenmek "
              "demek değildir; yalnızca yöneticisine güveniyorsan çalıştır.\nİstenen yetenekler: %1\nPaket: %2 · %3")
        .arg(caps.isEmpty() ? tr("yok") : caps.join(", "), id_, digest_.left(12));
}

void ActivityManager::approve() {
    if (phase_ != 4 || !joined_) return;
    Settings* s = app_->settingsObject();
    QStringList list = s->value("activities/approved").toStringList();
    list.removeAll(approvalKey());
    list.append(approvalKey());
    while (list.size() > 200) list.removeFirst();
    s->setValue("activities/approved", list);
    setPhase(1);
    loadView();
}

QWindow* ActivityManager::viewWindow() const { return actHost_ ? actHost_->window() : nullptr; }

QString ActivityManager::builtinLabel(const QString& serverText) {
    static const char* const kBuiltin[] = {
        QT_TR_NOOP("Ortak Çizim Tahtası"),
        QT_TR_NOOP("Herkesin aynı anda çizebildiği canlı tahta. Fırça rengi ve kalınlığı seçilebilir."),
        QT_TR_NOOP("Sunum İnceleme"),
        QT_TR_NOOP("PowerPoint sunumunu yükle, herkes birlikte incelesin: slaytların üzerine kendi renginde çizsin, yazsın, şekil eklesin. Kimin hangi slaytta olduğu görünür.")};
    for (const char* source : kBuiltin)
        if (serverText == QString::fromUtf8(source)) return tr(source);
    return serverText;
}

QVariantList ActivityManager::catalog() const {
    QVariantList out;
    for (const QVariant& v : catalog_) {
        QVariantMap m = v.toMap();
        m["name"] = builtinLabel(m.value("name").toString());
        m["description"] = builtinLabel(m.value("description").toString());
        out << m;
    }
    return out;
}

// The separate engine has its own Theme instance: the appearance settings are applied to it too
void ActivityManager::applyTheme() {
    if (!actHost_ || !actHost_->engine()) return;
    QObject* theme = actHost_->engine()->singletonInstance<QObject*>("Telsiz", "Theme");
    if (!theme) return;
    Settings* s = app_->settingsObject();
    theme->setProperty("name", s->get(0, "ui/theme"));
    theme->setProperty("accentName", s->get(0, "ui/accent"));
    theme->setProperty("density", s->get(0, "ui/density").toInt());
}

void ActivityManager::setHost(QQuickItem* host) {
    if (hostItem_) disconnect(hostItem_, nullptr, this, nullptr);
    hostItem_ = host;
    if (host) {
        connect(host, &QQuickItem::visibleChanged, this, &ActivityManager::updateVisible);
        auto hookWindow = [this, host] {
            if (QQuickWindow* w = host->window())
                connect(w, &QWindow::visibilityChanged, this, &ActivityManager::updateVisible, Qt::UniqueConnection);
            updateVisible();
        };
        connect(host, &QQuickItem::windowChanged, this, hookWindow);
        hookWindow();
    }
    updateVisible();
}

bool ActivityManager::viewVisible() const {
    if (!view_ || !hostItem_ || !hostItem_->isVisible()) return false;
    const QQuickWindow* w = hostItem_->window();
    return w && w->isVisible() && w->visibility() != QWindow::Minimized;
}

void ActivityManager::updateVisible() {
    const bool v = viewVisible();
    if (v == lastVisible_) return;
    lastVisible_ = v;
    if (api_) emit api_->visibleChanged();
}

void ActivityManager::openPicker(int tag, const QString& title, const QStringList& filters) {
    if (picker_) {   // one picker at a time
        filePicked(tag, QString());
        return;
    }
    auto* d = new QFileDialog(nullptr, tr("Etkinlik \"%1\" dosya istiyor: %2").arg(name_, title.left(80)));
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setFileMode(QFileDialog::ExistingFile);
    d->setNameFilters(filters.mid(0, 16));
    if (hostItem_ && hostItem_->window()) {
        d->winId();
        d->windowHandle()->setTransientParent(hostItem_->window());
    }
    picker_ = d;
    const int gen = gen_;
    connect(d, &QFileDialog::finished, this, [this, d, tag, gen](int result) {
        if (gen != gen_) return;   // the activity closed: the choice is ignored
        const QStringList files = d->selectedFiles();
        filePicked(tag, result == QDialog::Accepted && !files.isEmpty() ? files.first() : QString());
    });
    d->open();
}

void ActivityManager::teardown(bool immediate) {
    stall_.stop();
    if (out_) {
        const QString p = out_->fileName();
        out_.reset();
        QFile::remove(p);
    }
    hash_.reset();
    todo_.clear();
    cur_ = -1;
    pending_.clear();
    ++gen_;
    if (picker_) picker_->deleteLater();
    // Pending work ends with this view: transfers cancelled, picker/upload tags and reload counter reset
    afiles_->cancelAll();
    pendingPick_.clear();
    uploadTags_.clear();
    reloadDebounce_.stop();
    // The view and API are deleted later: teardown can be triggered while a call from activity code is running
    // (e.g. activity.set → connection error → session close). At shutdown (no event loop) deleted at once.
    ActivityHost* host = actHost_;
    actHost_ = nullptr;
    if (host) {
        host->hideWindow();
        emit viewWindowChanged();   // the tile releases the window
        host->hideWindow();         // it must not show as a top level window while the WindowContainer releases it
    }
    if (api_) api_->disconnect();
    QObject* objs[] = {host, api_, proxy_};   // deletion order: engine and view first, then their objects
    for (QObject* o : objs) {
        if (!o) continue;
        if (immediate) delete o;
        else o->deleteLater();
    }
    view_.clear();
    api_ = nullptr;
    proxy_ = nullptr;
    totalBytes_ = doneBytes_ = 0;
    lastVisible_ = false;
    setLogBase({});
    setPhase(0);
}

// ----------------------------------------------------------------- olaylar / durum
void ActivityManager::handleEvent(const QByteArray& b) {
    if (!joined_) return;
    proto::Reader r(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
    const QString from = qs(r.str()), type = qs(r.str()), data = qs(r.str());
    if (!r.ok()) return;
    if (api_ && view_) {
        emit api_->eventReceived(from, type, decode(data));
    } else if (pending_.size() < kMaxPending) {
        pending_.push_back({from, type, data});
    }
}

void ActivityManager::handleStateKey(const QByteArray& b) {
    proto::Reader r(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
    const QString key = qs(r.str()), value = qs(r.str()), by = qs(r.str());
    if (!r.ok()) return;
    putState(key, value);
    if (api_) {
        emit api_->stateChanged(key, value.isEmpty() ? QVariant() : decoded_.value(key), by);
        emit api_->storeChanged();
    }
}

void ActivityManager::handleSnapshot(const QByteArray& b) {
    proto::Reader r(reinterpret_cast<const uint8_t*>(b.constData()), size_t(b.size()));
    const int n = r.u16();
    QHash<QString, QString> next;
    for (int i = 0; i < n && r.ok(); ++i) {
        const QString k = qs(r.str()), v = qs(r.str());
        if (r.ok()) next.insert(k, v);
    }
    if (!r.ok()) return;
    state_ = next;
    decoded_.clear();
    for (auto it = state_.constBegin(); it != state_.constEnd(); ++it) decoded_.insert(it.key(), decode(it.value()));
    haveSnapshot_ = true;
    if (api_) emit api_->storeChanged();
}

// ----------------------------------------------------------------- cache
double ActivityManager::cacheSize() const {
    double total = 0;
    QDirIterator it(cacheRoot(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += double(it.fileInfo().size());
    }
    return total;
}

void ActivityManager::clearCache() {
    QDir root(cacheRoot());
    for (const QString& d : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (d == id_ && (view_ || phase_ == 1)) continue;   // do not touch the running activity
        QDir(root.filePath(d)).removeRecursively();
    }
}

// =============================================================================
//  Konsol
// =============================================================================
void ActivityManager::addConsole(int level, const QString& text) {
    QVariantMap m;
    m["level"] = level;
    m["text"] = text.trimmed();
    m["time"] = QDateTime::currentDateTime().toString("HH:mm:ss");
    console_.append(m);
    if (level > 0) ++errorCount_;
    while (console_.size() > 200) {
        if (console_.first().toMap().value("level").toInt() > 0) --errorCount_;
        console_.removeFirst();
    }
    emit consoleChanged();
}

void ActivityManager::clearConsole() {
    console_.clear();
    errorCount_ = 0;
    emit consoleChanged();
}

QString ActivityManager::consoleText() const {
    QString out = QString("Etkinlik: %1 (%2), Sona API %3\n").arg(name_, id_).arg(kActivityApiVersion);
    for (const QVariant& v : console_) {
        const QVariantMap m = v.toMap();
        const int lv = m.value("level").toInt();
        out += QString("[%1] %2 %3\n").arg(m.value("time").toString(), lv == 0 ? "bilgi" : lv == 1 ? "UYARI" : "HATA",
                                            m.value("text").toString());
    }
    return out;
}

// =============================================================================
//  Test mode: run a folder on this computer as a single player session without a server
// =============================================================================
bool ActivityManager::startLocal(const QString& folderOrUrl) {
    const QUrl u(folderOrUrl);
    const QString dir = QDir::cleanPath(u.isLocalFile() ? u.toLocalFile() : folderOrUrl);
    if (joined_ && !local_) { emit notice(tr("Önce sunucudaki etkinlikten ayrıl"), true); return false; }
    const QMap<QString, QString> conf = actpkg::readConf(dir + "/activity.conf");
    const QString entry = conf.value("entry", "main.qml");
    if (!QFileInfo(dir).isDir() || !safeRel(entry) || !QFile::exists(dir + "/" + entry)) {
        emit notice(tr("Klasörde %1 bulunamadı").arg(entry), true);
        return false;
    }
    if (local_) endLocal();
    teardown();
    clearConsole();

    QString id = QFileInfo(dir).fileName().toLower();
    id.replace(QRegularExpression("[^a-z0-9_-]"), "-");
    local_ = true;
    localSrc_ = dir;
    active_ = joined_ = true;
    id_ = "test-" + id.left(26);
    name_ = conf.value("name", QFileInfo(dir).fileName()).left(64);
    icon_ = normalizeIcon(conf.value("icon"));
    maxPlayers_ = qBound(1, conf.value("max_players", "16").toInt(), 64);
    host_ = starter_ = me();
    participants_ = {me()};
    startedMs_ = control_->serverTimeMs();
    sessionKey_ = "yerel";
    purgeSessionFiles(false);
    mEntry_ = entry;
    mVersion_ = "test";
    state_.clear();
    decoded_.clear();
    pending_.clear();
    emit statusChanged();

    watchLocal();
    loadLocalCopy();
    return true;
}

void ActivityManager::watchLocal() {
    delete watcher_;
    watcher_ = new QFileSystemWatcher(this);
    QStringList paths{localSrc_};
    QDirIterator it(localSrc_, QDir::AllEntries | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext() && paths.size() < 300) paths << it.next();
    watcher_->addPaths(paths);
    // editors may delete and rewrite a file: refresh the watch list on every change
    auto changed = [this] { reloadDebounce_.start(); };
    connect(watcher_, &QFileSystemWatcher::fileChanged, this, changed);
    connect(watcher_, &QFileSystemWatcher::directoryChanged, this, changed);
}

void ActivityManager::loadLocalCopy() {
    // QML reloaded from the same address comes from the cache; open from a fresh copy on every load
    const QString root = cacheRoot() + "/_test";
    QDir(root).removeRecursively();
    const QString dst = root + "/" + QString::number(++localGen_);
    QDir().mkpath(dst);
    QDirIterator it(localSrc_, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    qint64 total = 0;
    while (it.hasNext()) {
        const QString src = it.next();
        const QString rel = QDir(localSrc_).relativeFilePath(src);
        if (rel.startsWith('.') || rel.contains("/.")) continue;
        total += it.fileInfo().size();
        if (total > (32ll << 20)) { fail(tr("Klasör çok büyük (en fazla 32 MB olmalı)")); return; }
        QDir().mkpath(QFileInfo(dst + "/" + rel).absolutePath());
        QFile::copy(src, dst + "/" + rel);
    }
    loadDir_ = dst;
    setPhase(1);
    loadView();
}

void ActivityManager::reload() {
    if (local_) {
        if (!QFileInfo(localSrc_).isDir()) { fail(tr("Test klasörü bulunamadı: %1").arg(localSrc_)); return; }
        teardown();
        addConsole(0, tr("— yeniden yüklendi —"));
        watchLocal();
        loadLocalCopy();
        return;
    }
    if (joined_) {   // download the new version if the package was updated on the server
        teardown();
        prepare();
    }
}

void ActivityManager::endLocal() {
    if (!local_) return;
    teardown();
    delete watcher_;
    watcher_ = nullptr;
    reloadDebounce_.stop();
    QDir(cacheRoot() + "/_test").removeRecursively();
    local_ = false;
    localSrc_.clear();
    active_ = joined_ = false;
    participants_.clear();
    host_.clear();
    starter_.clear();
    sessionKey_.clear();
    state_.clear();
    decoded_.clear();
    purgeSessionFiles(true);
    emit statusChanged();
    // if an activity started on the server during a test, show it
    const QByteArray st = lastStatus_;
    if (!st.isEmpty()) handleStatus(st);
}

void ActivityManager::localSet(const QString& key, const QString& enc) {
    // as on the server: a change reaches everyone (here only ourselves) in a separate turn
    QMetaObject::invokeMethod(this, [this, key, enc, gen = gen_] {
        if (!local_ || gen != gen_) return;   // what the old view wrote does not reach the reloaded one
        putState(key, enc);
        if (api_) {
            emit api_->stateChanged(key, enc.isEmpty() ? QVariant() : decode(enc), me());
            emit api_->storeChanged();
        }
    }, Qt::QueuedConnection);
}

void ActivityManager::localSend(const QString& type, const QString& to, const QString& enc) {
    if (!to.isEmpty() && !isMe(to)) return;   // no other participants in a test
    QMetaObject::invokeMethod(this, [this, type, enc, gen = gen_] {
        if (local_ && gen == gen_ && api_) emit api_->eventReceived(me(), type, decode(enc));
    }, Qt::QueuedConnection);
}

void ActivityManager::retranslate() {
    if (actHost_) actHost_->retranslate();
    emit progressChanged();
    emit statusChanged();
    emit catalogChanged();
}
