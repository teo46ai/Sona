#include "AppController.h"
#include "ConnectionFile.h"
#include "platform/ShareHighlight.h"
#include "TextUtil.h"

#include "crypto/Aead.h"
#include "ActivityManager.h"
#include "app/HistoryMerge.h"

#include "audio/AudioEngine.h"
#include "audio/SoundLibrary.h"
#include "platform/AppIdentity.h"
#include "net/ControlClient.h"
#include "net/MediaTransport.h"
#include "platform/Platform.h"
#include "video/StreamReceiver.h"
#include "video/StreamSender.h"
#include "net/FileTransferManager.h"
#include "perf/PerfMonitor.h"
#include "ImageProviders.h"
#include "ProfileImageDecode.h"
#include "ChatFormat.h"
#include "TrayController.h"

#include <QBuffer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThreadPool>
#include <QClipboard>
#include <QColor>
#include <QDateTime>
#include <QKeySequence>
#include <QFileInfo>
#include <QJSValue>
#include <QMimeData>
#include <QSequentialIterable>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QScreen>
#include <QStandardPaths>
#include <QUrl>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QSet>
#include <QVideoSink>

#include <QWindow>

#include <algorithm>
#include <cmath>

namespace {

// Qt key -> Windows virtual key code for push-to-talk (global polling)
uint32_t qtKeyToNativeVk(int k) {
    if (k >= Qt::Key_A && k <= Qt::Key_Z) return uint32_t('A' + (k - Qt::Key_A));
    if (k >= Qt::Key_0 && k <= Qt::Key_9) return uint32_t('0' + (k - Qt::Key_0));
    if (k >= Qt::Key_F1 && k <= Qt::Key_F24) return uint32_t(0x70 + (k - Qt::Key_F1));
    switch (k) {
    case Qt::Key_Space: return 0x20;
    case Qt::Key_Shift: return 0x10;
    case Qt::Key_Control: return 0x11;
    case Qt::Key_Alt: return 0x12;
    case Qt::Key_CapsLock: return 0x14;
    case Qt::Key_Tab: return 0x09;
    case Qt::Key_QuoteLeft: return 0xC0;
    case Qt::Key_Insert: return 0x2D;
    case Qt::Key_Home: return 0x24;
    case Qt::Key_End: return 0x23;
    case Qt::Key_PageUp: return 0x21;
    case Qt::Key_PageDown: return 0x22;
    case Qt::Key_Pause: return 0x13;
    case Qt::Key_ScrollLock: return 0x91;
    case Qt::Key_Meta: return 0x5B;
    case -3: return 0x04; // middle mouse button
    case -4: return 0x05; // fare geri (XBUTTON1)
    case -5: return 0x06; // fare ileri (XBUTTON2)
    default: return 0;
    }
}

int mouseButtonToPttCode(Qt::MouseButton b) {
    switch (b) {
    case Qt::MiddleButton: return -3;
    case Qt::BackButton: return -4;
    case Qt::ForwardButton: return -5;
    default: return 0;
    }
}

enum CueId { CueJoin, CueLeave, CueMute, CueUnmute, CueConnect, CueDisconnect, CueStream, CueMessage, CueMention };

// Motor modu: QSettings anahtari + TELSIZ_* ortam degiskeni (off|shadow|active) gecersiz kilma; forced = ortam degiskeni sabitledi
int resolveMode(Settings* st, const char* key, const char* env, bool& forced) {
    int m = std::clamp(st->value(key).toInt(), 0, 2);
    const QByteArray e = qgetenv(env).toLower();
    forced = true;
    if (e == "off") m = 0;
    else if (e == "shadow") m = 1;
    else if (e == "active") m = 2;
    else forced = false;
    return m;
}

} // namespace

// Collecting inputs and applying actions: GUI thread only, 1 Hz. Does NOT enter the media hot path.
class AppController::RtHost final : public runtime::Host {
public:
    explicit RtHost(AppController* a) : a_(a) {}

    uint64_t nowNs() const override { return audiometrics::nowNs(); }
    const perf::PerfSnapshot* perfLatest() const override { return a_->perf_ ? &a_->perf_->latest() : nullptr; }
    uint32_t generation() const override { return a_->adaptGen_; }
    uint32_t audioEpoch() const override { return a_->audioEpoch_; }
    bool streaming() const override { return a_->streaming_; }
    int connectionState() const override { return int(a_->state_); }
    int watchedStreams() const override { return int(a_->receivers_.size()); }

    void collectHealing(healing::Input& in) override {
        AppController& a = *a_;
        const auto h = a.audio_->deviceHealth();   // lock free; UI thread
        in.audioUp = h.up;
        in.devUsable = h.usable;
        in.devLost = h.lost;
        in.capOpen = h.capOpen;
        in.playOpen = h.playOpen;
        in.capAgeMs = h.capAgeMs;
        in.playAgeMs = h.playAgeMs;

        in.userDisc = a.userDisconnect_;
        in.ownStream = a.streaming_;
        in.connected = a.state_ == Connected;
        in.udpOk = a.transport_ && a.transport_->confirmed();
        if (a.streaming_ && a.sender_->running()) {
            const auto& m = a.sender_->metrics();
            in.streaming = true;
            in.txValid = true;
            in.encErrTotal = m.encodeErrors.get();
            in.framesEncTotal = m.framesEncoded.get();
            in.fatalRecTotal = a.sender_->fatalRecoveries();
            in.encTokens = a.sender_->fatalReopenTokens();
        }
        // GUI thread = owner of ReceiverSet: lock-free read; only atomic counter reads
        a.receivers_.forEachOwner([&in](quint32 id, StreamReceiver& r) {
            if (in.nRx >= healing::kMaxRx) return;
            const auto c = r.counters();
            const auto& m = r.metrics();
            healing::RxIn& x = in.rx[size_t(in.nRx++)];
            x.used = x.valid = true;
            x.key = id;
            x.id = r.serial();
            x.bytes = c.bytesRx;
            x.complete = m.framesComplete.get();
            x.decoded = c.framesDecoded;
            x.keyReq = c.keyRequests;
            x.decodeErr = m.decodeErrors.get();
            x.waitKey = m.discardWaitKey.get();
        });
    }

    void collectAdaptive(adaptive::Input& in) override {
        const auto q = a_->sender_->quality();
        in.userKbps = a_->sender_->userMaxKbps();
        in.userFps = a_->sender_->userFps();
        in.senderCeilKbps = q.ceilKbps;
        in.senderCeilFps = q.ceilFps;
    }

    void gpuSubscribe(bool on) override {
        if (!a_->perf_) return;
        if (on) a_->perf_->acquireGpu();
        else a_->perf_->releaseGpu();
    }
    void setPolicyCeiling(int kbps, int fps) override { a_->sender_->setPolicyCeiling(kbps, fps); }
    void requestAudioRecovery() override { a_->audio_->requestDeviceRecovery(); }   // existing A-08 path; device selection/mute/PTT unchanged
    bool dropControlForRecovery() override {
        AppController& a = *a_;
        if (!(a.control_->isConnected() && !a.userDisconnect_ && !a.streaming_)) return false;
        a.control_->dropForRecovery();   // the existing loop with backoff takes over
        return true;
    }
    void grantEncoderToken() override {
        if (a_->streaming_ && a_->sender_->running()) a_->sender_->grantFatalReopen();
    }
    void revokeEncoderToken() override {
        if (a_->sender_) a_->sender_->revokeFatalReopen();
    }
    bool rewatch(uint32_t key) override {
        AppController& a = *a_;
        const quint32 focused = a.focusedStream_;
        const bool have = a.receivers_.contains(key);
        if (!(have && a.control_->isConnected())) return false;
        a.dropWatch(key, true);
        a.watchStream(key);
        if (focused == key) a.setFocusedStream(key);
        return true;
    }
    void applyReceiverHidden(bool hidden, bool throttleTransfer) override {
        // outside the lock: setHiddenPaused is atomic/mutexed itself and posts queued (must not be under the lock)
        a_->receivers_.forEachOwner([=](quint32, StreamReceiver& rx) { rx.setHiddenPaused(hidden, throttleTransfer); });
    }
    void setUiQuiet(bool quiet) override {
        AppController& a = *a_;
        if (quiet == a.uiQuiet_) return;
        a.uiQuiet_ = quiet;
        if (!quiet) {
            a.pingDirty_ = true;   // the next slow tick (≤1 s) publishes the current ping/loss
            emit a.statsTick();
        }
    }
    void log(const char* line) override { qInfo("%s", line); }
    void injectFaults(uint64_t now) override {
#ifdef TELSIZ_FAULT_INJECTION
        if (a_->fault_.any) a_->applyFaultInjection(now);
#else
        (void)now;
#endif
    }

private:
    AppController* a_;
};

// =============================================================================
AppController::AppController(QObject* parent)
    : QObject(parent),
      settings_(new Settings(this)),
      control_(new ControlClient(this)),
      audio_(std::make_unique<AudioEngine>()),
      sender_(std::make_unique<StreamSender>()),
      channelModel_(this),
      chatModel_(this),
      streamModel_(this) {
    sounds_ = std::make_unique<SoundLibrary>();

    // ---- read receipts: recompute the marks (coalesced) when the message list or read positions change
    readRefresh_ = new QTimer(this);
    readRefresh_->setSingleShot(true);
    readRefresh_->setInterval(0);
    connect(readRefresh_, &QTimer::timeout, this, &AppController::refreshReadMarkers);
    auto scheduleReads = [this] { readRefresh_->start(); };
    connect(&chatModel_, &QAbstractItemModel::modelReset, this, scheduleReads);
    connect(&chatModel_, &QAbstractItemModel::rowsInserted, this, scheduleReads);
    connect(&chatModel_, &QAbstractItemModel::rowsRemoved, this, scheduleReads);
    seenTimer_ = new QTimer(this);
    seenTimer_->setSingleShot(true);
    seenTimer_->setInterval(350);
    connect(seenTimer_, &QTimer::timeout, this, &AppController::flushSeen);
    connect(control_, &ControlClient::readState, this, [this](quint32 ch, const QString& peer, const QVariantMap& m) {
        const QString key = peer.isEmpty() ? QStringLiteral("c:%1").arg(ch) : "d:" + peer.toLower();
        auto& map = reads_[key];
        for (auto it = m.begin(); it != m.end(); ++it) {
            const quint64 id = it.value().toULongLong();
            if (id > map.value(it.key())) map[it.key()] = id;
        }
        ++readRevision_;
        emit readsChanged();
        if (key == currentConvKey()) readRefresh_->start();
    });
    connect(control_, &ControlClient::readUpdate, this, [this](quint32 ch, const QString& peer, const QString& name, quint64 id) {
        const QString key = peer.isEmpty() ? QStringLiteral("c:%1").arg(ch) : "d:" + peer.toLower();
        quint64& cur = reads_[key][name];
        if (id <= cur) return;
        cur = id;
        ++readRevision_;
        emit readsChanged();
        if (key == currentConvKey()) readRefresh_->start();
    });
    connect(control_, &ControlClient::connectionProgress, this, &AppController::setStatus);
    connect(control_, &ControlClient::authenticated, this, &AppController::onAuthenticated);
    connect(control_, &ControlClient::authFailed, this, &AppController::onAuthFailed);
    connect(control_, &ControlClient::nameRequired, this, &AppController::onNameRequired);
    connect(control_, &ControlClient::trustProblem, this, &AppController::onTrustProblem);
    connect(control_, &ControlClient::disconnected, this, &AppController::onDisconnected);
    connect(control_, &ControlClient::serverState, this, &AppController::onServerState);
    connect(control_, &ControlClient::userJoined, this, &AppController::onUserJoined);
    connect(control_, &ControlClient::userLeft, this, &AppController::onUserLeft);
    connect(control_, &ControlClient::userUpdated, this, &AppController::onUserUpdated);
    connect(control_, &ControlClient::chatMessage, this, &AppController::onChatMessage);
    connect(control_, &ControlClient::chatHistory, this, &AppController::onChatHistory);
    connect(control_, &ControlClient::streamStarted, this, &AppController::onStreamStarted);
    connect(control_, &ControlClient::streamStopped, this, &AppController::onStreamStopped);
    connect(control_, &ControlClient::keyframeNeeded, this, [this] {
        if (sender_) sender_->requestKeyframe();
    });
    connect(control_, &ControlClient::channelAdded, this, [this](const proto::Channel& c) {
        channels_[c.id] = c;
        channelModel_.add({c.id, QString::fromStdString(c.name), {}, 0, {}, {}});
        refreshChannelUsers();
    });
    connect(this, &AppController::currentChannelChanged, this, &AppController::currentChannelInfoChanged);
    connect(this, &AppController::voiceChannelChanged, this, &AppController::voiceChannelInfoChanged);
    // connected before the QML engine is built so it runs BEFORE the QML bindings on usersChanged
    connect(this, &AppController::usersChanged, this, [this] { avatarIndexDirty_ = true; });
    idleUserRefresh_ = new QTimer(this);
    idleUserRefresh_->setSingleShot(true);
    idleUserRefresh_->setInterval(0);
    connect(idleUserRefresh_, &QTimer::timeout, this, [this] { idleUserModel_.setList(idleUsers()); });
    connect(this, &AppController::usersChanged, idleUserRefresh_, qOverload<>(&QTimer::start));
    // The DM list and the DM header read "online" from users_ but only refresh on dmChanged: a peer who left stayed green
    // until the conversation was clicked. Emit dmChanged when the set of online DM peers changes (not on every usersChanged).
    connect(this, &AppController::usersChanged, this, [this] {
        QSet<QString> online;
        for (const auto& [id, u] : users_) {
            const QString k = QString::fromStdString(u.name).toLower();
            if (dmConvs_.contains(k)) online.insert(k);
        }
        if (online == dmOnlinePeers_) return;
        dmOnlinePeers_ = online;
        emit dmChanged();
    });
    connect(control_, &ControlClient::channelMeta, this, [this](const proto::Channel& c) {
        auto it = channels_.find(c.id);
        if (it == channels_.end()) return;
        it->second = c;
        channelModel_.setMeta(c.id, QString::fromStdString(c.name),
                              c.color ? QColor::fromRgb(c.color & 0xFFFFFF).name() : QString(), QString::fromStdString(c.icon));
        if (c.id == currentChannel_) emit currentChannelInfoChanged();
        if (c.id == voiceChannel_) emit voiceChannelInfoChanged();
    });
    connect(control_, &ControlClient::channelRemoved, this, [this](quint32 id) {
        channels_.erase(id);
        channelModel_.remove(id);
        history_.remove(id);
        if (currentChannel_ == id) selectChannel(channelModel_.firstId());
    });
    connect(control_, &ControlClient::serverError, this, [this](const QString& m) {
        emit toast(m, true);
        // A refused chat send (rate limit, size): the composer was already cleared, so give the text back (only the
        // message sent in the last few seconds, only into an empty box).
        if (!lastSentText_.isEmpty() && lastSent_.isValid() && lastSent_.elapsed() < 4000) emit restoreDraft(lastSentText_);
        lastSentText_.clear();
    });
    connect(control_, &ControlClient::chatLimitChanged, this, &AppController::chatLimitChanged);
    connect(control_, &ControlClient::dmHistory, this, &AppController::onDmHistory);
    connect(control_, &ControlClient::dmList, this, &AppController::onDmList);
    connect(control_, &ControlClient::dmCleared, this, &AppController::onDmCleared);
    connect(control_, &ControlClient::profileImage, this, &AppController::onProfileImage);
    connect(control_, &ControlClient::streamQuality, this, &AppController::onStreamQuality);
    connect(control_, &ControlClient::fileRemoved, this, &AppController::onFileRemoved);
    connect(control_, &ControlClient::streamFeedback, this, [this](quint32 viewer, int loss, int kbps, int raw, int qd) {
        if (streaming_) sender_->onViewerFeedback(viewer, loss, kbps, raw, qd);
    });
    connect(control_, &ControlClient::messageDeleted, this, &AppController::onMessageDeleted);
    connect(control_, &ControlClient::typing, this, &AppController::onTyping);
    connect(control_, &ControlClient::serverInfo, this, &AppController::onServerInfo);
    connect(this, &AppController::currentChannelChanged, this, &AppController::updateTyping);
    connect(this, &AppController::dmChanged, this, &AppController::updateTyping);

    imageStore_ = std::make_shared<ProfileImageStore>();
    transfers_ = new FileTransferManager(settings_, this);
    connect(transfers_, &FileTransferManager::notify, this, &AppController::toast);

    activities_ = new ActivityManager(control_, this, this);
    connect(control_, &ControlClient::activityMessage, activities_, &ActivityManager::onMessage);
    connect(control_, &ControlClient::mediaRekeyed, this, [this] {
        proto::MediaKeys k;
        if (control_->takeMediaKeys(k) && transport_ && !transport_->rekey(k))
            emit toast(tr("Medya anahtarı yenilenemedi"), true);
        sona::crypto::secureWipe(&k, sizeof(k));
    });
    connect(activities_, &ActivityManager::notice, this, &AppController::toast);
    connect(activities_, &ActivityManager::startedByOther, this, [this](const QString& who, const QString& what) {
        emit toast(tr("%1 bir etkinlik başlattı: %2").arg(who, what), false);
        cue(CueStream);
        notifyUser(tr("Yeni etkinlik"), tr("%1 \"%2\" etkinliğini başlattı. Katılmak için tıklayın.").arg(who, what));
    });

    reconnectTimer_.setSingleShot(true);
    connect(&reconnectTimer_, &QTimer::timeout, this, [this] {
        setStatus(tr("Yeniden bağlanılıyor..."));
        control_->connectToServer(host_, port_, username_, password_, trust_);
    });

    tick_.setInterval(50);
    connect(&tick_, &QTimer::timeout, this, &AppController::onTick);
    tick_.start();
    slowTick_.setInterval(1000);
    connect(&slowTick_, &QTimer::timeout, this, &AppController::onSlowTick);
    slowTick_.start();

    // "Today/Yesterday" labels must refresh when the day changes: one timer, set to the next midnight
    connect(&chatModel_, &ChatModel::countChanged, this, [this] { if (unreadMark_) updateFirstUnread(); });

    midnight_.setSingleShot(true);
    auto armMidnight = [this] {
        const QDateTime now = QDateTime::currentDateTime();
        const QDateTime next(now.date().addDays(1), QTime(0, 0, 1));
        midnight_.start(int(std::clamp<qint64>(now.msecsTo(next), 1000, 24ll * 3600 * 1000)));
    };
    connect(&midnight_, &QTimer::timeout, this, [this, armMidnight] { chatModel_.refreshDates(); armMidnight(); });
    armMidnight();

    connect(settings_, &Settings::valueChanged, this, [this](const QString& key) {
        if (key.startsWith(QLatin1String("audio/"))) applyAudioSettings();
        else if (key.startsWith(QLatin1String("sound/"))) applySoundSettings();
    });
    applySoundSettings();

    // P-01: in a voice channel 1 ms timing + leaving power throttling; released on leaving
    connect(this, &AppController::voiceChannelChanged, this, [this] {
        if (voiceChannel_ && !voiceMedia_) {
            platform::beginMediaActivity();
            voiceMedia_ = true;
        } else if (!voiceChannel_ && voiceMedia_) {
            platform::endMediaActivity();
            voiceMedia_ = false;
        }
    });

    // TELSIZ_FAULT (tests only): "udp_drop[:S],enc_err:N,dec_stall[:S],audio_stall[:S],audio_openfail:N"
    // HC-4: present only in a -DTELSIZ_FAULT_INJECTION=ON build; in the production package the variable does nothing.
#ifdef TELSIZ_FAULT_INJECTION
    {
        const QStringList parts = qEnvironmentVariable("TELSIZ_FAULT").split(',', Qt::SkipEmptyParts);
        for (const QString& p : parts) {
            const QStringList kv = p.trimmed().split(':');
            const QString k = kv.value(0).toLower();
            const int v = kv.size() > 1 ? kv.value(1).toInt() : -1;
            if (k == "udp_drop") fault_.udpDropAfterS = v >= 0 ? v : 20;
            else if (k == "enc_err") fault_.encErr = v > 0 ? v : 12;
            else if (k == "dec_stall") fault_.decStallAfterS = v >= 0 ? v : 10;
            else if (k == "audio_stall") fault_.audioStallAfterS = v >= 0 ? v : 10;
            else if (k == "audio_openfail") fault_.audioOpenFail = v > 0 ? v : 1;
            else continue;
            fault_.any = true;
        }
        if (fault_.audioOpenFail > 0) audio_->failOpensForTesting(fault_.audioOpenFail);
    }
#endif

    // The audio engine stays open for the application's life (microphone test without a connection)
    applyAudioSettings();
    std::string err;
    if (!audio_->start(audio_->config(), &err))
        QTimer::singleShot(500, this, [this, e = QCoreApplication::translate("Engine", err.c_str())] { emit toast(e, true); });

    // Performance Monitor: reads the existing counters from the 1 s onSlowTick (no new timer/thread)
    perf_ = new PerfMonitor(this);
    {
        PerfMonitor::Sources ps;
        ps.audio = audio_.get();
        ps.sender = sender_.get();
        ps.control = control_;
        ps.files = transfers_;
        ps.transport = [this] { return transport_; };
        ps.forEachReceiver = [this](const std::function<void(quint32, const StreamReceiver&)>& fn) {
            // only atomic reads under the lock (PerfMonitor contract); safe regardless of the calling thread
            receivers_.forEachLocked([&fn](quint32 id, const StreamReceiver& r) { fn(id, r); });
        };
        ps.connectionState = [this] { return int(state_); };
        ps.reconnects = [this] { return reconnectsTotal_; };
        ps.speakers = [this] { return int(speaking_.size()); };
        ps.inVoice = [this] { return voiceChannel_ != 0; };
        ps.encrypted = [this] { return state_ == Connected && !trust_.legacy; };
        perf_->setSources(std::move(ps));
    }

    // Runtime engines: mode = QSettings perf/*Mode; TELSIZ_ADAPTIVE|HEALING|RESOURCE=off|shadow|active
    // developer/emergency override (the interface cannot change it); TELSIZ_*_LOG=1 decision log
    {
        runtime::Config rc;
        rc.adaptiveMode = resolveMode(settings_, "perf/adaptiveMode", "TELSIZ_ADAPTIVE", rc.adaptiveForced);
        rc.healingMode = resolveMode(settings_, "perf/healingMode", "TELSIZ_HEALING", rc.healingForced);
        rc.resourceMode = resolveMode(settings_, "perf/resourceMode", "TELSIZ_RESOURCE", rc.resourceForced);
        rc.adaptiveLog = qEnvironmentVariableIntValue("TELSIZ_ADAPTIVE_LOG") == 1;
        rc.healingLog = qEnvironmentVariableIntValue("TELSIZ_HEALING_LOG") == 1;
        rc.resourceLog = qEnvironmentVariableIntValue("TELSIZ_RESOURCE_LOG") == 1;
        rt_.configure(rc);
        rtHost_ = std::make_unique<RtHost>(this);
    }

    qApp->installEventFilter(this);
}

QObject* AppController::perf() const { return perf_; }

AppController::~AppController() {
    if (rtHost_) rt_.shutdown(*rtHost_);   // release the GPU subscription before the PerfMonitor sources are cleared
    if (perf_) perf_->setSources({});   // do not touch the sources during destruction
    qApp->removeEventFilter(this);
    reconnectTimer_.stop();
    if (sender_) sender_->stop();
    {
        // receivers are destroyed OUTSIDE the lock (decoder thread join); the network thread can find none meanwhile
        auto all = receivers_.takeAll();
        all.clear();
    }
    audio_->setSender(nullptr, 0);
    if (transport_) transport_->close();
    audio_->stop();
    if (voiceMedia_) {
        platform::endMediaActivity();
        voiceMedia_ = false;
    }
    // FileTransferManager writes settings while being destroyed: close it before Settings (an earlier child) is deleted
    delete transfers_;
    transfers_ = nullptr;
    delete activities_;   // the activity view closes before the QML engine
    activities_ = nullptr;
}

// ============================================================== connection
void AppController::connectToServer(const QString& address, int port, const QString& username,
                                    const QString& password, bool rememberPassword, bool autoConnect,
                                    const QString& fingerprint, bool legacyInsecure) {
    QString host = address.trimmed();
    int p = port > 0 ? port : proto::kDefaultPort;
    QString fp = fingerprint.trimmed();
    // Davet metni: sona://adres:port#fp=<parmak izi>
    if (host.startsWith(QLatin1String("sona://"), Qt::CaseInsensitive)) {
        host = host.mid(7);
        const int hash = host.indexOf('#');
        if (hash >= 0) {
            const QString frag = host.mid(hash + 1);
            if (frag.startsWith(QLatin1String("fp="))) fp = frag.mid(3);
            host = host.left(hash);
        }
        while (host.endsWith('/')) host.chop(1);
    }
    // accept "ip:port" or "[ipv6]:port"
    if (host.startsWith('[')) {
        const int close = host.indexOf(']');
        if (close > 0) {
            if (host.mid(close + 1).startsWith(':')) p = host.mid(close + 2).toInt();
            host = host.mid(1, close - 1);
        }
    } else if (host.count(':') == 1) {
        const int c = host.indexOf(':');
        const int parsed = host.mid(c + 1).toInt();
        if (parsed > 0) p = parsed;
        host = host.left(c);
    }
    const QString user = username.trimmed();
    if (host.isEmpty()) { setError(tr("Sunucu adresi gerekli")); return; }
    // An empty name is allowed only on a secure (v5) connection: the server asks for it after verifying the password.
    // An old (v4) server does not understand an empty name.
    if (user.isEmpty() && legacyInsecure) { setError(tr("Kullanıcı adı gerekli")); return; }
    if (user.toUtf8().size() > int(proto::kMaxNameLength)) { setError(tr("Kullanıcı adı çok uzun")); return; }
    if (p <= 0 || p > 65535) { setError(tr("Geçersiz port")); return; }

    QByteArray pin;
    if (!legacyInsecure) {
        if (!fp.isEmpty()) {
            pin = sona::net::normalizeFingerprint(fp);
            if (pin.isEmpty()) { setError(tr("Parmak izi geçersiz (64 onaltılık karakter olmalı)")); return; }
        } else {
            pin = sona::net::normalizeFingerprint(settings_->serverPin(host, p));
        }
    }

    host_ = host;
    port_ = quint16(p);
    trust_ = {pin, host, legacyInsecure};
    emit serverInfoChanged();
    username_ = user;
    password_ = password;
    remember_ = rememberPassword;
    autoConnect_ = autoConnect;
    userDisconnect_ = false;
    reconnectAttempt_ = 0;
    reconnectTimer_.stop();
    setError({});
    if (!trustProblem_.isEmpty()) { trustProblem_.clear(); emit trustProblemChanged(); }
    serverAddress_ = host_ + ':' + QString::number(port_);
    setState(Connecting);
    control_->connectToServer(host_, port_, username_, password_, trust_);
}

void AppController::connectSaved(int index) {
    const QVariantList list = settings_->savedServers();
    if (index < 0 || index >= list.size()) return;
    const QVariantMap m = list[index].toMap();
    const QString pw = settings_->serverPassword(index);
    connectToServer(m.value("host").toString(), m.value("port").toInt(), m.value("username").toString(), pw,
                    m.value("hasPassword").toBool(), m.value("autoConnect").toBool(), m.value("pin").toString(),
                    m.value("legacyInsecure").toBool());
}

void AppController::tryAutoConnect() {
    const int idx = settings_->autoConnectIndex();
    if (noAutoConnect_ || idx < 0 || state_ != Disconnected) return;
    // With saved credentials only; authentication and TLS/fingerprint checks work as usual. A verification error
    // or failure to connect falls to Disconnected and the connect screen shows the error text (setState resets it).
    autoConnecting_ = true;
    connectSaved(idx);
    if (state_ == Disconnected && autoConnecting_) { autoConnecting_ = false; emit connectionStateChanged(); }
}

void AppController::disconnectFromServer() {
    userDisconnect_ = true;
    reconnectTimer_.stop();
    const bool wasConnected = state_ == Connected;
    control_->disconnectFromServer();
    teardownSession();
    password_.clear();   // F4: on an explicit disconnect the password is not kept in memory (reconnect uses it only after a drop; connect() fills it again)
    channels_.clear();
    channelModel_.reset({});
    history_.clear();
    historyRequested_.clear();
    dmHistory_.clear();
    dmConvs_.clear();
    historyHasMore_.clear();
    currentDm_.clear();
    chatModel_.clear();
    currentChannel_ = 0;
    emit dmChanged();
    rejoinVoice_ = 0;
    rewatch_.clear();
    emit currentChannelChanged();
    setStatus({});
    setState(Disconnected);
    if (wasConnected) cue(CueDisconnect);
}

void AppController::onAuthenticated(quint32 userId, quint64 token, quint16 udpPort, const QString& serverName) {
    myId_ = userId;
    myName_ = username_;
    serverName_ = serverName.isEmpty() ? host_ : serverName;
    emit serverInfoChanged();
    chatModel_.setSelfId(userId);

    // UDP media channel: use the IP that TCP resolved (no second DNS lookup)
    transport_ = std::make_shared<MediaTransport>();
    transport_->setHandler([this](const proto::UdpHeader& h, const uint8_t* body, size_t len) {
        switch (h.type) {
        case proto::Udp::Voice:
            audio_->onVoicePacket(h.userId, body, len);
            break;
        case proto::Udp::StreamAudio:
            // Stays under the lock: a packet arriving between dropWatch removal and removeStreamAudio must not create a ghost audio stream
            receivers_.withLocked(h.userId, [&](StreamReceiver&) { audio_->onStreamAudioPacket(h.userId, body, len); });
            break;
        case proto::Udp::Video:
            receivers_.withLocked(h.userId, [&](StreamReceiver& r) { r.onPacket(body, len); });
            break;
        default:
            break;
        }
    });
    // on the network thread every ~20 ms: NACK/timeout work of the receivers (even without packets)
    transport_->setTickHandler([this] { receivers_.forEachLocked([](quint32, StreamReceiver& r) { r.tick(); }); });
    std::string err;
    QString ip = control_->peerAddress();
    if (ip.isEmpty()) ip = host_;
    proto::MediaKeys keys;
    const bool secure = !trust_.legacy;
    if (secure && !control_->takeMediaKeys(keys)) {   // a protected session without a key never opens media
        emit toast(tr("Ses kanalı açılamadı: %1").arg(tr("anahtar alınamadı")), true);
    } else if (!transport_->open(ip.toStdString(), udpPort ? udpPort : port_, userId, token, &err, secure ? &keys : nullptr)) {
        emit toast(tr("Ses kanalı açılamadı: %1").arg(QCoreApplication::translate("Engine", err.c_str())), true);
    }
    sona::crypto::secureWipe(&keys, sizeof(keys));

    std::shared_ptr<MediaTransport> t = transport_;
    audio_->setSender([t](const uint8_t* d, size_t n) { t->send(d, n); }, userId);
    sona::net::ServerTrust fileTrust = trust_;
    fileTrust.fileToken = control_->fileToken();
    transfers_->setTrust(fileTrust);
    activities_->setFileTrust(fileTrust);
    transfers_->setSession(ip, port_, userId, token, host_ + ':' + QString::number(port_));
    activities_->setFileSession(ip, port_, userId, token, host_);
    audio_->setMuted(muted_);
    audio_->setDeafened(deafened_);

    settings_->saveServer(host_, port_, username_, password_, remember_, autoConnect_,
                          QString::fromLatin1(trust_.pin), trust_.legacy);
    // If reconnected automatically after a drop, tell the user (no silent state)
    if (reconnectAttempt_ > 0) emit toast(tr("Yeniden bağlandı"), false);
    reconnectAttempt_ = 0;
    setStatus({});
    setError({});
    setState(Connected);
    cue(CueConnect);
}

void AppController::onTrustProblem(const QString& kind) {
    trustProblem_ = kind;
    emit trustProblemChanged();
}

QString AppController::trustSummary() const {
    if (trust_.legacy) return tr("Şifresiz (eski sunucu)");
    const QString m = control_ ? control_->trustMode() : QString();
    if (m == QLatin1String("ca")) return tr("Doğrulandı: sertifika");
    if (m == QLatin1String("pin")) return tr("Doğrulandı: parmak izi");
    return {};
}

void AppController::clearSavedPinAndReconnect() {
    if (trustProblem_ != QLatin1String("pin-stale") || host_.isEmpty()) return;
    settings_->clearServerPin(host_, port_);
    trust_.pin.clear();
    trustProblem_.clear();
    emit trustProblemChanged();
    userDisconnect_ = false;
    reconnectAttempt_ = 0;
    setError({});
    emit serverInfoChanged();
    setState(Connecting);
    control_->connectToServer(host_, port_, username_, password_, trust_);
}

void AppController::onNameRequired() {
    nameRequired_ = true;
    emit nameRequiredChanged();
    // Development/test: give the name through the environment without waiting for the window (TELSIZ_AUTONAME)
    const QByteArray autoName = qgetenv("TELSIZ_AUTONAME");
    if (!autoName.isEmpty()) {
        const QString n = QString::fromUtf8(autoName);
        QTimer::singleShot(0, this, [this, n] { submitUsername(n); });
    }
}

void AppController::onAuthFailed(const QString& reason, bool rejected) {
    if (state_ == Reconnecting && !rejected && !userDisconnect_) {
        scheduleReconnect();
        return;
    }
    teardownSession();
    setStatus({});
    // Asking for a name is not an error: the interface opens the name window, the password stays in memory
    setError(nameRequired_ ? QString() : reason);
    setState(Disconnected);
}

void AppController::submitUsername(const QString& name) {
    if (!nameRequired_) return;
    const QString user = name.trimmed();
    if (user.isEmpty()) { setError(tr("Kullanıcı adı gerekli")); return; }
    if (user.toUtf8().size() > int(proto::kMaxNameLength)) { setError(tr("Kullanıcı adı çok uzun")); return; }
    if (user.startsWith('#')) { setError(tr("Kullanıcı adı # ile başlayamaz")); return; }
    nameRequired_ = false;
    emit nameRequiredChanged();
    username_ = user;
    userDisconnect_ = false;
    reconnectAttempt_ = 0;
    reconnectTimer_.stop();
    setError({});
    setState(Connecting);
    control_->connectToServer(host_, port_, username_, password_, trust_);
}

void AppController::cancelNameRequest() {
    if (!nameRequired_) return;
    nameRequired_ = false;
    emit nameRequiredChanged();
    password_.clear();
    setError({});
}

void AppController::onDisconnected(const QString& reason, bool wasAuthenticated) {
    if (!wasAuthenticated) return; // errors during connecting are in onAuthFailed
    teardownSession();
    if (userDisconnect_) return;
    setError(reason);
    cue(CueDisconnect);
    scheduleReconnect();
}

void AppController::scheduleReconnect() {
    setState(Reconnecting);
    const int delay = std::min(15000, 1000 << std::min(reconnectAttempt_, 4));
    ++reconnectAttempt_;
    ++reconnectsTotal_;
    setStatus(tr("Bağlantı koptu. %1 sn içinde yeniden denenecek (deneme %2)")
                  .arg(delay / 1000)
                  .arg(reconnectAttempt_));
    reconnectTimer_.start(delay);
}

void AppController::teardownSession() {
    bumpAdaptGen();   // the connection session ended: old Adaptive Engine decisions are invalid
    if (streaming_) {
        if (shareHighlight_) shareHighlight_->cancel();
        sender_->stop();
        audio_->stopStreamAudio();
        streaming_ = false;
        emit streamingChanged();
    }
    if (!streamModel_.ids().isEmpty()) rewatch_ = streamModel_.ids();
    for (quint32 id : streamModel_.ids()) dropWatch(id, false);

    audio_->setSender(nullptr, 0);
    audio_->setTransmitEnabled(false);
    audio_->clearRemotes();
    transfers_->clearSession();
    activities_->clearFileSession();
    activities_->onDisconnected();
    dmRequested_.clear();
    historyLoading_ = false;
    if (transport_) {
        transport_->close();
        transport_.reset();
    }
    if (voiceChannel_) rejoinVoice_ = voiceChannel_;
    voiceChannel_ = 0;
    users_.clear();
    avatarIndexDirty_ = true;
    refreshChannelUsers();
    speaking_.clear();
    emit speakingChanged();
    emit voiceChannelChanged();
    historyRequested_.clear();
    // Read state belongs to the server; it must not carry over between sessions (so read receipts are not suppressed)
    reads_.clear();
    seenSent_.clear();
    // F2: the old session's pending "seen" mark and typing indicators must not carry to the new session
    // (flushSeen could write the old key to the server in the new session)
    seenPending_ = 0;
    seenPendingKey_.clear();
    typers_.clear();
    if (!typingText_.isEmpty()) {
        typingText_.clear();
        emit typingChanged();
    }
    ++readRevision_;
    emit readsChanged();
    // so half finished avatar/banner requests can be sent again in the new session
    pendingImages_.clear();
    pingMs_ = -1;
    emit pingChanged();
}

// ============================================================ server state
void AppController::onServerState(const std::vector<proto::Channel>& chs, const std::vector<proto::User>& users) {
    channels_.clear();
    QVector<ChannelModel::Row> rows;
    for (const auto& c : chs) {
        channels_[c.id] = c;
        rows.push_back({c.id, QString::fromStdString(c.name), {}, 0, {}, {}});
    }
    channelModel_.reset(rows);
    users_.clear();
    avatarIndexDirty_ = true;
    for (const auto& u : users) {
        users_[u.id] = u;
        avatarIndexDirty_ = true;
        ensureUserImages(u);
        const QVariant vol = settings_->value("volumes/" + QString::fromStdString(u.name));
        if (vol.isValid()) audio_->setUserVolume(u.id, vol.toInt() / 100.0f);
    }
    control_->requestDmList();
    refreshChannelUsers();

    quint32 ch = currentChannel_;
    if (!channels_.count(ch)) ch = settings_->value("ui/lastChannel").toUInt();
    if (!channels_.count(ch)) ch = channelModel_.firstId();
    const QString dm = currentDm_;
    currentChannel_ = 0;
    selectChannel(ch);
    if (!dm.isEmpty()) openDm(dm);

    sendSelfState(); // restore the mute state on reconnect
    if (rejoinVoice_ && channels_.count(rejoinVoice_)) joinVoice(rejoinVoice_);
    rejoinVoice_ = 0;
    const auto again = rewatch_;
    rewatch_.clear();
    for (quint32 id : again) {
        auto it = users_.find(id);
        if (it != users_.end() && (it->second.flags & proto::FlagStreaming)) watchStream(id);
    }
}

void AppController::onUserJoined(const proto::User& u) {
    users_[u.id] = u;
    avatarIndexDirty_ = true;
    ensureUserImages(u);
    const QVariant vol = settings_->value("volumes/" + QString::fromStdString(u.name));
    if (vol.isValid()) audio_->setUserVolume(u.id, vol.toInt() / 100.0f);
    if (voiceChannel_ && u.channelId == voiceChannel_) cue(CueJoin);
    refreshChannelUsers();
}

void AppController::onUserLeft(quint32 id) {
    auto it = users_.find(id);
    if (it == users_.end()) return;
    if (voiceChannel_ && it->second.channelId == voiceChannel_) cue(CueLeave);
    dropWatch(id, false);
    audio_->removeRemote(id);
    users_.erase(it);
    avatarIndexDirty_ = true;
    refreshChannelUsers();
}

void AppController::onUserUpdated(const proto::User& u) {
    proto::User prev;
    auto it = users_.find(u.id);
    if (it != users_.end()) prev = it->second;
    users_[u.id] = u;
    avatarIndexDirty_ = true;
    ensureUserImages(u);
    {
        auto c = dmConvs_.find(QString::fromStdString(u.name).toLower());
        if (c != dmConvs_.end()) {
            c->avatar = QString::fromStdString(u.avatar);
            c->banner = QString::fromStdString(u.banner);
            emit dmChanged();
        }
    }

    if (u.id == myId_) {
        if (u.channelId != voiceChannel_) {
            const quint32 old = voiceChannel_;
            voiceChannel_ = u.channelId;
            audio_->setTransmitEnabled(voiceChannel_ != 0);
            audio_->clearRemotes();
            cue(voiceChannel_ ? CueJoin : CueLeave);
            if (!voiceChannel_ && streaming_) stopStream();
            Q_UNUSED(old);
            emit voiceChannelChanged();
        }
    } else {
        if (prev.channelId != u.channelId) {
            if (voiceChannel_ && u.channelId == voiceChannel_) cue(CueJoin);
            else if (voiceChannel_ && prev.channelId == voiceChannel_) cue(CueLeave);
            audio_->removeRemote(u.id); // reset the jitter buffer
        }
        if ((prev.flags & proto::FlagStreaming) && !(u.flags & proto::FlagStreaming)) dropWatch(u.id, false);
    }
    refreshChannelUsers();
}

void AppController::refreshChannelUsers() {
    QHash<quint32, QVariantList> per;
    // convert names once (no QString per comparison)
    std::vector<std::pair<QString, const proto::User*>> sorted;
    sorted.reserve(users_.size());
    for (const auto& [id, u] : users_)
        if (u.channelId) sorted.emplace_back(QString::fromStdString(u.name).toCaseFolded(), &u);
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [key, u] : sorted) per[u->channelId].push_back(userToMap(*u));
    for (const auto& [id, c] : channels_) channelModel_.setUsers(id, per.value(id));
    emit usersChanged();
}

QVariantMap AppController::userToMap(const proto::User& u) const {
    return {{"userId", u.id},
            {"name", QString::fromStdString(u.name)},
            {"channelId", u.channelId},
            {"muted", (u.flags & proto::FlagMuted) != 0},
            {"deafened", (u.flags & proto::FlagDeafened) != 0},
            {"streaming", (u.flags & proto::FlagStreaming) != 0},
            {"isSelf", u.id == myId_},
            {"avatar", QString::fromStdString(u.avatar)},
            {"banner", QString::fromStdString(u.banner)}};
}

QVariantMap AppController::userInfo(const QString& name) const {
    for (const auto& [id, u] : users_) {
        if (QString::fromStdString(u.name).compare(name, Qt::CaseInsensitive) != 0) continue;
        QVariantMap m = userToMap(u);
        m["online"] = true;
        m["channelName"] = u.channelId ? channelModel_.nameOf(u.channelId) : QString();
        return m;
    }
    return {{"name", name}, {"avatar", avatarFor(name)}, {"online", false}, {"userId", 0}};
}

QVariantList AppController::activeStreams() const {
    QVariantList out;
    for (const auto& [id, u] : users_) {
        if (!(u.flags & proto::FlagStreaming)) continue;
        QVariantMap m = userToMap(u);
        m["width"] = u.streamWidth;
        m["height"] = u.streamHeight;
        m["fps"] = u.streamFps;
        m["hasAudio"] = u.streamHasAudio != 0;
        m["kbps"] = int(u.streamKbps);
        m["degraded"] = u.streamDegraded != 0;
        m["watching"] = streamModel_.contains(id);
        out.push_back(m);
    }
    return out;
}

QVariantList AppController::idleUsers() const {
    QVariantList out;
    for (const auto& [id, u] : users_)
        if (!u.channelId) out.push_back(userToMap(u));
    std::sort(out.begin(), out.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value("name").toString().compare(b.toMap().value("name").toString(), Qt::CaseInsensitive) < 0;
    });
    return out;
}

QString AppController::userName(quint32 userId) const {
    auto it = users_.find(userId);
    return it == users_.end() ? QString() : QString::fromStdString(it->second.name);
}

QString AppController::currentChannelName() const { return channelModel_.nameOf(currentChannel_); }
QString AppController::voiceChannelName() const { return channelModel_.nameOf(voiceChannel_); }

// =============================================================== sohbet
// ---------------------------------------------------------- okundu bilgisi
QString AppController::currentConvKey() const {
    return currentDm_.isEmpty() ? QStringLiteral("c:%1").arg(currentChannel_) : "d:" + currentDm_.toLower();
}

QVariantList AppController::searchLoaded(const QString& query) const {
    QVariantList out;
    const QString q = query.trimmed();
    if (q.size() < 2) return out;
    static const QRegularExpression tagRe(QStringLiteral("<[^>]*>"));
    const auto& items = chatModel_.items();
    for (int i = int(items.size()) - 1; i >= 0 && out.size() < 50; --i) {
        const ChatItem& c = items[i];
        if (c.deleted) continue;
        // plain text from HTML: drop tags, unescape (for search/summary only)
        QString plain = QString(c.html).replace(QLatin1String("<br>"), QLatin1String(" ")).remove(tagRe);
        plain.replace(QLatin1String("&lt;"), QLatin1String("<")).replace(QLatin1String("&gt;"), QLatin1String(">"))
             .replace(QLatin1String("&quot;"), QLatin1String("\"")).replace(QLatin1String("&nbsp;"), QLatin1String(" "))
             .replace(QLatin1String("&amp;"), QLatin1String("&"));
        if (!c.fileName.isEmpty()) plain += ' ' + c.fileName;
        // Matching is on folded text (NFC/NFD, İ/ı, ß); the quote position shifts only on an exact match
        if (!textutil::fold(plain).contains(textutil::fold(q))) continue;
        int from = std::max(0, int(plain.indexOf(q, 0, Qt::CaseInsensitive)) - 30);
        if (from > 0 && plain.at(from).isLowSurrogate()) --from;
        QString snip = textutil::left(plain.mid(from), 110).simplified();
        if (from > 0) snip.prepend(QStringLiteral("…"));
        out.push_back(QVariantMap{{"messageId", qreal(c.messageId)}, {"row", i}, {"userName", c.userName},
                                  {"time", QDateTime::fromMSecsSinceEpoch(c.timestampMs).toString(QStringLiteral("d.MM HH:mm"))},
                                  {"snippet", snip}});
    }
    return out;
}

void AppController::captureUnreadMark(bool hadUnread) {
    unreadMark_ = 0;
    if (hadUnread) {
        const QString key = currentConvKey();
        quint64 mine = seenSent_.value(key);
        auto it = reads_.constFind(key);
        if (it != reads_.constEnd())
            for (auto r = it->constBegin(); r != it->constEnd(); ++r)
                if (r.key().compare(myName_, Qt::CaseInsensitive) == 0) mine = std::max(mine, r.value());
        unreadMark_ = mine;   // no divider if the read position is unknown (0)
    }
    updateFirstUnread();
}

void AppController::updateFirstUnread() {
    quint64 id = 0;
    if (unreadMark_) {
        const auto& items = chatModel_.items();
        auto pos = std::upper_bound(items.cbegin(), items.cend(), unreadMark_,
                                    [](quint64 v, const ChatItem& c) { return v < c.messageId; });
        for (; pos != items.cend(); ++pos)
            if (!pos->deleted && pos->userId != myId_) { id = pos->messageId; break; }
    }
    if (id != firstUnreadId_) {
        firstUnreadId_ = id;
        emit firstUnreadChanged();
    }
}

void AppController::refreshReadMarkers() {
    const auto& items = chatModel_.items();
    QVector<QStringList> per(items.size());
    auto it = reads_.constFind(currentConvKey());
    if (it != reads_.constEnd() && !items.isEmpty()) {
        for (auto r = it->constBegin(); r != it->constEnd(); ++r) {
            if (r.key().compare(myName_, Qt::CaseInsensitive) == 0) continue;
            // read position: the last message with id <= mark (the list is ascending)
            auto pos = std::upper_bound(items.cbegin(), items.cend(), r.value(),
                                        [](quint64 v, const ChatItem& c) { return v < c.messageId; });
            int idx = int(pos - items.cbegin()) - 1;
            while (idx >= 0 && items[idx].deleted) --idx;   // a deleted line is invisible: the one before
            if (idx < 0) continue;
            if (items[idx].userName.compare(r.key(), Qt::CaseInsensitive) == 0) continue;   // own message
            per[idx] << r.key();
        }
        for (auto& l : per)
            if (l.size() > 1) std::sort(l.begin(), l.end(), [](const QString& a, const QString& b) { return a.localeAwareCompare(b) < 0; });
    }
    chatModel_.setReaders(per);
}

void AppController::markSeen(quint64 messageId) {
    if (messageId == 0 || !control_->isConnected() || !windowActive()) return;
    const QString key = currentConvKey();
    if (messageId <= seenSent_.value(key)) return;
    if (seenPendingKey_ != key) {
        flushSeen();   // send another conversation's pending one first
        seenPendingKey_ = key;
        seenPending_ = 0;
    }
    seenPending_ = std::max(seenPending_, messageId);
    if (!seenTimer_->isActive()) seenTimer_->start();   // while scrolling, every 350 ms rather than every frame
}

void AppController::flushSeen() {
    if (seenPending_ == 0 || seenPendingKey_.isEmpty()) return;
    const quint64 id = seenPending_;
    const QString key = seenPendingKey_;
    seenPending_ = 0;
    if (id <= seenSent_.value(key) || !control_->isConnected()) return;
    seenSent_[key] = id;
    if (key.startsWith("c:")) control_->markRead(key.mid(2).toUInt(), {}, id);
    else control_->markRead(0, dmConvs_.value(key.mid(2)).name.isEmpty() ? key.mid(2) : dmConvs_.value(key.mid(2)).name, id);
}

QVariantList AppController::readersOf(quint64 messageId, const QString& author) const {
    QVariantList out;
    auto it = reads_.constFind(currentConvKey());
    if (it == reads_.constEnd()) return out;
    QStringList names;
    for (auto r = it->constBegin(); r != it->constEnd(); ++r) {
        if (r.value() < messageId) continue;
        if (r.key().compare(myName_, Qt::CaseInsensitive) == 0 || r.key().compare(author, Qt::CaseInsensitive) == 0) continue;
        names << r.key();
    }
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) { return a.localeAwareCompare(b) < 0; });
    for (const QString& n : names) out.append(QVariantMap{{"name", n}, {"avatar", avatarFor(n)}});
    return out;
}

void AppController::selectChannel(quint32 channelId) {
    if (!channels_.count(channelId)) return;
    const bool changed = currentChannel_ != channelId || !currentDm_.isEmpty();
    const bool hadUnread = channelModel_.unread(channelId) > 0;
    currentDm_.clear();
    currentChannel_ = channelId;
    if (changed) captureUnreadMark(hadUnread);
    channelModel_.setUnread(channelId, 0);
    if (changed) chatModel_.setItems(history_.value(channelId));
    if (!historyRequested_.value(channelId) && control_->isConnected()) {
        control_->requestHistory(channelId);
        historyRequested_[channelId] = true;
    }
    settings_->setValue("ui/lastChannel", channelId);
    if (changed) {
        emit currentChannelChanged();
        emit usersChanged(); // so roomMembers updates
        emit historyStateChanged();
        emit dmChanged();
    }
}

int AppController::maxChatBytes() const { return int(control_->maxChatBytes()); }

int AppController::utf8Size(const QString& text) const {
    // line breaks count as the single LF the server stores
    qsizetype crlf = 0;
    for (qsizetype i = 0; i + 1 < text.size(); ++i) if (text.at(i) == '\r' && text.at(i + 1) == '\n') ++crlf;
    return int(text.toUtf8().size() - crlf);
}

bool AppController::sendChat(const QString& text) {
    if (text.trimmed().isEmpty()) return false;   // nothing but whitespace: not sent, the box is left as it is
    if (!control_->isConnected()) {
        emit toast(tr("Bağlı değil: mesaj gönderilemedi, yazdığın metin korundu"), true);
        return false;
    }
    // The text is sent EXACTLY as typed or pasted (no trimming, no splitting): one logical message. CRLF becomes LF
    // (the server does the same); everything else - indentation, tabs, blank lines, trailing spaces - is kept.
    QString t = text;
    t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    t.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    const int bytes = t.toUtf8().size();
    const int limit = int(control_->maxChatBytes());
    if (bytes > limit) {
        if (limit <= int(proto::kMaxChatLength))
            emit toast(tr("Bu sunucu %1 bayttan uzun mesajları desteklemiyor (mesajın: %2 bayt). Sunucuyu güncelle ya da dosya olarak gönder.")
                           .arg(limit).arg(bytes), true);
        else
            emit toast(tr("Mesaj çok büyük: %1 bayt (en fazla %2). Dosya olarak gönder.").arg(bytes).arg(limit), true);
        return false;   // the text stays in the box
    }
    bool sent = false;
    if (!currentDm_.isEmpty()) sent = control_->sendDm(currentDm_, t);
    else if (currentChannel_) sent = control_->sendChat(currentChannel_, t);
    if (sent) {
        lastSentText_ = text;
        lastSent_.start();
    }
    return sent;
}

QVariantList AppController::richSegments(const QString& raw) const {
    const chatfmt::RichResult r = chatfmt::formatRich(raw, myName_);
    QVariantList out;
    out.reserve(r.segments.size());
    for (const chatfmt::Segment& s : r.segments) {
        if (!s.code) {
            out.push_back(QVariantMap{{"code", false}, {"html", s.html}});
        } else {
            out.push_back(QVariantMap{{"code", true}, {"lang", s.lang}, {"hl", chatfmt::canonicalLanguage(s.lang)},
                                      {"text", s.text}, {"preview", s.preview}, {"lines", s.lines}, {"plain", s.plain}});
        }
    }
    return out;
}

ChatItem AppController::toChatItem(const proto::ChatEntry& e) const {
    ChatItem it;
    it.messageId = e.messageId;
    it.userId = e.userId;
    it.userName = QString::fromStdString(e.userName);
    it.timestampMs = qint64(e.timestampMs);
    it.fileId = e.fileId;
    it.fileName = QString::fromStdString(e.fileName);
    it.fileSize = e.fileSize;
    it.fileAvailable = e.fileAvailable != 0;
    it.deleted = e.deleted != 0;
    if (it.deleted) return it;

    it.raw = QString::fromStdString(e.text);
    // Short messages of emoji only are shown large (never for a long text: nothing to scan then)
    if (e.text.size() <= 64) {
        const QString raw = it.raw.trimmed();
        int emojis = 0;
        bool onlyEmoji = !raw.isEmpty();
        for (char32_t cp : raw.toUcs4()) {
            if (cp == ' ' || cp == 0xFE0F || cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF)) continue;
            const bool emoji = (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0x2600 && cp <= 0x27BF) ||
                               (cp >= 0x2B00 && cp <= 0x2BFF) || (cp >= 0x2300 && cp <= 0x23FF) || cp == 0x2764;
            if (!emoji) { onlyEmoji = false; break; }
            ++emojis;
        }
        it.emojiOnly = onlyEmoji && emojis > 0 && emojis <= 8;
    }

    // Formatting (escaping, links, inline code, @mention): ChatFormat.cpp, tested by test_ui_models
    if (chatfmt::isRich(it.raw)) {
        // long text or a code block: shown by segments (MessageBody.qml); html only feeds the link previews
        const chatfmt::RichResult rr = chatfmt::formatRich(it.raw, myName_);
        it.rich = true;
        it.mentionsMe = rr.mentionsMe;
        it.html = rr.linkHtml.left(20000);
        return it;
    }
    const chatfmt::Result f = chatfmt::format(it.raw, myName_);
    it.mentionsMe = f.mentionsMe;
    it.html = f.html;
    return it;
}

void AppController::onChatMessage(const proto::ChatEntry& e) {
    if (e.channelId == 0 && !e.toName.empty()) {
        const QString from = QString::fromStdString(e.userName);
        const QString to = QString::fromStdString(e.toName);
        const bool mine = from.compare(myName_, Qt::CaseInsensitive) == 0;
        const QString peer = mine ? to : from;
        const QString key = peer.toLower();
        const ChatItem item = toChatItem(e);
        auto& list = dmHistory_[key];
        list.push_back(item);
        if (list.size() > 2000) list.remove(0, list.size() - 2000);
        DmConv& c = dmConvs_[key];
        c.name = peer;
        c.lastTs = e.timestampMs;
        const bool viewing = currentDm_.compare(peer, Qt::CaseInsensitive) == 0;
        if (viewing) chatModel_.append(item);
        if (!mine) clearTyper("d:" + key, from);
        if (!mine && (!viewing || !windowActive())) {
            cue(CueMention);
            if (!viewing) ++c.unread;
            notifyUser(tr("%1 (özel mesaj)").arg(from),
                       item.fileId ? tr("📎 %1").arg(textutil::displayFileName(item.fileName)) : textutil::left(QString::fromStdString(e.text), 140));
        }
        emit dmChanged();
        emit chatMessageArrived(0, from, false);
        return;
    }
    if (!channels_.count(e.channelId)) return;
    const ChatItem item = toChatItem(e);
    auto& list = history_[e.channelId];
    list.push_back(item);
    if (list.size() > 1000) list.remove(0, list.size() - 1000);

    // While a DM is open currentChannel_ still shows the last room: a room message must not be added to the DM view (H1)
    if (currentDm_.isEmpty() && e.channelId == currentChannel_) {
        chatModel_.append(item);
    } else {
        channelModel_.addUnread(e.channelId, item.mentionsMe && e.userId != myId_);
    }
    if (e.userId != myId_) {
        clearTyper("c:" + QString::number(e.channelId), item.userName);
        const bool viewingChannel = currentDm_.isEmpty() && e.channelId == currentChannel_;
        if (item.mentionsMe) cue(CueMention);
        else if (!viewingChannel || !windowActive()) cue(CueMessage);
        // Flash the taskbar if the window is in the background
        const auto wins = QGuiApplication::topLevelWindows();
        if (!wins.isEmpty() && !wins.first()->isActive()) wins.first()->alert(0);
        if (item.mentionsMe)
            notifyUser(tr("%1 seni andı (#%2)").arg(item.userName, channelModel_.nameOf(e.channelId)),
                       textutil::left(QString::fromStdString(e.text), 140));
    }
    emit chatMessageArrived(e.channelId, item.userName, item.mentionsMe);
}

void AppController::onChatHistory(quint32 channelId, quint64 beforeId, bool hasMore,
                                  const std::vector<proto::ChatEntry>& entries) {
    if (!channels_.count(channelId)) return;
    const QString key = "c:" + QString::number(channelId);
    historyHasMore_[key] = hasMore;
    historyLoading_ = false;
    QVector<ChatItem> items;
    for (const auto& e : entries) items.push_back(toChatItem(e));
    auto& list = history_[channelId];
    const bool viewing = currentDm_.isEmpty() && channelId == currentChannel_;
    const QVector<ChatItem> shown = mergeHistory(list, std::move(items), beforeId);   // shared pure logic (HistoryMerge.h)
    if (viewing) {
        if (beforeId == 0) chatModel_.setItems(shown);
        else {
            chatModel_.prepend(shown);
            emit historyPrepended(int(shown.size()));
        }
    }
    emit historyStateChanged();
}

void AppController::onDmHistory(const QString& peer, quint64 beforeId, bool hasMore,
                                const std::vector<proto::ChatEntry>& entries) {
    const QString key = peer.toLower();
    historyHasMore_["d:" + key] = hasMore;
    historyLoading_ = false;
    QVector<ChatItem> items;
    for (const auto& e : entries) items.push_back(toChatItem(e));
    auto& list = dmHistory_[key];
    const bool viewing = currentDm_.compare(peer, Qt::CaseInsensitive) == 0;
    const QVector<ChatItem> shown = mergeHistory(list, std::move(items), beforeId);   // shared pure logic (HistoryMerge.h)
    if (viewing) {
        if (beforeId == 0) chatModel_.setItems(shown);
        else {
            chatModel_.prepend(shown);
            emit historyPrepended(int(shown.size()));
        }
    }
    emit historyStateChanged();
}

void AppController::createChannel(const QString& name, const QString& color, const QString& icon) {
    const QString n = name.simplified();
    if (n.isEmpty()) return;
    if (n.toUtf8().size() > int(proto::kMaxChannelName)) { emit toast(tr("Oda adı çok uzun"), true); return; }
    quint32 c = 0;
    if (!color.isEmpty()) {
        const QColor qc(color);
        if (qc.isValid()) c = 0xFF000000u | (qc.rgb() & 0xFFFFFF);
    }
    control_->createChannel(n, c, icon);
}

void AppController::deleteChannel(quint32 channelId) { control_->deleteChannel(channelId); }

void AppController::updateChannel(quint32 channelId, const QString& name, const QString& color, const QString& icon) {
    const QString n = name.simplified();
    if (n.isEmpty()) { emit toast(tr("Oda adı boş olamaz"), true); return; }
    if (n.toUtf8().size() > int(proto::kMaxChannelName)) { emit toast(tr("Oda adı çok uzun"), true); return; }
    quint32 c = 0;
    if (!color.isEmpty()) {
        const QColor qc(color);
        if (qc.isValid()) c = 0xFF000000u | (qc.rgb() & 0xFFFFFF);
    }
    control_->updateChannel(channelId, n, c, icon);
}

// ================================================================== ses
void AppController::joinVoice(quint32 channelId) {
    if (!control_->isConnected() || !channels_.count(channelId) || voiceChannel_ == channelId) return;
    control_->joinChannel(channelId);
}

void AppController::leaveVoice() {
    if (!voiceChannel_) return;
    if (streaming_) stopStream();
    control_->leaveChannel();
}

void AppController::toggleMute() {
    if (deafened_) {
        // Discord behaviour: unmuting while deafened also removes deafen
        deafened_ = false;
        muted_ = false;
    } else {
        muted_ = !muted_;
    }
    audio_->setMuted(muted_);
    audio_->setDeafened(deafened_);
    cue(muted_ ? CueMute : CueUnmute);
    sendSelfState();
    emit selfStateChanged();
}

void AppController::toggleDeafen() {
    deafened_ = !deafened_;
    audio_->setDeafened(deafened_);
    audio_->setMuted(muted_);
    cue(deafened_ ? CueMute : CueUnmute);
    sendSelfState();
    emit selfStateChanged();
}

void AppController::sendSelfState() {
    if (!control_->isConnected()) return;
    quint8 f = 0;
    if (muted_ || deafened_) f |= proto::FlagMuted;
    if (deafened_) f |= proto::FlagDeafened;
    control_->setState(f);
}

QStringList AppController::inputDevices() const {
    QStringList l;
    for (const auto& s : AudioEngine::inputDevices()) l << QString::fromStdString(s);
    return l;
}

QStringList AppController::outputDevices() const {
    QStringList l;
    for (const auto& s : AudioEngine::outputDevices()) l << QString::fromStdString(s);
    return l;
}

void AppController::setUserVolume(quint32 userId, int percent) {
    percent = std::clamp(percent, 0, 200);
    const QString name = userName(userId);
    if (!name.isEmpty()) settings_->setValue("volumes/" + name, percent);
    audio_->setUserVolume(userId, percent / 100.0f);
}

int AppController::userVolume(quint32 userId) const {
    const QVariant v = settings_->value("volumes/" + userName(userId));
    return v.isValid() ? v.toInt() : 100;
}

void AppController::setStreamVolume(quint32 userId, int percent) {
    audio_->setStreamVolume(userId, std::clamp(percent, 0, 200) / 100.0f);
}

void AppController::setPttPressed(bool pressed) {
    pttUiPressed_ = pressed;
    audio_->setPttPressed(pressed);
}

void AppController::setPttKey(int qtKey, const QString& displayName) {
    settings_->setValue("audio/pttKey", qtKey);
    settings_->setValue("audio/pttKeyName", displayName);
}

QString AppController::keyName(int qtKey) const {
    if (qtKey <= 0) return {};
    return QKeySequence(qtKey).toString(QKeySequence::NativeText);
}

void AppController::applyAudioSettings() {
    ++audioEpoch_;   // the user changed a device/setting: the Self-Healing budget is renewed
    AudioEngine::Config c;
    c.inputDevice = settings_->value("audio/inputDevice").toString().toStdString();
    c.outputDevice = settings_->value("audio/outputDevice").toString().toStdString();
    c.inputGain = settings_->value("audio/inputGain").toFloat() / 100.0f;
    c.outputVolume = settings_->value("audio/outputVolume").toFloat() / 100.0f;
    c.noiseSuppression = settings_->value("audio/noiseSuppression").toBool();
    c.noiseStrength = settings_->value("audio/noiseStrength").toFloat() / 100.0f;
    c.mode = AudioEngine::VoiceMode(std::clamp(settings_->value("audio/voiceMode").toInt(), 0, 2));
    c.vadThresholdDb = settings_->value("audio/vadThreshold").toFloat();
    c.bitrateKbps = settings_->value("audio/bitrate").toInt();
    c.fec = settings_->value("audio/fec").toBool();
    c.musicMode = settings_->value("audio/musicMode").toBool();
    c.pttNativeKey = qtKeyToNativeVk(settings_->value("audio/pttKey").toInt());
    c.pttReleaseMs = settings_->value("audio/pttReleaseMs").toInt();
    c.echoCancel = settings_->value("audio/echoCancel").toBool();
    c.lowLatency = settings_->value("audio/lowLatency").toBool();
    c.highPass = settings_->value("audio/highPass").toBool();
    c.transientLevel = std::clamp(settings_->value("audio/transientSuppression").toInt(), 0, 2);
    c.distanceGate = settings_->value("audio/distanceGate").toBool();
    c.distanceGateDb = settings_->value("audio/distanceGateDb").toFloat();
    pttKey_ = settings_->value("audio/pttKey").toInt();
    voiceMode_ = int(c.mode);
    audio_->applyConfig(c); // if the engine has not started it only stores the configuration
}

void AppController::setMicTest(bool on) {
    if (micTest_ == on) return;
    micTest_ = on;
    audio_->setMonitor(on);
    emit micTestChanged();
}

void AppController::setLevelMeterActive(bool on) {
    audio_->setLevelMeterDemand(on);
}

bool AppController::loopbackSupported() const { return AudioEngine::loopbackSupported(); }
bool AppController::noiseSuppressionAvailable() const { return AudioEngine::noiseSuppressionAvailable(); }
bool AppController::globalPttSupported() const { return platform::supportsGlobalKeyPolling(); }
bool AppController::udpOk() const { return transport_ && transport_->confirmed(); }

void AppController::cue(int c) {
    // sound events can be switched on/off separately
    // do not disturb: message/mention sounds are silent (voice room feedback such as join and microphone continues)
    if ((c == CueMessage || c == CueMention) && settings_->value("ui/dnd").toBool()) return;
    if (c == CueMessage) { if (!settings_->value("sound/messages").toBool()) return; }
    else if (c == CueMention) { if (!settings_->value("sound/mentions").toBool()) return; }
    else if (!settings_->value("audio/cues").toBool()) return;
    // message/mention, stream and room join: the sound chosen from the library; the rest use the sound theme
    const QString slot = (c == CueMessage || c == CueMention) ? QStringLiteral("message")
                       : c == CueStream ? QStringLiteral("stream") : c == CueJoin ? QStringLiteral("join") : QString();
    if (!slot.isEmpty()) {
        if (auto pcm = sounds_->pcm(soundForSlot(slot))) {
            audio_->playClip(std::move(pcm), settings_->value("sound/volume").toFloat() / 100.0f);
            return;
        }
    }
    audio_->playCue(AudioEngine::Cue(c));
}

// ---------------------------------------------------------- notification sound library
QString AppController::soundKey(const QString& slot) {
    return slot == QLatin1String("stream") ? QStringLiteral("sound/clipStream")
         : slot == QLatin1String("join") ? QStringLiteral("sound/clipJoin") : QStringLiteral("sound/clipMessage");
}

QString AppController::defaultSoundForSlot(const QString& slot) const {
    // defaults: the files in the project's sounds/ folder; a soft synthesized sound if the build has none
    const bool stream = slot == QLatin1String("stream"), join = slot == QLatin1String("join");
    const QString bundled = stream ? QStringLiteral("wav:Stream.wav") : join ? QStringLiteral("wav:User joined.wav")
                                                                             : QStringLiteral("wav:Message.wav");
    if (sounds_->contains(bundled)) return bundled;
    return stream ? QStringLiteral("soft:rise") : join ? QStringLiteral("soft:kalimba") : QStringLiteral("soft:softnotify");
}

QString AppController::soundForSlot(const QString& slot) const {
    const QString id = settings_->value(soundKey(slot)).toString();
    return !id.isEmpty() && sounds_->contains(id) ? id : defaultSoundForSlot(slot);
}

void AppController::setSoundForSlot(const QString& slot, const QString& id) {
    if (!sounds_->contains(id)) return;
    // save empty if it equals the default: if the default changes (new version) it follows by itself
    settings_->setValue(soundKey(slot), id == defaultSoundForSlot(slot) ? QString() : id);
    ++soundsRevision_;
    emit soundsChanged();
}

void AppController::resetSounds() {
    for (const char* s : {"message", "stream", "join"}) settings_->setValue(soundKey(QLatin1String(s)), QString());
    ++soundsRevision_;
    emit soundsChanged();
}

QVariantList AppController::soundList() const { return sounds_->list(); }
QString AppController::soundTitle(const QString& id) const { return sounds_->title(id); }

int AppController::playSound(const QString& id) {
    auto pcm = sounds_->pcm(id);
    if (!pcm) {
        emit toast(tr("Ses çalınamadı"), true);
        return 0;
    }
    const int ms = int(pcm->size() / 2 * 1000 / 48000);
    audio_->playClip(std::move(pcm), settings_->value("sound/volume").toFloat() / 100.0f);
    return ms;
}

void AppController::stopSoundPreview() { audio_->playClip(nullptr, 0.0f); }

QString AppController::importSound(const QString& pathOrUrl) {
    QString path = pathOrUrl;
    if (path.startsWith("file:", Qt::CaseInsensitive)) path = QUrl(path).toLocalFile();
    QString err;
    const QString id = sounds_->importFile(path, &err);
    if (id.isEmpty()) {
        emit toast(err, true);
        return {};
    }
    ++soundsRevision_;
    emit soundsChanged();
    return id;
}

void AppController::removeSound(const QString& id) {
    sounds_->removeCustom(id);
    // events using this sound return to the default (soundForSlot does not find it in the library)
    for (const char* s : {"message", "stream", "join"})
        if (settings_->value(soundKey(QLatin1String(s))).toString() == id) settings_->setValue(soundKey(QLatin1String(s)), QString());
    ++soundsRevision_;
    emit soundsChanged();
}

void AppController::previewSound(int theme, int event) {
    const float gain = settings_->value("sound/volume").toFloat() / 100.0f;
    audio_->playCue(AudioEngine::Cue(std::clamp(event, 0, int(CueMention))), theme, gain);
}

void AppController::applySoundSettings() {
    audio_->setCueTheme(settings_->value("sound/theme").toInt(), settings_->value("sound/volume").toFloat() / 100.0f);
}

int AppController::keyboardModifiers() const { return int(QGuiApplication::queryKeyboardModifiers()); }

// ---------------------------------------------------------------- typing...
void AppController::notifyTyping() {
    if (!control_->isConnected()) return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastTypingSentMs_ < 2500) return;
    lastTypingSentMs_ = now;
    control_->sendTyping(currentDm_.isEmpty() ? currentChannel_ : 0, currentDm_);
}

QString AppController::typingKeyCurrent() const {
    return currentDm_.isEmpty() ? "c:" + QString::number(currentChannel_) : "d:" + currentDm_.toLower();
}

void AppController::onTyping(quint32 channelId, const QString& dmPeer, quint32 userId, const QString& name) {
    if (userId == myId_) return;
    const QString key = channelId ? "c:" + QString::number(channelId) : "d:" + dmPeer.toLower();
    typers_[key][name] = QDateTime::currentMSecsSinceEpoch() + 6000;
    updateTyping();
}

void AppController::clearTyper(const QString& key, const QString& name) {
    auto it = typers_.find(key);
    if (it == typers_.end()) return;
    if (it->remove(name)) updateTyping();
}

void AppController::updateTyping() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool any = false;
    for (auto it = typers_.begin(); it != typers_.end();) {
        for (auto n = it->begin(); n != it->end();) n = n.value() < now ? it->erase(n) : std::next(n);
        if (it->isEmpty()) it = typers_.erase(it);
        else { any = true; ++it; }
    }
    const QString text = typingTextNow();
    if (text != typingText_) {
        typingText_ = text;
        emit typingChanged();
    }
    if (any) QTimer::singleShot(1000, this, &AppController::updateTyping);
}

QString AppController::typingTextNow() const {
    const QStringList names = typers_.value(typingKeyCurrent()).keys();
    if (names.size() == 1) return tr("%1 yazıyor").arg(names[0]);
    if (names.size() == 2) return tr("%1 ve %2 yazıyor").arg(names[0], names[1]);
    return names.size() > 2 ? tr("Birkaç kişi yazıyor") : QString();
}

// Language changed: texts produced and stored/read in C++ are refreshed. Connection, audio and stream are untouched.
// Notices/status texts published earlier (toast, last error) stay in the old language.
void AppController::retranslate() {
    chatModel_.refreshDates();
    sounds_->retranslate();
    ++soundsRevision_;
    emit soundsChanged();
    typingText_ = typingTextNow();
    emit typingChanged();
    emit serverInfoChanged();
    emit dmChanged();
    emit usersChanged();
    activities_->retranslate();
}

// ================================================================= stream
void AppController::refreshCaptureThumbnails() {
    if (thumbsBusy_->exchange(true)) return;
    const std::vector<CaptureSource> sources = lastSources_;
    // Drop previews left from the previous list: only current sources are kept.
    {
        QSet<QString> keep;
        keep.reserve(int(sources.size()));
        for (const auto& s : sources) keep.insert(QString::fromStdString(s.id));
        CaptureThumbProvider::retain(keep);
    }
    auto busy = thumbsBusy_;
    QPointer<AppController> self(this);
    QThreadPool::globalInstance()->start([sources, busy, self] {
        int done = 0;
        for (const auto& s : sources) {
            CaptureThumbnail t;
            if (captureThumbnail(s, 400, 225, t) && t.width > 0) {
                QImage img(t.bgra.data(), t.width, t.height, t.width * 4, QImage::Format_RGB32);
                CaptureThumbProvider::put(QString::fromStdString(s.id), img.copy());
            }
            // the first screens show at once, then update in bulk
            if (++done == 2 || done % 6 == 0)
                QMetaObject::invokeMethod(qApp, [self] { if (self) { ++self->thumbsRev_; emit self->thumbsChanged(); } });
        }
        busy->store(false);
        QMetaObject::invokeMethod(qApp, [self] { if (self) { ++self->thumbsRev_; emit self->thumbsChanged(); } });
    });
}

void AppController::fetchRemoteAttachments(const QStringList& urls) {
    if (!nam_) nam_ = new QNetworkAccessManager(this);
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/paste";
    QDir().mkpath(dir);
    for (const QString& raw : urls) {
        const QString u = raw.trimmed();
        // data:image/png;base64,....
        if (u.startsWith("data:", Qt::CaseInsensitive)) {
            const int comma = u.indexOf(',');
            const QString meta = u.mid(5, comma - 5);
            if (comma < 0 || !meta.contains(";base64")) { emit remoteAttachmentFailed(u.left(60), tr("Desteklenmeyen veri")); continue; }
            const QByteArray data = QByteArray::fromBase64(u.mid(comma + 1).toLatin1());
            const QString mime = meta.section(';', 0, 0);
            const QString ext = mime.section('/', 1).replace("jpeg", "jpg").replace("svg+xml", "svg");
            const QString path = dir + QStringLiteral("/gorsel-%1.%2").arg(QDateTime::currentMSecsSinceEpoch()).arg(ext.isEmpty() ? "bin" : ext);
            QFile f(path);
            if (data.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
                emit remoteAttachmentFailed(u.left(60), tr("Kaydedilemedi"));
                continue;
            }
            f.close();
            emit remoteAttachmentReady(path);
            continue;
        }
        const QUrl url = QUrl::fromUserInput(u);
        if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https")) {
            emit remoteAttachmentFailed(u, tr("Geçersiz bağlantı"));
            continue;
        }
        QNetworkRequest req(url);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setMaximumRedirectsAllowed(8);
        // some sites (Discord CDN, Tenor...) return 403 to non-browser clients
        req.setHeader(QNetworkRequest::UserAgentHeader,
                      "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124 Safari/537.36 Sona");
        req.setRawHeader("Accept", "image/avif,image/webp,image/apng,image/*,*/*;q=0.8");
        req.setTransferTimeout(30000);
        QNetworkReply* reply = nam_->get(req);
        emit toast(tr("İndiriliyor: %1").arg(url.fileName().isEmpty() ? url.host() : url.fileName()), false);
        constexpr qint64 kMax = 100ll * 1024 * 1024;
        connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64 total) {
            if (got > kMax || total > kMax) reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, url, dir] {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                emit remoteAttachmentFailed(url.toString(), reply->error() == QNetworkReply::OperationCanceledError
                                                                 ? tr("Dosya çok büyük (en fazla 100 MB)") : reply->errorString());
                return;
            }
            const QByteArray data = reply->readAll();
            const QString ctype = reply->header(QNetworkRequest::ContentTypeHeader).toString().section(';', 0, 0).trimmed().toLower();
            if (ctype.startsWith("text/html")) {
                emit remoteAttachmentFailed(url.toString(), tr("Bu bağlantı bir dosya değil, bir web sayfası"));
                return;
            }
            // file name: Content-Disposition > URL path > content type
            QString name;
            const QString cd = QString::fromLatin1(reply->rawHeader("Content-Disposition"));
            static const QRegularExpression fnRe(QStringLiteral(R"(filename\*?=(?:UTF-8'')?"?([^";]+))"),
                                                 QRegularExpression::CaseInsensitiveOption);
            if (const auto m = fnRe.match(cd); m.hasMatch()) name = QUrl::fromPercentEncoding(m.captured(1).toUtf8());
            if (name.isEmpty()) name = QUrl::fromPercentEncoding(reply->url().fileName().toUtf8());
            name.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|])")), "_");
            static const QHash<QString, QString> extOf = {
                {"image/gif", "gif"}, {"image/png", "png"}, {"image/jpeg", "jpg"}, {"image/webp", "webp"},
                {"image/bmp", "bmp"}, {"image/svg+xml", "svg"}, {"video/mp4", "mp4"}, {"video/webm", "webm"},
                {"application/pdf", "pdf"}, {"application/zip", "zip"}};
            const QString want = extOf.value(ctype);
            if (name.isEmpty()) name = QStringLiteral("indirilen");
            if (!want.isEmpty() && QFileInfo(name).suffix().toLower() != want &&
                !(want == "jpg" && QFileInfo(name).suffix().toLower() == "jpeg"))
                name = QFileInfo(name).completeBaseName() + "." + want;
            if (name.size() > 120) name = name.right(120);
            QString path = dir + "/" + name;
            for (int i = 2; QFileInfo::exists(path); ++i)
                path = dir + "/" + QFileInfo(name).completeBaseName() + QStringLiteral(" (%1).").arg(i) + QFileInfo(name).suffix();
            QFile f(path);
            if (data.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
                emit remoteAttachmentFailed(url.toString(), tr("Kaydedilemedi"));
                return;
            }
            f.close();
            emit remoteAttachmentReady(path);
        });
    }
}

QVariantList AppController::captureSources() {
    // Test/privacy: TELSIZ_NO_CAPTURE=1 never produces the real screen/window list or thumbnails
    if (qEnvironmentVariableIntValue("TELSIZ_NO_CAPTURE") == 1) lastSources_.clear();
    else lastSources_ = enumerateCaptureSources();
    QVariantList out;
    for (const auto& s : lastSources_) {
        out.push_back(QVariantMap{{"id", QString::fromStdString(s.id)},
                                  {"name", QString::fromStdString(s.name)},
                                  {"kind", s.kind == CaptureSource::Kind::Monitor ? "monitor" : "window"},
                                  {"width", s.width},
                                  {"height", s.height},
                                  {"primary", s.primary}});
    }
    return out;
}

QStringList AppController::availableEncoders() const {
    QStringList l;
    for (const auto& e : StreamSender::availableEncoders()) l << QString::fromStdString(e);
    return l;
}

bool AppController::startStream(const QString& sourceId, int resolution, int fps, int bitrateKbps, bool withAudio) {
    if (!control_->isConnected() || !transport_) {
        emit toast(tr("Önce bir sunucuya bağlanın"), true);
        return false;
    }
    if (!voiceChannel_) {
        emit toast(tr("Yayın başlatmak için bir ses odasına katılın"), true);
        return false;
    }
    if (lastSources_.empty()) lastSources_ = enumerateCaptureSources();
    const auto it = std::find_if(lastSources_.begin(), lastSources_.end(),
                                 [&](const CaptureSource& s) { return s.id == sourceId.toStdString(); });
    if (it == lastSources_.end()) {
        emit toast(tr("Kaynak bulunamadı"), true);
        return false;
    }
    if (streaming_) stopStream();

    StreamSender::Config cfg;
    cfg.source = *it;
    cfg.targetHeight = resolution;
    cfg.fps = fps;
    cfg.bitrateKbps = std::clamp(bitrateKbps, 500, 50000);
    cfg.encoder = settings_->value("stream/encoder").toString().toStdString();
    cfg.drawCursor = settings_->value("stream/cursor").toBool();
    cfg.gpuEncode = settings_->value("stream/gpuEncode").toBool() ||
                    qEnvironmentVariableIntValue("TELSIZ_GPU_ENCODE") == 1;   // deneysel; kurulamazsa CPU yolu

    // Quality policy: 0 Quality First (default), 1 Constant Quality, 2 Balanced (old algorithm)
    sender_->setQualityMode(std::clamp(settings_->value("stream/qualityMode").toInt(), 0, 2));
    std::shared_ptr<MediaTransport> t = transport_;
    std::string err;
    // F1: the error callback belongs to the generation of THIS stream only. bumpAdaptGen() right after a successful start increases it,
    // so a late (queued) error from the old stream does not stop a newer one.
    const uint32_t streamGen = adaptGen_ + 1;
    const bool ok = sender_->start(
        cfg, myId_, [t](const uint8_t* d, size_t n) { t->send(d, n); },
        [this, streamGen](const std::string& msg) {
            QMetaObject::invokeMethod(this, [this, streamGen, m = QString::fromStdString(msg)] {
                if (!streaming_ || adaptGen_ != streamGen) return;
                stopStream();
                emit toast(tr("Yayın durdu: %1").arg(QCoreApplication::translate("Engine", m.toUtf8().constData())), true);
            }, Qt::QueuedConnection);
        },
        &err);
    if (!ok) {
        emit toast(tr("Yayın başlatılamadı: %1").arg(QCoreApplication::translate("Engine", err.c_str())), true);
        return false;
    }

    bool audioOk = false;
    if (withAudio && AudioEngine::loopbackSupported()) {
        std::string aerr;
        audioOk = audio_->startStreamAudio(&aerr);
        if (!audioOk) emit toast(QString::fromStdString(aerr), true);
    }
    control_->startStream(sender_->outputWidth(), sender_->outputHeight(), cfg.fps, audioOk);
    settings_->setValue("stream/resolution", resolution);
    settings_->setValue("stream/fps", fps);
    settings_->setValue("stream/bitrate", bitrateKbps);
    settings_->setValue("stream/audio", withAudio);
    bumpAdaptGen();   // new stream: old decisions/windows are invalid
    streaming_ = true;
    emit streamingChanged();
    cue(CueStream);
    if (!shareHighlight_) shareHighlight_ = new ShareHighlight(this);
    ShareHighlight::Target frame;
    if (ShareHighlight::targetFor(cfg.source.id, QRect(cfg.source.x, cfg.source.y, cfg.source.width, cfg.source.height), frame))
        shareHighlight_->start(frame);
    return true;
}

void AppController::stopStream() {
    bumpAdaptGen();
    if (shareHighlight_) shareHighlight_->cancel();
    sender_->stop();
    audio_->stopStreamAudio();
    if (control_->isConnected() && streaming_) control_->stopStream();
    if (streaming_) {
        streaming_ = false;
        emit streamingChanged();
    }
}

void AppController::setStreamBitrate(int kbps) {
    if (streaming_) sender_->setBitrate(std::clamp(kbps, 500, 50000));
}

QVariantMap AppController::ownStreamStats() const {
    if (!streaming_) return {};
    const auto s = sender_->stats();
    const auto q = sender_->quality();
    return {{"width", s.width},   {"height", s.height},     {"fps", qRound(s.fps)},
            {"kbps", qRound(s.kbps)}, {"encodeMs", QString::number(s.encodeMs, 'f', 1)},
            {"encoder", QString::fromStdString(s.encoder)}, {"capture", QString::fromStdString(s.capture)},
            {"targetKbps", q.kbps}, {"targetFps", q.fps}, {"degraded", q.degraded},
            {"worstLossPct", q.worstLossPermille / 10.0},
            // diagnostics (no new counter/timer; adaptTick's last decision)
            {"userKbps", q.userKbps}, {"sentKbps", q.sentKbps}, {"limitReason", q.reason}, {"qualityMode", q.mode},
            {"insufficient", q.insufficient}, {"weakViewers", q.weakViewers}, {"validViewers", q.validViewers},
            {"feedbackAgeMs", q.feedbackAgeMs}, {"pacerWaitMs", q.pacerWaitMs}, {"queueDelayMs", q.queueDelayMs},
            {"fecK", q.fecK},
            {"aeadDropped", transport_ ? qulonglong(transport_->rxRejected()) : qulonglong(0)},
            {"sendFail", transport_ ? qulonglong(transport_->sendFailures()) : qulonglong(0)}};
}

void AppController::watchStream(quint32 userId) {
    if (userId == myId_ || !control_->isConnected()) return;
    auto uit = users_.find(userId);
    if (uit == users_.end() || !(uit->second.flags & proto::FlagStreaming)) return;
    emit watchRequested();
    if (receivers_.contains(userId)) return;
    // sole owner is ReceiverSet (unique_ptr); NO QObject parent. Created on the main thread (affinity: GUI)
    auto rx = std::make_unique<StreamReceiver>(userId, nullptr);
    StreamReceiver* r = rx.get();
    connect(r, &StreamReceiver::keyframeNeeded, this, [this](quint32 id) { control_->requestKeyframe(id); });
    if (transport_) {
        std::weak_ptr<MediaTransport> wt = transport_;
        r->setNackSink([wt](const uint8_t* d, size_t n) { if (auto t = wt.lock()) t->send(d, n); }, myId_);
        r->setRttMs(transport_->rttMs());
    }
    r->setPresentationPaused(windowMoving_);
    r->setHiddenPaused(rt_.resourceApplied().has(resource::kPauseHiddenPresentation),
                       rt_.resourceApplied().has(resource::kThrottleHiddenTransfer));
    if (!receivers_.insert(userId, rx)) return;   // no duplicate registration possible (main thread); rx is freed here
    const auto& u = uit->second;
    streamModel_.add({userId, QString::fromStdString(u.name), u.streamWidth, u.streamHeight, u.streamFps,
                      u.streamHasAudio != 0, int(u.streamKbps), u.streamDegraded != 0});
    control_->subscribeStream(userId);
    control_->requestKeyframe(userId);
    emit usersChanged();
}

void AppController::unwatchStream(quint32 userId) { dropWatch(userId, true); }

void AppController::onStreamStarted(quint32 userId, int w, int h, int fps, bool audio) {
    auto it = users_.find(userId);
    if (it == users_.end()) return;
    auto& u = it->second;
    const bool wasStreaming = (u.flags & proto::FlagStreaming) != 0;
    u.flags |= proto::FlagStreaming;
    u.streamWidth = uint16_t(w);
    u.streamHeight = uint16_t(h);
    u.streamFps = uint8_t(fps);
    u.streamHasAudio = audio ? 1 : 0;
    u.streamKbps = 0;
    u.streamDegraded = 0;
    if (streamModel_.contains(userId))
        streamModel_.update({userId, QString::fromStdString(u.name), w, h, fps, audio, 0, false});
    if (userId != myId_ && !wasStreaming) {
        if (voiceChannel_ && u.channelId == voiceChannel_) cue(CueStream);
        emit toast(tr("%1 ekran paylaşımı başlattı").arg(QString::fromStdString(u.name)), false);
    }
    refreshChannelUsers();
}

void AppController::onStreamStopped(quint32 userId) {
    auto it = users_.find(userId);
    if (it != users_.end()) {
        it->second.flags &= uint8_t(~proto::FlagStreaming);
        it->second.streamWidth = it->second.streamHeight = 0;
    }
    // So a finished watched stream does not vanish without explanation: a short notice
    const bool watched = receivers_.contains(userId);
    if (watched && userId != myId_) emit toast(tr("%1 yayını sona erdi").arg(userName(userId)), false);
    dropWatch(userId, false);
    refreshChannelUsers();
}

void AppController::dropWatch(quint32 userId, bool notifyServer) {
    std::unique_ptr<StreamReceiver> r = receivers_.take(userId);   // ownership moves outside the lock
    if (!r) return;
    if (notifyServer && control_->isConnected()) control_->unsubscribeStream(userId);
    r.reset();   // decoder thread join + QObject destruction: OUTSIDE the lock
    streamModel_.remove(userId);
    audio_->removeStreamAudio(userId);
    if (focusedStream_ == userId) setFocusedStream(0);
    emit usersChanged();
}

bool AppController::isWatching(quint32 userId) const { return streamModel_.contains(userId); }

void AppController::attachStreamSink(quint32 userId, QObject* videoSink) {
    auto* sink = qobject_cast<QVideoSink*>(videoSink);
    // outside the lock: setVideoSink calls QVideoSink::setVideoFrame (external callbacks must not be under the lock)
    if (StreamReceiver* r = receivers_.getOwner(userId)) r->setVideoSink(sink);
}

QVariantMap AppController::streamStats(quint32 userId) const {
    StreamReceiver* r = receivers_.getOwner(userId);   // outside the lock: building the QVariantMap must not be under the lock
    if (!r) return {};
    QVariantMap m = r->stats();
    m["hasFrame"] = r->hasFrame();
    return m;
}

void AppController::setFocusedStream(quint32 id) {
    if (focusedStream_ == id) return;
    focusedStream_ = id;
    emit focusedStreamChanged();
}

// ============================================================ timers
void AppController::onTick() {
    // E3 (resource management): with the window hidden/minimized, level and speaking indicators are for the interface only;
    // their computation and signals are skipped. Audio engine and PTT polling unaffected. The first tick after showing publishes current values.
    if (!uiQuiet_) {
        const float db = audio_->inputLevelDb();
        const qreal lvl = std::clamp((qreal(db) + 80.0) / 80.0, 0.0, 1.0);
        if (std::abs(lvl - inputLevel_) > 0.005) {
            inputLevel_ = lvl;
            inputLevelDb_ = db;
            emit inputLevelChanged();
        }

        const bool self = audio_->localSpeaking();
        auto ids = audio_->speakingUsers();
        if (self && myId_) ids.push_back(myId_);
        std::sort(ids.begin(), ids.end());
        QVariantList list;
        for (auto id : ids) list.push_back(id);
        if (list != speaking_ || self != selfSpeaking_) {
            speaking_ = list;
            selfSpeaking_ = self;
            emit speakingChanged();
        }
    }

    if (voiceMode_ == int(AudioEngine::VoiceMode::PushToTalk)) {
        const bool p = pttUiPressed_ || platform::isNativeKeyDown(qtKeyToNativeVk(pttKey_));
        if (p != pttActive_) {
            pttActive_ = p;
            emit pttActiveChanged();
        }
    } else if (pttActive_) {
        pttActive_ = false;
        emit pttActiveChanged();
    }
}

void AppController::onSlowTick() {
    // Reopen devices if the microphone/speaker was removed or the driver stream dropped (return from sleep)
    audio_->recoverDevices();
    // Capture is off if the selected microphone is missing (no silent switch to another one): tell the user
    const bool micMissing = audio_->selectedInputMissing();
    if (micMissing != micMissing_) {
        micMissing_ = micMissing;
        emit toast(micMissing ? tr("Seçili mikrofon bulunamadı — ses gönderilmiyor. Cihazı takın ya da "
                                   "ayarlardan başka bir mikrofon seçin.")
                              : tr("Seçili mikrofon yeniden bağlandı"),
                   micMissing);
    }
    int p = -1;
    if (transport_ && transport_->rttMs() >= 0) p = transport_->rttMs();
    else if (control_->isConnected()) p = control_->rttMs();
    const bool udp = transport_ && transport_->confirmed();
    const int loss = transport_ ? transport_->lossPercent() : -1;
    if (!windowMoving_ && !uiQuiet_ && (pingDirty_ || p != pingMs_ || udp != lastUdpOk_ || loss != lossPct_)) {
        pingDirty_ = false;
        pingMs_ = p;
        lossPct_ = loss;
        lastUdpOk_ = udp;
        emit pingChanged();
    }
    adaptStreams();
    if (transport_) {
        const int rtt = transport_->rttMs();
        receivers_.forEachOwner([rtt](quint32, StreamReceiver& r) { r.setRttMs(rtt); });
        audio_->setNetworkLoss(transport_->lossPercent());
    }
    if (!windowMoving_ && !uiQuiet_) emit statsTick();
    if (perf_) perf_->tick();   // sets its own frequency (~2 s when closed, 1 s with the panel open)
    rt_.tick(*rtHost_);         // order: Self-Healing -> Adaptive -> Resource management (after the perf sample; no new timer)
}

// ======================================================== push-to-talk keys
bool AppController::eventFilter(QObject* obj, QEvent* ev) {
    const int key = pttKey_;
    if (key != 0) {
        switch (ev->type()) {
        case QEvent::KeyPress:
        case QEvent::KeyRelease: {
            auto* ke = static_cast<QKeyEvent*>(ev);
            if (ke->key() == key && !ke->isAutoRepeat()) setPttPressed(ev->type() == QEvent::KeyPress);
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease: {
            auto* me = static_cast<QMouseEvent*>(ev);
            if (mouseButtonToPttCode(me->button()) == key) setPttPressed(ev->type() == QEvent::MouseButtonPress);
            break;
        }
        case QEvent::ApplicationDeactivate:
            if (pttUiPressed_) setPttPressed(false);
            break;
        default:
            break;
        }
    }
    return QObject::eventFilter(obj, ev);
}

// ------------------------------------------------------------------ helper
void AppController::setState(ConnectionState s) {
    if (state_ == s) return;
    state_ = s;
    if (s == Connected || s == Disconnected) autoConnecting_ = false;
    emit connectionStateChanged();
}

void AppController::setStatus(const QString& s) {
    if (statusText_ == s) return;
    statusText_ = s;
    emit statusTextChanged();
}

void AppController::setError(const QString& e) {
    if (lastError_ == e) return;
    lastError_ = e;
    emit lastErrorChanged();
}

// =============================================================================
//  v2: private messages, profiles, files, window, tray, adaptive streaming
// =============================================================================
namespace {
QString Theme_formatKbps(int kbps) {
    return kbps >= 1000 ? QString::number(kbps / 1000.0, 'f', 1) + " Mbps" : QString::number(kbps) + " kbps";
}
QString fnvHex(const QByteArray& b) {
    uint32_t h = 2166136261u;
    for (char c : b) { h ^= uint8_t(c); h *= 16777619u; }
    return QString::asprintf("%08x", h);
}
QString profileCacheDir() {
    const QString d = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/profiles";
    QDir().mkpath(d);
    return d;
}
QString profileCacheFile(const QString& lname, int kind, const QString& rev) {
    return profileCacheDir() + "/" + QString::fromLatin1(lname.toUtf8().toHex()) + "_" + QString::number(kind) + "_" +
           rev + ".img";
}
} // namespace

QObject* AppController::transfers() { return transfers_; }
QObject* AppController::activities() { return activities_; }
bool AppController::echoCancelAvailable() const { return AudioEngine::echoCancelAvailable(); }
bool AppController::trayAvailable() const { return tray_ && tray_->available(); }
bool AppController::shortcutsSupported() const { return platform::shortcutsSupported(); }

void AppController::openConnectionFile(const QString& pathOrUrl) {
    const QUrl url(pathOrUrl);
    const QString path = url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
    connfile::Info info;
    switch (connfile::load(path, info)) {
    case connfile::Error::None: break;
    case connfile::Error::Unreadable: emit toast(tr("Bağlantı dosyası okunamadı"), true); return;
    case connfile::Error::Version: emit toast(tr("Bu bağlantı dosyası sürümü desteklenmiyor"), true); return;
    case connfile::Error::Invalid: emit toast(tr("Geçersiz bağlantı dosyası"), true); return;
    }
    // A pin trusted earlier is never replaced silently: the user is told when the file says something else.
    const QByteArray saved = sona::net::normalizeFingerprint(settings_->serverPin(info.host, info.port));
    emit connectionFileOpened({{"name", info.name.isEmpty() ? info.host : info.name},
                               {"address", connfile::addressText(info)},
                               {"fingerprint", QString::fromLatin1(info.fingerprint)},
                               {"identityChanged", !saved.isEmpty() && saved != info.fingerprint},
                               {"busy", state_ != Disconnected}});
}

bool AppController::fileAssociated() const { return platform::fileAssociated(); }

bool AppController::setFileAssociation(bool on) {
    if (platform::setFileAssociation(on)) return true;
    emit toast(tr(".sona dosyaları başka bir uygulamaya bağlı; değiştirilmedi"), true);
    return false;
}

void AppController::setStartMenuShortcut(bool on) {
    settings_->setValue("ui/startMenuShortcut", on);
    platform::syncStartMenuShortcut(on);
}

void AppController::setAutostart(bool on) {
    if (!platform::setAutostart(on)) {
        emit toast(tr("Başlangıç ayarı değiştirilemedi"), true);
        return;
    }
    settings_->setValue("ui/autostart", on);
}

void AppController::createDesktopShortcut() {
    if (platform::createDesktopShortcut()) emit toast(tr("Masaüstüne Sona kısayolu eklendi"), false);
    else emit toast(tr("Masaüstü kısayolu oluşturulamadı"), true);
}

QString AppController::viewKey() const {
    return currentDm_.isEmpty() ? "c:" + QString::number(currentChannel_) : "d:" + currentDm_.toLower();
}

QVariantList AppController::dmConversations() const {
    QVector<const DmConv*> list;
    for (const auto& c : dmConvs_) list.push_back(&c);
    std::sort(list.begin(), list.end(), [](const DmConv* a, const DmConv* b) { return a->lastTs > b->lastTs; });
    QVariantList out;
    QSet<QString> shown;   // what the list shows now: the usersChanged check compares against this (not against an old guess)
    for (const DmConv* c : list) {
        bool online = false;
        for (const auto& [id, u] : users_)
            if (QString::fromStdString(u.name).compare(c->name, Qt::CaseInsensitive) == 0) online = true;
        if (online) shown.insert(c->name.toLower());
        out.push_back(QVariantMap{{"name", c->name}, {"lastTs", double(c->lastTs)}, {"unread", c->unread},
                                  {"avatar", c->avatar}, {"banner", c->banner}, {"online", online},
                                  {"active", currentDm_.compare(c->name, Qt::CaseInsensitive) == 0}});
    }
    dmOnlinePeers_ = shown;
    return out;
}

QString AppController::avatarFor(const QString& name, int, int) const {
    if (avatarIndexDirty_) {
        avatarIndex_.clear();
        avatarIndex_.reserve(qsizetype(users_.size()));
        for (const auto& [id, u] : users_) {
            const QString k = QString::fromStdString(u.name).toCaseFolded();
            if (!avatarIndex_.contains(k)) avatarIndex_.insert(k, QString::fromStdString(u.avatar));   // first match (old behaviour)
        }
        avatarIndexDirty_ = false;
    }
    if (auto it = avatarIndex_.constFind(name.toCaseFolded()); it != avatarIndex_.constEnd()) return it.value();
    const auto c = dmConvs_.find(name.toLower());
    return c != dmConvs_.end() ? c->avatar : QString();
}

int AppController::dmUnreadTotal() const {
    int n = 0;
    for (const auto& c : dmConvs_) n += c.unread;
    return n;
}

QVariantMap AppController::dmPeerInfo() const {
    if (currentDm_.isEmpty()) return {};
    QVariantMap m{{"name", currentDm_}, {"online", false}};
    const auto c = dmConvs_.find(currentDm_.toLower());
    if (c != dmConvs_.end()) {
        m["avatar"] = c->avatar;
        m["banner"] = c->banner;
    }
    for (const auto& [id, u] : users_) {
        if (QString::fromStdString(u.name).compare(currentDm_, Qt::CaseInsensitive) != 0) continue;
        m = userToMap(u);
        m["online"] = true;
        m["channelName"] = channelModel_.nameOf(u.channelId);
    }
    return m;
}

QVariantList AppController::roomMembers() const {
    QVariantList out;
    for (const auto& [id, u] : users_)
        if (currentChannel_ && u.channelId == currentChannel_) out.push_back(userToMap(u));
    std::sort(out.begin(), out.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value("name").toString().compare(b.toMap().value("name").toString(), Qt::CaseInsensitive) < 0;
    });
    return out;
}

QString AppController::myAvatar() const {
    auto it = users_.find(myId_);
    return it == users_.end() ? QString() : QString::fromStdString(it->second.avatar);
}

QString AppController::myBanner() const {
    auto it = users_.find(myId_);
    return it == users_.end() ? QString() : QString::fromStdString(it->second.banner);
}

void AppController::openDm(const QString& name) {
    const QString n = name.trimmed();
    if (n.isEmpty() || n.compare(myName_, Qt::CaseInsensitive) == 0 || !control_->isConnected()) return;
    const QString key = n.toLower();
    DmConv& c = dmConvs_[key];
    if (c.name.isEmpty()) c.name = n;
    for (const auto& [id, u] : users_) {
        if (QString::fromStdString(u.name).compare(n, Qt::CaseInsensitive) == 0) {
            c.name = QString::fromStdString(u.name);
            c.avatar = QString::fromStdString(u.avatar);
            c.banner = QString::fromStdString(u.banner);
        }
    }
    const bool hadUnread = c.unread > 0;
    c.unread = 0;
    currentDm_ = c.name;
    captureUnreadMark(hadUnread);
    chatModel_.setItems(dmHistory_.value(key));
    if (!dmRequested_.value(key)) {
        control_->requestDmHistory(c.name);
        dmRequested_[key] = true;
    }
    emit currentChannelChanged();
    emit dmChanged();
    emit historyStateChanged();
}

void AppController::loadOlder() {
    if (historyLoading_ || !historyHasMore() || !control_->isConnected()) return;
    const quint64 oldest = chatModel_.oldestId();
    if (!oldest) return;
    historyLoading_ = true;
    if (currentDm_.isEmpty()) control_->requestHistory(currentChannel_, oldest);
    else control_->requestDmHistory(currentDm_, oldest);
    emit historyStateChanged();
}

void AppController::clearDm(const QString& name) {
    if (name.trimmed().isEmpty() || !control_->isConnected()) return;
    control_->clearDm(name.trimmed());   // the result comes with DmCleared (persisted on the server; other sessions update too)
}

void AppController::onDmCleared(const QString& peer) {
    const QString key = peer.toLower();
    const bool wasOpen = currentDm_.compare(peer, Qt::CaseInsensitive) == 0;
    dmConvs_.remove(key);
    dmHistory_.remove(key);
    dmRequested_.remove(key);
    historyHasMore_.remove("d:" + key);
    if (wasOpen) {
        currentDm_.clear();
        chatModel_.setItems(history_.value(currentChannel_));
        emit currentChannelChanged();
        emit historyStateChanged();
    }
    emit dmChanged();
}

void AppController::onDmList(const std::vector<proto::DmPeer>& peers) {
    for (const auto& p : peers) {
        const QString name = QString::fromStdString(p.name);
        DmConv& c = dmConvs_[name.toLower()];
        c.name = name;
        c.lastTs = std::max<quint64>(c.lastTs, p.lastTs);
        c.avatar = QString::fromStdString(p.avatar);
        c.banner = QString::fromStdString(p.banner);
        ensureProfileImage(name, proto::ProfileAvatar, c.avatar);
    }
    emit dmChanged();
}

// ------------------------------------------------------------------ profil
void AppController::ensureUserImages(const proto::User& u) {
    const QString name = QString::fromStdString(u.name);
    ensureProfileImage(name, proto::ProfileAvatar, QString::fromStdString(u.avatar));
    ensureProfileImage(name, proto::ProfileBanner, QString::fromStdString(u.banner));
}

void AppController::ensureProfileImage(const QString& name, int kind, const QString& desc, bool notify) {
    if (!desc.startsWith("img:")) return;
    const QString lname = name.toLower();
    const QString rev = desc.mid(4);
    if (!ProfileImageStore::validRev(rev)) return;   // F3
    const QString key = ProfileImageStore::key(kind, lname, rev);
    if (imageStore_->contains(key) || pendingImages_.contains(key)) return;
    const QString cached = profileCacheFile(lname, kind, rev);
    QImage img = profileimg::decodeFile(cached);
    if (!img.isNull()) {
        imageStore_->put(key, img);
        // May be called during a QML binding: defer the notice (no binding loop), coalesce consecutive ones
        if (notify) queueImagesChanged();
        return;
    }
    if (!control_->isConnected()) return;
    pendingImages_.insert(key);
    control_->requestProfileImage(name, quint8(kind));
}

void AppController::onProfileImage(const QString& name, quint8 kind, const QString& desc, const QByteArray& bytes) {
    if (!desc.startsWith("img:") || bytes.isEmpty()) return;
    const QString lname = name.toLower();
    const QString rev = desc.mid(4);
    if (!ProfileImageStore::validRev(rev)) return;   // F3: reject before it goes into a file name
    const QString key = ProfileImageStore::key(kind, lname, rev);
    pendingImages_.remove(key);
    QImage img = profileimg::decode(bytes);
    if (img.isNull()) return;
    QFile f(profileCacheFile(lname, kind, rev));
    if (f.open(QIODevice::WriteOnly)) f.write(bytes);
    imageStore_->put(key, img);
    // With many users pictures arrive back to back: coalesce so each does not recompute all avatar bindings
    queueImagesChanged();
}

void AppController::queueImagesChanged() {
    if (imagesNotifyQueued_) return;
    imagesNotifyQueued_ = true;
    QMetaObject::invokeMethod(this, [this] {
        imagesNotifyQueued_ = false;
        ++imagesRevision_;
        emit imagesChanged();
    }, Qt::QueuedConnection);
}

QString AppController::profileUrl(const QString& name, int kind, const QString& desc, int) {
    if (!desc.startsWith("img:") || name.isEmpty()) return {};
    const QString lname = name.toLower();
    const QString rev = desc.mid(4);
    if (!ProfileImageStore::validRev(rev)) return {};   // F3
    if (!imageStore_->contains(ProfileImageStore::key(kind, lname, rev))) {
        ensureProfileImage(name, kind, desc, false);   // loaded at once if cached (this evaluation uses it)
        if (!imageStore_->contains(ProfileImageStore::key(kind, lname, rev))) return {};
    }
    return QStringLiteral("image://profile/%1/%2/%3").arg(kind).arg(QString::fromLatin1(lname.toUtf8().toHex()), rev);
}

void AppController::setProfilePreset(int kind, int preset) {
    if (!control_->isConnected()) return;
    control_->setProfile(quint8(kind), QStringLiteral("preset:%1").arg(std::clamp(preset, 0, 99)));
}

void AppController::clearProfile(int kind) {
    if (control_->isConnected()) control_->setProfile(quint8(kind), QString());
}

bool AppController::setProfileImageFile(int kind, const QString& fileUrl) {
    if (!control_->isConnected()) {
        emit toast(tr("Profil resmi için sunucuya bağlı olmalısın"), true);
        return false;
    }
    const QString path = fileUrl.startsWith("file:") ? QUrl(fileUrl).toLocalFile() : fileUrl;
    QImage img = profileimg::decodeFile(path);
    if (img.isNull()) {
        emit toast(tr("Resim açılamadı (PNG, JPG, BMP, GIF, WEBP desteklenir)"), true);
        return false;
    }
    img = img.convertToFormat(QImage::Format_RGB32);
    // avatar: 320 px square; banner: 16:9, at most 1280x720
    // kind 2: server icon (square, stored as the avatar of the pseudo user "#sunucu")
    const bool serverIcon = kind == 2;
    if (serverIcon) kind = proto::ProfileAvatar;
    const double aspect = kind == proto::ProfileAvatar ? 1.0 : 16.0 / 9.0;
    int cw = img.width(), ch = int(cw / aspect);
    if (ch > img.height()) { ch = img.height(); cw = int(ch * aspect); }
    img = img.copy((img.width() - cw) / 2, (img.height() - ch) / 2, cw, ch);
    const QSize target = kind == proto::ProfileAvatar ? QSize(320, 320) : QSize(1280, 720);
    if (img.width() > target.width()) img = img.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);

    QByteArray bytes;
    for (int q = 90; q >= 40; q -= 10) {
        bytes.clear();
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "JPG", q);
        if (size_t(bytes.size()) <= proto::kMaxProfileImage) break;
    }
    if (bytes.isEmpty() || size_t(bytes.size()) > proto::kMaxProfileImage) {
        emit toast(tr("Resim çok büyük"), true);
        return false;
    }
    if (!uploadProfileImageBytes(kind, bytes, img, serverIcon)) return false;
    if (!serverIcon) rememberRecentImage(kind, fnvHex(bytes), bytes);
    return true;
}

bool AppController::uploadProfileImageBytes(int kind, const QByteArray& bytes, const QImage& img, bool serverIcon) {
    if (!control_->isConnected()) return false;
    // The server uses the same FNV digest as rev: cache our own copy at once
    const QString rev = fnvHex(bytes);
    const QString lname = serverIcon ? QString::fromLatin1(proto::kServerIconName) : myName_.toLower();
    QFile f(profileCacheFile(lname, kind, rev));
    if (f.open(QIODevice::WriteOnly)) f.write(bytes);
    imageStore_->put(ProfileImageStore::key(kind, lname, rev), img);
    ++imagesRevision_;
    emit imagesChanged();
    if (serverIcon) control_->setServerInfo(QString(), 2, QString(), bytes);
    else control_->setProfileImage(quint8(kind), bytes);
    return true;
}

// ----------------------------------------------------------------- recently used profile pictures
namespace {
constexpr int kRecentMax = 5;
const QString kRecentName = QStringLiteral("#son");   // pseudo name in the image store
QString recentDir() {
    const QString d = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/recent-profile";
    QDir().mkpath(d);
    return d;
}
QString recentFile(int kind, const QString& rev) { return recentDir() + QString("/%1_%2.jpg").arg(kind).arg(rev); }
QString recentKey(int kind) { return kind == proto::ProfileAvatar ? QStringLiteral("profile/recentAvatars") : QStringLiteral("profile/recentBanners"); }
} // namespace

void AppController::rememberRecentImage(int kind, const QString& rev, const QByteArray& bytes) {
    if (kind != proto::ProfileAvatar && kind != proto::ProfileBanner) return;
    const QString path = recentFile(kind, rev);
    if (!QFile::exists(path)) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()) return;
    }
    QStringList list = settings_->value(recentKey(kind)).toStringList();
    list.removeAll(rev);
    list.prepend(rev);
    while (list.size() > kRecentMax) QFile::remove(recentFile(kind, list.takeLast()));
    settings_->setValue(recentKey(kind), list);
    ++recentImagesRevision_;
    emit recentImagesChanged();
}

QVariantList AppController::recentProfileImages(int kind) {
    QStringList list = settings_->value(recentKey(kind)).toStringList();
    // put the picture uploaded before 2.5 into history too (if cached)
    const QString cur = kind == proto::ProfileAvatar ? myAvatar() : myBanner();
    if (cur.startsWith("img:") && !list.contains(cur.mid(4)) && !myName_.isEmpty()) {
        QFile f(profileCacheFile(myName_.toLower(), kind, cur.mid(4)));
        if (f.open(QIODevice::ReadOnly)) {
            const QByteArray bytes = f.readAll();
            f.close();
            if (!bytes.isEmpty() && fnvHex(bytes) == cur.mid(4)) {
                QFile out(recentFile(kind, cur.mid(4)));
                if (out.open(QIODevice::WriteOnly)) out.write(bytes);
                list.append(cur.mid(4));
                while (list.size() > kRecentMax) QFile::remove(recentFile(kind, list.takeLast()));
                settings_->setValue(recentKey(kind), list);
            }
        }
    }
    QVariantList out;
    bool pruned = false;
    for (const QString& rev : std::as_const(list)) {
        const QString key = ProfileImageStore::key(kind, kRecentName, rev);
        if (!imageStore_->contains(key)) {
            QImage img = profileimg::decodeFile(recentFile(kind, rev));
            if (img.isNull()) { pruned = true; continue; }
            imageStore_->put(key, img);
        }
        QVariantMap m;
        m["rev"] = rev;
        m["url"] = QStringLiteral("image://profile/%1/%2/%3").arg(kind).arg(QString::fromLatin1(kRecentName.toUtf8().toHex()), rev);
        m["current"] = cur == "img:" + rev;
        out.append(m);
    }
    if (pruned) {   // drop files deleted from disk from the list
        QStringList kept;
        for (const QVariant& v : std::as_const(out)) kept << v.toMap().value("rev").toString();
        settings_->setValue(recentKey(kind), kept);
    }
    return out;
}

void AppController::useRecentProfileImage(int kind, const QString& rev) {
    if (!control_->isConnected()) {
        emit toast(tr("Profil resmi için sunucuya bağlı olmalısın"), true);
        return;
    }
    const QString cur = kind == proto::ProfileAvatar ? myAvatar() : myBanner();
    QFile f(recentFile(kind, rev));
    if (!f.open(QIODevice::ReadOnly)) {
        forgetRecentProfileImage(kind, rev);
        return;
    }
    const QByteArray bytes = f.readAll();
    const QImage img = (bytes.isEmpty() || size_t(bytes.size()) > proto::kMaxProfileImage)
                           ? QImage()
                           : profileimg::decode(bytes);
    if (img.isNull()) {
        forgetRecentProfileImage(kind, rev);
        emit toast(tr("Resim açılamadı"), true);
        return;
    }
    if (cur != "img:" + fnvHex(bytes)) uploadProfileImageBytes(kind, bytes, img, false);
    rememberRecentImage(kind, fnvHex(bytes), bytes);
}

void AppController::forgetRecentProfileImage(int kind, const QString& rev) {
    QStringList list = settings_->value(recentKey(kind)).toStringList();
    if (!list.removeAll(rev)) return;
    QFile::remove(recentFile(kind, rev));
    settings_->setValue(recentKey(kind), list);
    ++recentImagesRevision_;
    emit recentImagesChanged();
}

void AppController::setServerName(const QString& name) {
    const QString n = name.trimmed();
    if (!control_->isConnected() || n.isEmpty() || n == serverName_) return;
    control_->setServerInfo(n, 0, QString(), QByteArray());
}

void AppController::setServerIconPreset(int preset) {
    if (!control_->isConnected()) return;
    if (preset < 0) control_->setServerInfo(QString(), 3, QString(), QByteArray());
    else control_->setServerInfo(QString(), 1, QStringLiteral("preset:%1").arg(std::clamp(preset, 0, 99)), QByteArray());
}

void AppController::onServerInfo(const QString& name, const QString& icon) {
    if (!name.isEmpty()) serverName_ = name;
    serverIcon_ = icon;
    if (icon.startsWith("img:")) ensureProfileImage(QString::fromLatin1(proto::kServerIconName), proto::ProfileAvatar, icon);
    settings_->updateServerMeta(host_, port_, username_, serverName_, serverIcon_);
    emit serverInfoChanged();
}

// ------------------------------------------------------------------ files
// turn every form from QML (url, string, url list, JS array, QList<QUrl>) into local paths
static void collectPaths(const QVariant& v, QStringList& out, int depth = 0) {
    if (!v.isValid() || depth > 4) return;
    if (v.metaType() == QMetaType::fromType<QJSValue>()) {
        collectPaths(v.value<QJSValue>().toVariant(), out, depth + 1);
        return;
    }
    if (v.metaType() == QMetaType::fromType<QUrl>()) {
        const QUrl u = v.toUrl();
        out << (u.isLocalFile() ? u.toLocalFile() : u.toString());
        return;
    }
    if (v.metaType() == QMetaType::fromType<QString>()) {
        QString s = v.toString().trimmed();
        if (s.size() >= 2 && s.startsWith('"') && s.endsWith('"')) s = s.mid(1, s.size() - 2);
        if (s.startsWith("file:", Qt::CaseInsensitive)) s = QUrl(s).toLocalFile();
#ifdef _WIN32
        if (s.size() > 3 && s[0] == '/' && s[2] == ':') s = s.mid(1);   // "/C:/..." -> "C:/..."
#endif
        if (!s.isEmpty()) out << s;
        return;
    }
    if (v.metaType() == QMetaType::fromType<QStringList>()) {
        for (const QString& s : v.toStringList()) collectPaths(QVariant(s), out, depth + 1);
        return;
    }
    if (v.metaType() == QMetaType::fromType<QList<QUrl>>()) {
        for (const QUrl& u : v.value<QList<QUrl>>()) collectPaths(QVariant(u), out, depth + 1);
        return;
    }
    if (v.canConvert<QVariantList>()) {
        const QSequentialIterable it = v.value<QSequentialIterable>();
        for (const QVariant& e : it) collectPaths(e, out, depth + 1);
        return;
    }
    collectPaths(QVariant(v.toString()), out, depth + 1);
}

QStringList AppController::localPaths(const QVariant& urls) const {
    QStringList out;
    collectPaths(urls, out);
    return out;
}

QVariantMap AppController::describeFile(const QString& path) const {
    const QFileInfo fi(path);
    return {{"path", fi.absoluteFilePath()},
            {"url", QUrl::fromLocalFile(fi.absoluteFilePath()).toString()},
            {"name", fi.fileName()},
            {"size", double(fi.size())},
            {"ext", fi.suffix().toLower()},
            {"isImage", FileTransferManager::isImage(fi.fileName())},
            {"exists", fi.exists()}};
}

void AppController::uploadFiles(const QVariant& urls, const QString& caption) {
    if (!control_->isConnected()) return;
    const QStringList paths = localPaths(urls);
    if (paths.isEmpty()) {
        emit toast(tr("Seçilen dosya okunamadı"), true);
        return;
    }
    bool first = true;
    for (const QString& p : paths) {
        transfers_->upload(p, currentDm_.isEmpty() ? currentChannel_ : 0, currentDm_, first ? caption : QString());
        first = false;
    }
}

void AppController::sendWithAttachments(const QString& text, const QVariant& paths) {
    const QStringList list = localPaths(paths);
    const QString t = text.trimmed();
    if (list.isEmpty()) {
        sendChat(t);
        return;
    }
    if (!control_->isConnected()) return;
    QString caption = t;
    if (caption.toUtf8().size() > 900) {   // long text goes as a separate message
        sendChat(caption);
        caption.clear();
    }
    uploadFiles(QVariant(list), caption);
}

QStringList AppController::clipboardAttachments() {
    const QMimeData* md = QGuiApplication::clipboard()->mimeData();
    if (!md) return {};
    QStringList out;
    if (md->hasUrls()) {
        for (const QUrl& u : md->urls())
            if (u.isLocalFile() && QFileInfo(u.toLocalFile()).isFile()) out << u.toLocalFile();
        if (!out.isEmpty()) return out;
    }
    if (md->hasImage()) {
        const QImage img = qvariant_cast<QImage>(md->imageData());
        if (img.isNull()) return {};
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/paste";
        QDir().mkpath(dir);
        // remove old paste files (older than 1 day)
        for (const QFileInfo& f : QDir(dir).entryInfoList(QDir::Files))
            if (f.lastModified().secsTo(QDateTime::currentDateTime()) > 86400) QFile::remove(f.absoluteFilePath());
        const QString path = dir + "/" + tr("Ekran görüntüsü %1.png")
                                              .arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH.mm.ss"));
        if (img.save(path, "PNG", 6)) out << path;
    }
    return out;
}

bool AppController::copyImageToClipboard(const QString& pathOrUrl) {
    const QStringList p = localPaths(QVariant(pathOrUrl));
    if (p.isEmpty()) return false;
    const QImage img(p.first());
    if (img.isNull()) return false;
    QGuiApplication::clipboard()->setImage(img);
    emit toast(tr("Görüntü panoya kopyalandı"), false);
    return true;
}

void AppController::copyText(const QString& text) {
    if (text.isEmpty()) return;
    QGuiApplication::clipboard()->setText(text);
    emit toast(tr("Panoya kopyalandı"), false);
}

void AppController::setWindowMoving(bool moving) {
    // While the window is dragged/resized the stage stays completely still: level meter, speaking rings and
    // stream frames are not updated. The UI thread then only serves the Windows move loop and
    // no frame is drawn at all (DWM moves the last frame, like File Explorer).
    if (windowMoving_ == moving) return;
    windowMoving_ = moving;
    if (moving) tick_.stop();
    else tick_.start();
    receivers_.forEachOwner([moving](quint32, StreamReceiver& r) { r.setPresentationPaused(moving); });
    emit windowMovingChanged();   // no longer emitted under the lock
}

QVariantList AppController::switcherItems() const {
    QVariantList out;
    for (const auto& [id, c] : channels_) {
        int inVoice = 0;
        for (const auto& [uid, u] : users_) inVoice += u.channelId == id ? 1 : 0;
        out.push_back(QVariantMap{{"kind", "channel"}, {"id", id}, {"name", QString::fromStdString(c.name)},
                                  {"detail", inVoice ? tr("%n kişi seste", nullptr, inVoice) : QString()},
                                  {"unread", channelModel_.unread(id)}, {"icon", QString::fromStdString(c.icon)},
                                  {"nameColor", c.color ? QColor::fromRgb(c.color & 0xFFFFFF).name() : QString()}});
    }
    QSet<QString> seen;
    for (const auto& c : dmConvs_) {
        seen.insert(c.name.toLower());
        bool online = false;
        for (const auto& [uid, u] : users_)
            if (QString::fromStdString(u.name).compare(c.name, Qt::CaseInsensitive) == 0) online = true;
        out.push_back(QVariantMap{{"kind", "user"}, {"name", c.name}, {"avatar", c.avatar}, {"online", online},
                                  {"detail", online ? tr("Çevrimiçi") : tr("Çevrimdışı")}, {"unread", c.unread}});
    }
    for (const auto& [uid, u] : users_) {
        const QString n = QString::fromStdString(u.name);
        if (uid == myId_ || seen.contains(n.toLower())) continue;
        out.push_back(QVariantMap{{"kind", "user"}, {"name", n}, {"avatar", QString::fromStdString(u.avatar)},
                                  {"online", true}, {"detail", tr("Çevrimiçi")}, {"unread", 0}});
    }
    return out;
}

void AppController::deleteMessage(quint64 messageId) {
    if (!control_->isConnected() || messageId == 0) return;
    control_->deleteMessage(currentDm_.isEmpty() ? currentChannel_ : 0, currentDm_, messageId);
}

void AppController::onMessageDeleted(quint32 channelId, const QString& dmPeer, quint64 messageId, const QString&) {
    auto mark = [messageId](QVector<ChatItem>& list) {
        for (auto& it : list)
            if (it.messageId == messageId) {
                it.deleted = true;
                it.html.clear();
                it.emojiOnly = false;
                it.fileId = 0;
                it.fileName.clear();
                it.fileSize = 0;
                it.fileAvailable = false;
            }
    };
    bool viewing = false;
    if (channelId != 0) {
        auto h = history_.find(channelId);
        if (h != history_.end()) mark(*h);
        viewing = currentDm_.isEmpty() && channelId == currentChannel_;
    } else {
        auto h = dmHistory_.find(dmPeer.toLower());
        if (h != dmHistory_.end()) mark(*h);
        viewing = currentDm_.compare(dmPeer, Qt::CaseInsensitive) == 0;
    }
    if (viewing) chatModel_.markDeleted(messageId);
}

void AppController::onFileRemoved(quint64 fileId) {
    for (auto& list : history_)
        for (auto& it : list)
            if (it.fileId == fileId) it.fileAvailable = false;
    for (auto& list : dmHistory_)
        for (auto& it : list)
            if (it.fileId == fileId) it.fileAvailable = false;
    chatModel_.markFileRemoved(fileId);
}

// ------------------------------------------------------------- stream quality
void AppController::onStreamQuality(quint32 userId, int kbps, int fps, bool degraded) {
    auto it = users_.find(userId);
    if (it == users_.end()) return;
    it->second.streamKbps = uint32_t(kbps);
    if (fps > 0) it->second.streamFps = uint8_t(fps);
    it->second.streamDegraded = degraded ? 1 : 0;
    streamModel_.setQuality(userId, kbps, fps, degraded);
    emit usersChanged();
}

// ======================================================== runtime management
// Orchestration (Adaptive + Self-Healing + Resource) is in runtime::Coordinator (no Qt, no thread/timer).
// Here: thin delegation to QML, QVariantMap status maps and the RtHost adapter bound to the engine objects.

void AppController::setResourceMode(int mode) {
    if (!rt_.setResourceMode(mode)) return;   // pinned by the environment variable, or same mode
    settings_->setValue("perf/resourceMode", int(rt_.resourceMode()));
    rt_.runResource(*rtHost_);   // a mode change clears/updates the applied state at once
}

void AppController::setStageVisible(bool visible) { rt_.setStageVisible(visible, *rtHost_); }

void AppController::setWindowState(int state) { rt_.setWindowState(state, *rtHost_); }

QVariantMap AppController::resourceStatus() const {
    QVariantMap m;
    const resource::Decision& d = rt_.resource().current();
    m["mode"] = int(rt_.resourceMode());
    m["forced"] = rt_.resourceForced();
    m["flags"] = int(d.flags);
    m["why"] = int(d.why);
    m["applied"] = int(rt_.resourceApplied().flags);
    m["window"] = int(rt_.windowState());
    m["stageVisible"] = rt_.stageVisible();
    m["changes"] = qulonglong(rt_.resource().counters().changes);
    return m;
}

void AppController::setAdaptiveMode(int mode) {
    if (!rt_.setAdaptiveMode(mode)) return;   // pinned by the environment variable, or same mode
    settings_->setValue("perf/adaptiveMode", int(rt_.adaptiveMode()));
    rt_.runAdaptive(*rtHost_);   // a mode change clears the ceiling at once
}

QVariantMap AppController::adaptiveStatus() const {
    const adaptive::State& ad = rt_.adaptive();
    QVariantMap m;
    m["mode"] = int(rt_.adaptiveMode());
    m["forced"] = rt_.adaptiveForced();
    m["phase"] = int(ad.phase());
    m["level"] = ad.level();
    m["insufficient"] = ad.insufficient();
    m["restorePending"] = ad.restorePending();
    m["suppressed"] = ad.activeSuppressed();
    m["streaming"] = streaming_;
    if (streaming_) {
        const auto q = sender_->quality();
        m["userKbps"] = sender_->userMaxKbps();
        m["userFps"] = sender_->userFps();
        m["netKbps"] = q.kbps;
        m["netFps"] = q.fps;
        m["ceilKbps"] = q.ceilKbps;
        m["ceilFps"] = q.ceilFps;
    }
    // ceiling proposed (not applied) in Shadow
    m["propKbps"] = ad.ceilKbps();
    m["propFps"] = ad.ceilFps();
    const auto& c = ad.counters();
    m["downs"] = qulonglong(c.levelDowns);
    m["ups"] = qulonglong(c.levelUps);
    m["failed"] = qulonglong(c.failed);
    const uint64_t now = audiometrics::nowNs();
    QVariantList list;
    const auto& r = ad.ring();
    for (int i = r.n - 1; i >= 0 && list.size() < 5; --i) {
        const adaptive::Decision& d = r.at(i);
        list.append(QVariantMap{{"ago", int((now > d.tNs ? now - d.tNs : 0) / 1'000'000'000ull)},
                                {"action", int(d.action)}, {"reason", int(d.reason)},
                                {"from", int(d.fromLevel)}, {"to", int(d.toLevel)}, {"metric", int(d.metric)},
                                {"measured", double(d.measured)}, {"threshold", double(d.threshold)},
                                {"sustained", int(d.sustainedSec)}, {"ceilKbps", d.ceilKbps}, {"ceilFps", d.ceilFps}});
    }
    m["decisions"] = list;
    return m;
}

void AppController::setHealingMode(int mode) {
    if (!rt_.setHealingMode(mode, *rtHost_)) return;   // pinned by the environment variable, or same mode (HC-1: token cancel is in the coordinator)
    settings_->setValue("perf/healingMode", int(rt_.healingMode()));
    rt_.runHealing(*rtHost_);
}

QVariantMap AppController::healingStatus() const {
    const healing::State& hs = rt_.healing();
    QVariantMap m;
    m["mode"] = int(rt_.healingMode());
    m["forced"] = rt_.healingForced();
    m["userAction"] = hs.userActionRequired();
    const uint64_t now = audiometrics::nowNs();
    QVariantList faults;   // only traces that are not Healthy (keeps the panel simple)
    for (int f = 1; f < healing::kFaultCount; ++f) {
        const auto fault = healing::Fault(f);
        healing::Phase ph = hs.phase(fault);
        if (fault == healing::Fault::DecoderStuck) {
            ph = healing::Phase::Healthy;
            for (int s = 0; s < healing::kMaxRx; ++s) {
                const auto p = hs.rxPhase(s);
                if (p != healing::Phase::Healthy && p != healing::Phase::Inactive) ph = p;
            }
        }
        if (ph == healing::Phase::Healthy || ph == healing::Phase::Inactive) continue;
        faults.append(QVariantMap{{"fault", f}, {"phase", int(ph)},
                                  {"cooldown", int(hs.cooldownLeftNs(fault, now) / 1'000'000'000ull)}});
    }
    m["faults"] = faults;
    const auto& c = hs.counters();
    m["acted"] = qulonglong(c.acted);
    m["success"] = qulonglong(c.success);
    m["failed"] = qulonglong(c.failed);
    m["wouldAct"] = qulonglong(c.wouldAct);
    m["suspected"] = qulonglong(c.suspected);
    QVariantList list;
    const auto& r = hs.ring();
    for (int i = r.n - 1; i >= 0 && list.size() < 5; --i) {
        const healing::Event& e = r.at(i);
        list.append(QVariantMap{{"ago", int((now > e.tNs ? now - e.tNs : 0) / 1'000'000'000ull)},
                                {"fault", int(e.fault)}, {"ev", int(e.ev)}, {"why", int(e.why)}, {"attempt", int(e.attempt)},
                                {"measured", double(e.measured)}, {"threshold", double(e.threshold)}, {"durationMs", int(e.durationMs)}});
    }
    m["events"] = list;
    return m;
}

#ifdef TELSIZ_FAULT_INJECTION
// Tests only (TELSIZ_FAULT): synthetic, reversible fault injection. Does not touch real hardware/drivers.
void AppController::applyFaultInjection(uint64_t now) {
    constexpr uint64_t kS = 1'000'000'000ull;
    if (fault_.udpDropAfterS >= 0 && !fault_.udpDone && transport_ && transport_->confirmed()) {
        if (fault_.udpAt == 0) fault_.udpAt = now + uint64_t(fault_.udpDropAfterS) * kS;
        else if (now >= fault_.udpAt) { transport_->dropRxForTesting(true); fault_.udpDone = true; qInfo("FAULT udp_drop uygulandi"); }
    }
    if (fault_.encErr > 0 && streaming_ && sender_->running()) {
        if (fault_.encGen != adaptGen_) { fault_.encGen = adaptGen_; fault_.encAt = now + 5 * kS; }
        else if (fault_.encAt && now >= fault_.encAt) {
            sender_->injectEncodeErrorsForTesting(fault_.encErr);
            fault_.encAt = 0;
            qInfo("FAULT enc_err uygulandi");
        }
    }
    if (fault_.decStallAfterS >= 0 && !fault_.decDone) {
        if (!receivers_.empty()) {
            if (fault_.decAt == 0) fault_.decAt = now + uint64_t(fault_.decStallAfterS) * kS;
            else if (now >= fault_.decAt) {
                bool done = false;
                receivers_.forEachOwner([&done](quint32, StreamReceiver& r) {
                    if (done) return;
                    r.stallDecodeForTesting(true);   // iteration order: first receiver
                    done = true;
                });
                fault_.decDone = true;
                qInfo("FAULT dec_stall uygulandi");
            }
        }
    }
    if (fault_.audioStallAfterS >= 0 && !fault_.audioDone && audio_->running()) {
        if (fault_.audioAt == 0) fault_.audioAt = now + uint64_t(fault_.audioStallAfterS) * kS;
        else if (now >= fault_.audioAt) { audio_->stallCallbacksForTesting(true); fault_.audioDone = true; qInfo("FAULT audio_stall uygulandi"); }
    }
}
#endif

void AppController::adaptStreams() {
    if (!control_->isConnected()) return;
    // As a viewer: report our loss rate to every broadcaster
    // Samples are collected lock free (owner thread), the network send (QObject call) happens afterwards
    struct Fb { quint32 id; int loss, kbps, raw, qd; };
    std::vector<Fb> fb;
    receivers_.forEachOwner([&fb](quint32 id, StreamReceiver& r) {
        Fb f{id, 0, 0, 0, 0};
        r.feedbackSample(f.loss, f.kbps, f.raw, f.qd);
        fb.push_back(f);
    });
    for (const Fb& f : fb) control_->sendStreamFeedback(f.id, f.loss, f.kbps, f.raw, f.qd);
    // As a broadcaster: adjust quality from viewer feedback
    if (streaming_ && sender_->adaptTick()) {
        const auto q = sender_->quality();
        control_->sendStreamQuality(q.kbps, q.fps, q.degraded);
        // The Adaptive Engine ceiling does not mean "viewer link is weak": no toast for an engine caused drop
        // Constant Quality: the target does not drop, the real reason is reported (the user's target is not reachable)
        if (q.insufficient && !lastInsufficient_) {
            emit toast(tr("Bağlantı seçilen kaliteyi (%1) taşımıyor; Sabit Kalite modunda kalite düşürülmez, görüntü takılabilir")
                           .arg(Theme_formatKbps(q.userKbps)), true);
        }
        lastInsufficient_ = q.insufficient;
        if (q.degraded && !lastDegraded_ && !q.policyLimited) {
            // real reason: measured receive rate too low / loss / delay (quality::Reason)
            const QString why = q.reason == 3 ? tr("izleyicinin aldığı hız yetersiz")
                              : q.reason == 2 ? tr("ağ gecikmesi yüksek") : tr("paket kaybı yüksek");
            emit toast(tr("Yayın kalitesi %1'e düşürüldü (%2)").arg(Theme_formatKbps(q.kbps), why), true);
            degradeToastShown_ = true;
        } else if (!q.degraded && lastDegraded_ && degradeToastShown_) {
            emit toast(tr("Bağlantı düzeldi: yayın kalitesi tekrar yükseltildi"), false);
            degradeToastShown_ = false;
        }
        lastDegraded_ = q.degraded;
    }
}

// ---------------------------------------------------------------- pencere
void AppController::toggleMaximize(QObject* window) {
    auto* w = qobject_cast<QWindow*>(window);
    if (!w) return;
    if (w->windowStates() & Qt::WindowMaximized) w->showNormal();
    else w->showMaximized();
}

void AppController::beginWindowDrag(QObject* window, qreal, qreal) {
    auto* w = qobject_cast<QWindow*>(window);
    if (!w) return;
    if (w->windowStates() & Qt::WindowMaximized) w->showNormal();
    w->startSystemMove();
}

QStringList AppController::updateBusyReasons() const {
    QStringList r;
    if (voiceChannelId() != 0) r << tr("Sesli görüşme");
    if (streaming()) r << tr("Ekran paylaşımı");
    if (!receivers_.empty()) r << tr("Yayın izleme");
    if (transfers_ && transfers_->hasActiveTransfers()) r << tr("Dosya aktarımı");
    if (activities_ && activities_->active()) r << tr("Etkinlik");
    return r;
}

void AppController::requestQuit() {
    quitting_ = true;
    emit quittingChanged();
    if (state_ != Disconnected) disconnectFromServer();
    QTimer::singleShot(50, qApp, &QCoreApplication::quit);
}

void AppController::showTrayHint() {
    if (settings_->value("ui/trayHintShown").toBool() || !tray_) return;
    settings_->setValue("ui/trayHintShown", true);
    tray_->notify(tr("Sona arka planda çalışıyor"),
                  tr("Sesli sohbet devam ediyor. Tamamen kapatmak için tepsi simgesine sağ tıklayıp Çıkış'ı seçin."));
}

bool AppController::windowActive() const {
    const auto wins = QGuiApplication::topLevelWindows();
    for (QWindow* w : wins)
        if (w->isVisible() && w->isActive()) return true;
    return false;
}

void AppController::notifyUser(const QString& title, const QString& text) {
    if (windowActive()) return;
    if (settings_->value("ui/dnd").toBool()) return;   // do not disturb
    if (!settings_->value("ui/notifications").toBool()) return;
    if (tray_) tray_->notify(title, text);
}
