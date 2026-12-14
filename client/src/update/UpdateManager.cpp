#include "UpdateManager.h"

#include "GitHubReleaseProvider.h"
#include "SonaVersion.h"
#include "app/Settings.h"
#include "update/Package.h"
#include "update/TrustRoot.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QPointer>
#include <QProcess>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QStorageInfo>
#include <QThreadPool>

namespace up = sona::update;

namespace {
constexpr int kCheckInterval = 6 * 3600;
#ifdef _WIN32
constexpr const char* kPlatform = "windows";
#else
constexpr const char* kPlatform = "linux";
#endif

int jitter(int from, int to) { return from + int(QRandomGenerator::global()->bounded(to - from + 1)); }

std::filesystem::path toPath(const QString& s) { return up::utf8Path(s.toStdString()); }
}  // namespace

UpdateManager::UpdateManager(Settings* settings, QObject* parent) : QObject(parent), settings_(settings) {
    keys_ = up::trustedKeys();
    const QString repo = QString::fromStdString(up::updateRepository());
    QUrl api(QStringLiteral("https://api.github.com"));
    QString effectiveRepo = repo;
#ifdef TELSIZ_UPDATE_TEST_KEYS
    // Test build only: local GitHub imitation
    const QString test = qEnvironmentVariable("SONA_UPDATE_TEST_API");
    if (!test.isEmpty()) {
        api = QUrl(test);
        if (effectiveRepo.isEmpty()) effectiveRepo = QStringLiteral("test/sona");
    } else {
        effectiveRepo.clear();   // a test key build never goes to the internet
    }
#endif
    if (!keys_.empty() && !effectiveRepo.isEmpty()) {
        provider_ = std::make_unique<up::GitHubReleaseProvider>(effectiveRepo, QLatin1String(kPlatform), api, nullptr);
        state_ = Idle;
    }
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this] { check(false); });
    connect(settings_, &Settings::valueChanged, this, [this](const QString& key) {
        if (key == QLatin1String("update/enabled")) {
            if (settings_->value(key).toBool()) schedule(5);
            else timer_.stop();
        } else if (key == QLatin1String("update/channel")) {
            if (state_ == Available || state_ == UpToDate) setState(Idle);
            if (settings_->value("update/enabled").toBool()) schedule(2);
        }
    });
}

UpdateManager::~UpdateManager() {
    if (cancel_) cancel_->store(true);
    if (provider_) provider_->cancel();
    QThreadPool::globalInstance()->waitForDone(5000);
}

QString UpdateManager::currentVersion() const { return QStringLiteral(SONA_VERSION_STRING); }
double UpdateManager::lastCheck() const { return settings_->value("update/state/lastCheck").toDouble(); }
QString UpdateManager::stagingDir() const { return QCoreApplication::applicationDirPath() + "/.sona-update"; }

QString UpdateManager::notes() const {
    if (!hasOffer()) return {};
    const bool tr = settings_->value("ui/language").toString().startsWith(QLatin1String("tr"));
    return QString::fromStdString(tr || offer_.notesEn.empty() ? offer_.notesTr : offer_.notesEn);
}

QString UpdateManager::sizeText(double bytes) const { return QLocale().formattedDataSize(qint64(bytes), 1); }
QString UpdateManager::timeText(double ms) const {
    return ms > 0 ? QLocale().toString(QDateTime::fromMSecsSinceEpoch(qint64(ms)), QLocale::ShortFormat) : QString();
}

void UpdateManager::setState(State s, const QString& error) {
    state_ = s;
    error_ = error;
    qInfo("update: state %d", int(s));
    emit changed();
#ifdef TELSIZ_UPDATE_TEST_KEYS
    if (s == Ready && qEnvironmentVariableIntValue("SONA_UPDATE_TEST_INSTALL"))
        QTimer::singleShot(200, this, &UpdateManager::installAndRestart);
#endif
}

void UpdateManager::detectInstall() {
#ifdef _WIN32
    // Needs a portable folder carrying its own install list and write permission; no permission change/elevation
    const QString dir = QCoreApplication::applicationDirPath();
    canInstall_ = QFile::exists(dir + "/sona-files.json") && QFile::exists(dir + "/SonaUpdater.exe") &&
                  QDir().mkpath(stagingDir()) && !up::isReparsePoint(toPath(stagingDir()));
    if (canInstall_) {
        QFile probe(stagingDir() + "/write.tmp");
        canInstall_ = probe.open(QIODevice::WriteOnly);
        probe.remove();
    }
#endif
}

void UpdateManager::start() {
    if (!provider_) return;
    detectInstall();
    emit changed();
    if (!settings_->value("update/enabled").toBool()) return;
    int delay = jitter(120, 300);
#ifdef TELSIZ_UPDATE_TEST_KEYS
    bool ok = false;
    const int d = qEnvironmentVariableIntValue("SONA_UPDATE_TEST_DELAY", &ok);
    if (ok) delay = d;
#endif
    // if checked recently do not probe the source on restarts
    const qint64 ago = (QDateTime::currentMSecsSinceEpoch() - qint64(lastCheck())) / 1000;
    if (lastCheck() > 0 && ago >= 0 && ago < 3600) delay = int(kCheckInterval - ago);
    schedule(delay);
}

void UpdateManager::schedule(int seconds) {
    if (provider_ && settings_->value("update/enabled").toBool()) timer_.start(qMax(0, seconds) * 1000);
}

void UpdateManager::checkNow() { check(true); }

up::Context UpdateManager::context(bool manual) const {
    up::Context c;
    c.platform = kPlatform;
    c.arch = "x64";
    c.currentVersion = SONA_VERSION_STRING;
    c.currentSequence = SONA_RELEASE_SEQUENCE;
    c.highestSeen = settings_->value("update/state/highestSeen").toULongLong();
    c.failedSequence = settings_->value("update/state/failedSequence").toULongLong();
    c.betaChannel = settings_->value("update/channel").toString() == QLatin1String("beta");
    c.manual = manual;
    c.now = QDateTime::currentSecsSinceEpoch();
    return c;
}

void UpdateManager::check(bool manual) {
    if (!provider_ || state_ == Checking || state_ == Downloading || state_ == Verifying || state_ == Installing) return;
    if (!manual && !settings_->value("update/enabled").toBool()) return;
    if (!manual && state_ == Ready) { schedule(kCheckInterval); return; }
    timer_.stop();
    notice_.clear();
    setState(Checking);
    provider_->fetch(settings_->value("update/channel").toString() == QLatin1String("beta"),
                     [this, manual](const up::FetchResult& r) { handle(r, manual); });
}

void UpdateManager::handle(const up::FetchResult& r, bool manual) {
    if (!r.ok) {
        ++failures_;
        // exponential backoff: 1 h → 24 h; the server's requested wait if longer
        const int backoff = qMin(24 * 3600, 3600 << qMin(failures_ - 1, 5));
        schedule(qMax(r.retryAfterSec, backoff) + jitter(0, 300));
        qInfo("update: denetim başarısız (%s)", qPrintable(r.error));
        QString text = tr("Güncelleme sunucusuna ulaşılamadı.");
        if (r.error == QLatin1String("rate-limit")) text = tr("GitHub istek sınırı aşıldı; daha sonra yeniden denenecek.");
        // automatic check errors are silent
        setState(manual ? Error : Idle, manual ? text : QString());
        return;
    }
    failures_ = 0;
    settings_->setValue("update/state/lastCheck", double(QDateTime::currentMSecsSinceEpoch()));
    schedule(kCheckInterval + jitter(-1800, 1800));
#ifdef TELSIZ_UPDATE_TEST_KEYS
    if (const int again = qEnvironmentVariableIntValue("SONA_UPDATE_TEST_REPEAT")) schedule(again);
#endif

    const up::Context ctx = context(manual);
    up::Manifest best;
    const up::Candidate* chosen = nullptr;
    up::Verdict worst = up::Verdict::UpToDate;
    bool rejected = false;
    quint64 highest = ctx.highestSeen;
    for (const up::Candidate& c : r.candidates) {
        up::Manifest m;
        const auto err = up::verifyManifest({c.manifest.constData(), size_t(c.manifest.size())},
                                            {c.signature.constData(), size_t(c.signature.size())}, keys_, m);
        if (err != up::ManifestError::None) {
            qWarning("update: manifest reddedildi (%s)", up::errorName(err));
            rejected = true;
            continue;
        }
        const up::Verdict v = up::evaluate(m, ctx);
        qInfo("update: %s seq=%llu -> %s", m.version.c_str(), static_cast<unsigned long long>(m.sequence),
              up::verdictName(v));
        if (v != up::Verdict::WrongProduct && v != up::Verdict::WrongPlatform && v != up::Verdict::Expired &&
            v != up::Verdict::ChannelNotAllowed)
            highest = qMax<quint64>(highest, m.sequence);
        if (v == up::Verdict::Available) {
            if (!chosen || m.sequence > best.sequence) { best = m; chosen = &c; }
        } else if (v != up::Verdict::UpToDate) {
            worst = v;
        }
    }
    if (highest > ctx.highestSeen) settings_->setValue("update/state/highestSeen", QString::number(highest));

    if (!chosen) {
        offer_ = {};
        if (manual && rejected) setState(Error, tr("Güncelleme bilgisi doğrulanamadı; yok sayıldı."));
        else if (manual && worst == up::Verdict::Expired)
            setState(Error, tr("Güncelleme bilgisinin süresi dolmuş. Bilgisayarın saatini denetleyin."));
        else if (manual && worst == up::Verdict::Replayed)
            setState(Error, tr("Sunulan güncelleme bilgisi eski; yok sayıldı."));
        else if (manual && worst == up::Verdict::UpdaterTooOld)
            setState(Error, tr("Yeni sürüm elle indirilmeli (güncelleyici eski)."));
        else
            setState(UpToDate);
        return;
    }
    offer_ = best;
    rawManifest_ = chosen->manifest;
    rawSignature_ = chosen->signature;
    packageUrl_ = chosen->assetUrl(QString::fromStdString(best.packageName));
    page_ = chosen->pageUrl;
    progress_ = 0;
    setState(Available);
    const QString v = QString::fromStdString(best.version);
    if (v != offeredVersion_) {
        offeredVersion_ = v;
        emit updateOffered(v);
    }
    if (canInstall_ && settings_->value("update/autoDownload").toBool()) download();
}

void UpdateManager::download() {
    if (state_ != Available || !canInstall_) return;
    const QString dir = stagingDir();
    QDir().mkpath(dir);
    if (up::hasReparseComponent(toPath(dir))) {
        setState(Error, tr("Güncelleme klasörü bir bağlantı; güncelleme yapılmadı."));
        return;
    }
    const QStorageInfo disk(dir);
    const qint64 need = qint64(offer_.packageSize + offer_.installedSize) + 64 * 1024 * 1024;
    if (disk.isValid() && disk.bytesAvailable() < need) {
        setState(Error, tr("Diskte yeterli boş alan yok (%1 gerekli).").arg(sizeText(double(need))));
        return;
    }
    const QString zip = dir + "/package.zip";
    if (QFileInfo(zip).size() == qint64(offer_.packageSize)) {   // may have been downloaded in the previous session
        setState(Verifying);
        verifyPackage(false);
        return;
    }
    if (!packageUrl_.isValid()) {
        setState(Error, tr("Sürümde güncelleme paketi bulunamadı."));
        return;
    }
    const QString part = zip + ".part";
    progress_ = 0;
    setState(Downloading);
    emit progressChanged();
    provider_->download(
        packageUrl_, part, qint64(offer_.packageSize),
        [this](qint64 got) {
            const double p = double(got) / double(offer_.packageSize);
            if (p - progress_ >= 0.01 || p >= 1) {
                progress_ = p;
                emit progressChanged();
            }
        },
        [this, part, zip](const QString& error) {
            QFile::remove(zip);
            if (!error.isEmpty() || !QFile::rename(part, zip)) {
                QFile::remove(part);
                setState(Error, tr("İndirme tamamlanamadı."));
                return;
            }
            setState(Verifying);
            verifyPackage(true);
        });
}

// Digest + archive + file list verification on a pool thread; only after that shown as "verified".
void UpdateManager::verifyPackage(bool downloaded) {
    cancel_ = std::make_shared<std::atomic_bool>(false);
    const QString dir = stagingDir();
    const up::Manifest m = offer_;
    QPointer<UpdateManager> self(this);
    QThreadPool::globalInstance()->start([self, dir, m, downloaded, cancel = cancel_] {
        const auto zip = toPath(dir + "/package.zip");
        const auto fresh = toPath(dir + "/new");
        const up::CancelFn cancelled = [cancel] { return cancel->load(); };
        std::error_code ec;
        std::filesystem::remove_all(fresh, ec);
        auto err = up::checkPackageHash(zip, m, cancelled);
        up::FileList list;
        if (err == up::PackageError::None) err = up::extractPackage(zip, m, fresh, list, cancelled);
        std::filesystem::remove_all(fresh, ec);   // the updater reopens and verifies right before installing
        if (err != up::PackageError::None) std::filesystem::remove(zip, ec);
        QMetaObject::invokeMethod(qApp, [self, err, downloaded, cancel] {
            if (!self || cancel->load() || self->state_ != Verifying) return;
            if (err == up::PackageError::None) {
                self->progress_ = 1;
                self->setState(Ready);
                return;
            }
            qWarning("update: paket reddedildi (%s)", up::errorName(err));
            if (!downloaded) {   // the old package on disk did not match: download again
                self->state_ = Available;
                self->download();
                return;
            }
            self->setState(Error, tr("İndirilen paket doğrulanamadı ve silindi."));
        });
    });
}

void UpdateManager::cancel() {
    if (state_ != Downloading && state_ != Verifying && state_ != Checking) return;
    if (cancel_) cancel_->store(true);
    provider_->cancel();
    QFile::remove(stagingDir() + "/package.zip.part");
    const bool wasCheck = state_ == Checking;
    setState(wasCheck ? Idle : Available);
    if (wasCheck) schedule(kCheckInterval);
}

void UpdateManager::dismiss() {
    notice_.clear();
    emit changed();
}

void UpdateManager::reportRolledBack(quint64 sequence) {
    qInfo("update: geri alındı, sıra %llu", static_cast<unsigned long long>(sequence));
    settings_->setValue("update/state/failedSequence", QString::number(sequence));
    notice_ = tr("Güncelleme başarısız oldu; önceki sürüm geri yüklendi.");
    emit changed();
}

void UpdateManager::installAndRestart() {
    if (state_ != Ready || !canInstall_) return;
    const QString dir = stagingDir();
    const QString runDir = dir + "/run";
    const QString exe = runDir + "/SonaUpdater.exe";
    auto save = [&dir](const char* name, const QByteArray& data) {
        QSaveFile f(dir + "/" + name);
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit();
    };
    QDir(runDir).removeRecursively();   // the updater runs from an empty folder (no DLL can be planted beside it)
    if (!save("manifest.json", rawManifest_) || !save("manifest.sig", rawSignature_) || !QDir().mkpath(runDir) ||
        !QFile::copy(QCoreApplication::applicationDirPath() + "/SonaUpdater.exe", exe)) {
        setState(Error, tr("Güncelleyici hazırlanamadı."));
        return;
    }
    quint32 words[4];
    QRandomGenerator::system()->fillRange(words);
    const QString token = QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(words), 16).toHex());
    const bool turkish = settings_->value("ui/language").toString().startsWith(QLatin1String("tr"));
    QStringList args{"--install", "--staging", QDir::toNativeSeparators(dir), "--parent-pid",
                     QString::number(QCoreApplication::applicationPid()), "--token", token, "--lang",
                     turkish ? "tr" : "en"};
#ifdef TELSIZ_UPDATE_TEST_KEYS
    args += qEnvironmentVariable("SONA_UPDATE_TEST_UPDATER_ARGS").split(' ', Qt::SkipEmptyParts);
#endif
    if (!QProcess::startDetached(exe, args, runDir)) {
        setState(Error, tr("Güncelleyici başlatılamadı."));
        return;
    }
    setState(Installing);
    emit quitRequested();
}
