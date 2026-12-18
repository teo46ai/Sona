#include "ControlClient.h"

#include <QDateTime>
#include <cstdlib>

#include <QRandomGenerator>
#include <QSettings>
#include <QSysInfo>
#include <array>
#include <cstring>

#include "Sha256.h"
#include "crypto/Aead.h"
#include "platform/Platform.h"

#include <QHostAddress>
#include <QSslSocket>

#include <algorithm>

namespace {
std::string u8(const QString& s) { return s.toUtf8().toStdString(); }
constexpr int kPingIntervalMs = 3000;
constexpr int kTimeoutMs = 15000;
constexpr int kConnectTimeoutMs = 8000;
}

ControlClient::ControlClient(QObject* parent) : QObject(parent) {
    pingTimer_.setInterval(kPingIntervalMs);
    connect(&pingTimer_, &QTimer::timeout, this, [this] {
        proto::Writer w;
        w.u64(platform::monotonicUs() / 1000);
        send(proto::Msg::Ping, w.buf);
    });
    timeoutTimer_.setSingleShot(true);
    connect(&timeoutTimer_, &QTimer::timeout, this, [this] {
        fail(authenticated_ ? tr("Sunucu yanıt vermiyor (zaman aşımı)") : tr("Bağlantı zaman aşımına uğradı"));
    });
}

ControlClient::~ControlClient() {
    closing_ = true;
    if (sock_) sock_->abort();
}

qint64 ControlClient::serverTimeMs() const { return QDateTime::currentMSecsSinceEpoch() + serverOffsetMs_; }

bool ControlClient::isConnected() const {
    return sock_ && sock_->state() == QAbstractSocket::ConnectedState && authenticated_;
}

QString ControlClient::peerAddress() const {
    if (!sock_) return {};
    QHostAddress a = sock_->peerAddress();
    bool ok = false;
    const quint32 v4 = a.toIPv4Address(&ok); // simplify IPv4-mapped IPv6 addresses
    if (ok) return QHostAddress(v4).toString();
    return a.toString();
}

void ControlClient::connectToServer(const QString& host, quint16 port, const QString& username,
                                    const QString& password, const sona::net::ServerTrust& trust) {
    disconnectFromServer();
    closing_ = false;
    haveServerTime_ = false;   // may be a different server: measure the clock again
    serverOffsetMs_ = 0;       // the old server's clock difference must not carry to the new one
    bestRtt_ = 1 << 30;
    rejected_ = false;
    trustMode_.clear();
    authenticated_ = false;
    maxChatBytes_ = uint32_t(proto::kMaxChatLength);   // an old server never announces more
    serverLongChat_ = false;
    emit chatLimitChanged();
    username_ = username;
    password_ = password;
    buf_.clear();
    secured_ = false;
    legacy_ = trust.legacy;
    pendingUserId_ = 0;
    wipeKeys();

    sock_ = sona::net::makeSocket(this);
    sock_->setSocketOption(QAbstractSocket::LowDelayOption, 1); // Nagle off
    sock_->setSocketOption(QAbstractSocket::KeepAliveOption, 1);

    connect(sock_, &QTcpSocket::readyRead, this, &ControlClient::onReadyRead);
    connect(sock_, &QTcpSocket::errorOccurred, this, [this, legacy = trust.legacy](QAbstractSocket::SocketError e) {
        if (closing_) return;
        if (!legacy && !secured_ && (e == QAbstractSocket::RemoteHostClosedError || e == QAbstractSocket::SslHandshakeFailedError))
            fail(tr("Güvenli bağlantı kurulamadı. Sunucu güvenli bağlantıyı desteklemiyor olabilir."));
        else if (e == QAbstractSocket::RemoteHostClosedError) fail(tr("Sunucu bağlantıyı kapattı"));
        else if (e == QAbstractSocket::ConnectionRefusedError) fail(tr("Bağlantı reddedildi (sunucu çalışıyor mu?)"));
        else if (e == QAbstractSocket::HostNotFoundError) fail(tr("Sunucu adresi bulunamadı"));
        else fail(sock_->errorString());
    });
    connect(sock_, &QTcpSocket::disconnected, this, [this] {
        if (!closing_) fail(tr("Bağlantı koptu"));
    });

    emit connectionProgress(tr("Bağlanılıyor..."));
    timeoutTimer_.start(kConnectTimeoutMs);
    sona::net::connectSocket(
        sock_, host, port, trust,
        [this] {
            secured_ = true;
            trustMode_ = sock_ ? sock_->property("sona.trustMode").toString() : QString();
            emit connectionProgress(tr("Kimlik doğrulanıyor..."));
            proto::Writer w;
            w.u16(legacy_ ? proto::kLegacyProtocolVersion : proto::kProtocolVersion);
            w.str("Sona Desktop 2.13");
            send(proto::Msg::Hello, w.buf);
            timeoutTimer_.start(kTimeoutMs);
        },
        [this](const QString& why) {
            rejected_ = true;   // no automatic retry on an authentication error
            if (sock_) {
                const QString kind = sock_->property("sona.trustProblem").toString();
                if (!kind.isEmpty()) emit trustProblem(kind);
            }
            fail(why);
        });
}

void ControlClient::wipeKeys() {
    sona::crypto::secureWipe(&keys_, sizeof(keys_));
    haveKeys_ = false;
    if (!fileToken_.isEmpty()) sona::crypto::secureWipe(fileToken_.data(), size_t(fileToken_.size()));
    fileToken_.clear();
}

bool ControlClient::takeMediaKeys(proto::MediaKeys& out) {
    if (!haveKeys_) return false;
    out = keys_;
    sona::crypto::secureWipe(&keys_, sizeof(keys_));
    haveKeys_ = false;
    return true;
}

void ControlClient::disconnectFromServer() {
    pingTimer_.stop();
    timeoutTimer_.stop();
    if (!sock_) return;
    closing_ = true;
    const bool wasAuth = authenticated_;
    authenticated_ = false;
    sock_->disconnect(this);
    sock_->abort();
    sock_->deleteLater();
    sock_ = nullptr;
    if (wasAuth) emit disconnected(tr("Bağlantı kesildi"), true);
}

void ControlClient::fail(const QString& reason) {
    if (closing_) return;
    const bool wasAuth = authenticated_;
    closing_ = true;
    pingTimer_.stop();
    timeoutTimer_.stop();
    authenticated_ = false;
    if (sock_) {
        sock_->disconnect(this);
        sock_->abort();
        sock_->deleteLater();
        sock_ = nullptr;
    }
    if (!wasAuth) emit authFailed(reason, rejected_);
    emit disconnected(reason, wasAuth);
}

void ControlClient::send(proto::Msg type, const std::vector<uint8_t>& payload) {
    if (!sock_ || !secured_ || sock_->state() != QAbstractSocket::ConnectedState) return;
    const auto frame = proto::makeFrame(type, payload);
    sock_->write(reinterpret_cast<const char*>(frame.data()), qint64(frame.size()));
    tcpOut_ += frame.size();
}

void ControlClient::onReadyRead() {
    const QByteArray in = sock_->readAll();
    tcpIn_ += quint64(in.size());
    buf_.append(in);
    timeoutTimer_.start(kTimeoutMs);
    while (buf_.size() >= 6) {
        const auto* p = reinterpret_cast<const uint8_t*>(buf_.constData());
        const uint32_t len = proto::getU32(p);
        if (len < 2 || len > proto::kMaxTcpFrame) {
            fail(tr("Protokol hatası (geçersiz çerçeve)"));
            return;
        }
        if (uint32_t(buf_.size()) < 4 + len) break;
        const auto type = proto::Msg(proto::getU16(p + 4));
        handleFrame(type, p + 6, len - 2);
        if (!sock_) return; // handleFrame may have closed the connection
        buf_.remove(0, int(4 + len));
    }
}

void ControlClient::handleFrame(proto::Msg type, const uint8_t* data, size_t len) {
    proto::Reader r(data, len);
    switch (type) {
    case proto::Msg::Challenge: {
        uint8_t nonce[proto::kNonceSize];
        if (!r.raw(nonce, sizeof(nonce))) { fail(tr("Geçersiz sunucu yanıtı")); return; }
        serverName_ = QString::fromStdString(r.str());
        const auto proof = proto::computeAuthProof(nonce, sizeof(nonce), u8(password_));
        proto::Writer w;
        w.str(u8(username_));
        w.raw(proof.data(), proof.size());
        // v4 device id: the user name is bound to this computer (the server stores only its digest)
        const auto dev = deviceIdFor(username_);
        w.raw(dev.data(), dev.size());
        send(proto::Msg::Auth, w.buf);
        break;
    }
    case proto::Msg::AuthResult: {
        const bool ok = r.u8() != 0;
        const QString reason = QString::fromStdString(r.str());
        const uint32_t uid = r.u32();
        const uint64_t token = r.u64();
        const uint16_t udpPort = r.u16();
        // optional error code appended at the end: 1 = password correct, user name needed
        const uint8_t failCode = (r.ok() && !ok && r.remaining()) ? r.u8() : 0;
        if (!r.ok() || !ok) {
            rejected_ = true;
            if (failCode == 1) emit nameRequired();
            fail(reason.isEmpty() ? tr("Kimlik doğrulama başarısız") : reason);
            return;
        }
        password_.clear(); // bellekte gereksiz tutma
        if (!legacy_) {   // not signed in before the keys arrive
            pendingUserId_ = uid;
            pendingUdpPort_ = udpPort;
            break;
        }
        authenticated_ = true;
        pingTimer_.start();
        announceCaps();
        emit authenticated(uid, token, udpPort, serverName_);
        break;
    }
    case proto::Msg::MediaKeys: {
        const proto::MediaKeys k = r.mediaKeys();
        if (legacy_ || !r.ok() || k.suite != 1 || (!authenticated_ && !pendingUserId_)) {
            fail(tr("Geçersiz sunucu yanıtı"));
            return;
        }
        keys_ = k;
        haveKeys_ = true;
        if (authenticated_) { emit mediaRekeyed(); break; }
        fileToken_ = QByteArray(reinterpret_cast<const char*>(k.fileToken), int(sizeof(k.fileToken)));
        authenticated_ = true;
        pingTimer_.start();
        announceCaps();
        emit authenticated(pendingUserId_, 0, pendingUdpPort_, serverName_);
        break;
    }
    case proto::Msg::ServerState: {
        std::vector<proto::Channel> chs;
        std::vector<proto::User> users;
        const uint16_t nc = r.u16();
        for (uint16_t i = 0; i < nc && r.ok(); ++i) chs.push_back(r.channel());
        const uint16_t nu = r.u16();
        for (uint16_t i = 0; i < nu && r.ok(); ++i) users.push_back(r.user());
        if (r.ok()) emit serverState(chs, users);
        break;
    }
    case proto::Msg::UserJoined: { auto u = r.user(); if (r.ok()) emit userJoined(u); break; }
    case proto::Msg::UserLeft: { const auto id = r.u32(); if (r.ok()) emit userLeft(id); break; }
    case proto::Msg::UserUpdate: { auto u = r.user(); if (r.ok()) emit userUpdated(u); break; }
    case proto::Msg::ServerCaps: {
        const uint32_t maxChat = r.u32();
        const uint32_t flags = r.u32();
        if (r.ok() && (flags & proto::kCapLongChat) && maxChat > proto::kMaxChatLength) {
            serverLongChat_ = true;
            maxChatBytes_ = std::min<uint32_t>(maxChat, uint32_t(proto::kMaxChatBytes));
            emit chatLimitChanged();
        }
        break;
    }
    case proto::Msg::ChatMessage: { auto e = r.chat(); if (r.ok()) emit chatMessage(e); break; }
    case proto::Msg::ChatMessageLong: { auto e = r.chatLong(); if (r.ok()) emit chatMessage(e); break; }
    case proto::Msg::ChatHistoryLong: {
        const uint32_t ch = r.u32();
        const uint64_t before = r.u64();
        const bool more = r.u8() != 0;
        const uint16_t n = r.u16();
        std::vector<proto::ChatEntry> list;
        list.reserve(n);
        for (uint16_t i = 0; i < n && r.ok(); ++i) list.push_back(r.chatLong());
        if (r.ok()) emit chatHistory(ch, before, more, list);
        break;
    }
    case proto::Msg::DmHistoryLong: {
        const QString peer = QString::fromStdString(r.str());
        const uint64_t before = r.u64();
        const bool more = r.u8() != 0;
        const uint16_t n = r.u16();
        std::vector<proto::ChatEntry> list;
        for (uint16_t i = 0; i < n && r.ok(); ++i) list.push_back(r.chatLong());
        if (r.ok()) emit dmHistory(peer, before, more, list);
        break;
    }
    case proto::Msg::ChatHistory: {
        const uint32_t ch = r.u32();
        const uint64_t before = r.u64();
        const bool more = r.u8() != 0;
        const uint16_t n = r.u16();
        std::vector<proto::ChatEntry> list;
        list.reserve(n);
        for (uint16_t i = 0; i < n && r.ok(); ++i) list.push_back(r.chat());
        if (r.ok()) emit chatHistory(ch, before, more, list);
        break;
    }
    case proto::Msg::DmHistory: {
        const QString peer = QString::fromStdString(r.str());
        const uint64_t before = r.u64();
        const bool more = r.u8() != 0;
        const uint16_t n = r.u16();
        std::vector<proto::ChatEntry> list;
        for (uint16_t i = 0; i < n && r.ok(); ++i) list.push_back(r.chat());
        if (r.ok()) emit dmHistory(peer, before, more, list);
        break;
    }
    case proto::Msg::DmList: {
        const uint16_t n = r.u16();
        std::vector<proto::DmPeer> list;
        for (uint16_t i = 0; i < n && r.ok(); ++i) {
            proto::DmPeer p;
            p.name = r.str(); p.lastTs = r.u64(); p.avatar = r.str(); p.banner = r.str();
            list.push_back(std::move(p));
        }
        if (r.ok()) emit dmList(list);
        break;
    }
    case proto::Msg::ProfileImage: {
        const QString name = QString::fromStdString(r.str());
        const uint8_t kind = r.u8();
        const QString desc = QString::fromStdString(r.str());
        const auto b = r.bytes();
        if (r.ok()) emit profileImage(name, kind, desc, QByteArray(reinterpret_cast<const char*>(b.data()), int(b.size())));
        break;
    }
    case proto::Msg::StreamFeedbackFwd: {
        const uint32_t viewer = r.u32();
        const int loss = r.u16();
        const int kbps = int(r.u32());
        const int raw = r.u16();
        const int qd = r.u16();
        if (r.ok()) emit streamFeedback(viewer, loss, kbps, raw, qd);
        break;
    }
    case proto::Msg::ServerInfo: {
        const QString name = QString::fromStdString(r.str());
        const QString icon = QString::fromStdString(r.str());
        if (r.ok()) {
            if (!name.isEmpty()) serverName_ = name;
            emit serverInfo(name, icon);
        }
        break;
    }
    case proto::Msg::TypingInfo: {
        const uint32_t ch = r.u32();
        const QString peer = QString::fromStdString(r.str());
        const uint32_t uid = r.u32();
        const QString name = QString::fromStdString(r.str());
        if (r.ok()) emit typing(ch, peer, uid, name);
        break;
    }
    case proto::Msg::AdminState: {
        const bool in = r.u8() != 0;
        const QString name = QString::fromStdString(r.str()), role = QString::fromStdString(r.str()), note = QString::fromStdString(r.str());
        if (r.ok()) emit adminState(in, name, role, note);
        break;
    }
    case proto::Msg::AdminResult: {
        const quint32 id = r.u32();
        const bool ok = r.u8() != 0;
        const QString msg = QString::fromStdString(r.str());
        const uint16_t nc = r.u16();
        QStringList cols;
        for (uint16_t i = 0; i < nc && r.ok(); ++i) cols << QString::fromStdString(r.str());
        const uint32_t nr = std::min<uint32_t>(r.u32(), 2000);
        QVariantList rows;
        for (uint32_t i = 0; i < nr && r.ok(); ++i) {
            QVariantMap m;
            for (const QString& c : cols) m.insert(c, QString::fromStdString(r.str()));
            rows << m;
        }
        if (r.ok()) emit adminResult(id, ok, msg, rows);
        break;
    }
    case proto::Msg::DmCleared: {
        const QString peer = QString::fromStdString(r.str());
        if (r.ok() && !peer.isEmpty()) emit dmCleared(peer);
        break;
    }
    case proto::Msg::MessageDeleted: {
        const uint32_t ch = r.u32();
        const QString peer = QString::fromStdString(r.str());
        const uint64_t mid = r.u64();
        const QString by = QString::fromStdString(r.str());
        if (r.ok()) emit messageDeleted(ch, peer, mid, by);
        break;
    }
    case proto::Msg::StreamQualityInfo: {
        const uint32_t uid = r.u32();
        const int kbps = int(r.u32());
        const int fps = r.u8();
        const bool degraded = r.u8() != 0;
        if (r.ok()) emit streamQuality(uid, kbps, fps, degraded);
        break;
    }
    case proto::Msg::FileRemoved: { const auto id = r.u64(); if (r.ok()) emit fileRemoved(id); break; }
    case proto::Msg::StreamStarted: {
        const uint32_t uid = r.u32();
        const int w = r.u16(), h = r.u16(), fps = r.u8();
        const bool audio = r.u8() != 0;
        if (r.ok()) emit streamStarted(uid, w, h, fps, audio);
        break;
    }
    case proto::Msg::StreamStopped: { const auto id = r.u32(); if (r.ok()) emit streamStopped(id); break; }
    case proto::Msg::KeyframeNeeded: emit keyframeNeeded(); break;
    case proto::Msg::Pong: {
        const uint64_t t = r.u64();
        if (r.ok()) {
            rttMs_ = int(platform::monotonicUs() / 1000 - t);
            emit rttChanged(rttMs_);
            if (r.remaining() >= 8) {   // 2.10+ server adds its own clock
                const qint64 server = qint64(r.u64());
                const qint64 wall = QDateTime::currentMSecsSinceEpoch();
                const qint64 off = server + rttMs_ / 2 - wall;
                // the lowest latency measurement is the most accurate; still refresh every 30 s (clock drift)
                if (!haveServerTime_ || rttMs_ <= bestRtt_ + 5 || wall - offsetAtMs_ > 30000) {
                    serverOffsetMs_ = !haveServerTime_ || std::llabs(off - serverOffsetMs_) > 1000
                                          ? off : (serverOffsetMs_ * 3 + off) / 4;
                    bestRtt_ = haveServerTime_ ? std::min(bestRtt_, rttMs_) : rttMs_;
                    offsetAtMs_ = wall;
                    haveServerTime_ = true;
                }
            }
        }
        break;
    }
    case proto::Msg::Error: emit serverError(QString::fromStdString(r.str())); break;
    case proto::Msg::ChannelAdded: { auto c = r.channel(); if (r.ok()) emit channelAdded(c); break; }
    case proto::Msg::ChannelRemoved: { const auto id = r.u32(); if (r.ok()) emit channelRemoved(id); break; }
    case proto::Msg::ChannelMeta: { auto c = r.channelMeta(); if (r.ok()) emit channelMeta(c); break; }
    case proto::Msg::ReadState: {
        const quint32 ch = r.u32();
        const QString peer = QString::fromStdString(r.str());
        const int n = r.u16();
        QVariantMap m;
        for (int i = 0; i < n && r.ok(); ++i) {
            const QString name = QString::fromStdString(r.str());
            const quint64 id = r.u64();
            if (r.ok()) m.insert(name, id);
        }
        if (r.ok()) emit readState(ch, peer, m);
        break;
    }
    case proto::Msg::ReadUpdate: {
        const quint32 ch = r.u32();
        const QString peer = QString::fromStdString(r.str());
        const QString name = QString::fromStdString(r.str());
        const quint64 id = r.u64();
        if (r.ok()) emit readUpdate(ch, peer, name, id);
        break;
    }
    case proto::Msg::ActivityCatalog:
    case proto::Msg::ActivityStatus:
    case proto::Msg::ActivityFileChunk:
    case proto::Msg::ActivityManifest:
    case proto::Msg::ActivityEvent:
    case proto::Msg::ActivityStateKey:
    case proto::Msg::ActivitySnapshot:
        emit activityMessage(int(type), QByteArray(reinterpret_cast<const char*>(data), int(len)));
        break;
    default: break; // unknown messages are ignored for forward compatibility
    }
}

// ------------------------------------------------------------------ helpers
void ControlClient::announceCaps() {
    proto::Writer w;
    w.u32(proto::kCapLongChat);
    send(proto::Msg::ClientCaps, w.buf);   // an old server ignores unknown messages
}

void ControlClient::joinChannel(quint32 id) { proto::Writer w; w.u32(id); send(proto::Msg::JoinChannel, w.buf); }
void ControlClient::leaveChannel() { send(proto::Msg::LeaveChannel); }
bool ControlClient::sendChat(quint32 ch, const QString& text) {
    const std::string t = u8(text);
    if (t.empty() || t.size() > maxChatBytes_) return false;   // never cut or split: the caller reports it
    proto::Writer w;
    w.u32(ch);
    if (serverLongChat_ && t.size() > proto::kMaxChatLength) {
        w.lstr(t);
        send(proto::Msg::ChatSendLong, w.buf);
    } else {
        w.str(t);
        send(proto::Msg::ChatSend, w.buf);
    }
    return true;
}
void ControlClient::setState(quint8 flags) { proto::Writer w; w.u8(flags); send(proto::Msg::SetState, w.buf); }
void ControlClient::startStream(int wd, int h, int fps, bool audio) {
    proto::Writer w;
    w.u16(uint16_t(wd)); w.u16(uint16_t(h)); w.u8(uint8_t(fps)); w.u8(audio ? 1 : 0);
    send(proto::Msg::StreamStart, w.buf);
}
void ControlClient::stopStream() { send(proto::Msg::StreamStop); }
void ControlClient::subscribeStream(quint32 id) { proto::Writer w; w.u32(id); send(proto::Msg::StreamSubscribe, w.buf); }
void ControlClient::unsubscribeStream(quint32 id) { proto::Writer w; w.u32(id); send(proto::Msg::StreamUnsubscribe, w.buf); }
void ControlClient::requestKeyframe(quint32 id) { proto::Writer w; w.u32(id); send(proto::Msg::KeyframeRequest, w.buf); }
void ControlClient::requestHistory(quint32 id, quint64 before) {
    proto::Writer w; w.u32(id); w.u64(before); send(proto::Msg::RequestHistory, w.buf);
}
bool ControlClient::sendDm(const QString& to, const QString& text) {
    const std::string t = u8(text);
    if (t.empty() || t.size() > maxChatBytes_) return false;
    proto::Writer w;
    w.str(u8(to));
    if (serverLongChat_ && t.size() > proto::kMaxChatLength) {
        w.lstr(t);
        send(proto::Msg::DmSendLong, w.buf);
    } else {
        w.str(t);
        send(proto::Msg::DmSend, w.buf);
    }
    return true;
}
void ControlClient::requestDmHistory(const QString& peer, quint64 before) {
    proto::Writer w; w.str(u8(peer)); w.u64(before); send(proto::Msg::RequestDmHistory, w.buf);
}
void ControlClient::requestDmList() { send(proto::Msg::RequestDmList); }
void ControlClient::adminLogin(const QString& name, const QString& password) {
    proto::Writer w;
    w.str(u8(name));
    w.str(u8(password));
    send(proto::Msg::AdminLogin, w.buf);
}
void ControlClient::adminLogout() { send(proto::Msg::AdminLogout); }
void ControlClient::adminRequest(quint32 reqId, const QString& op, const QVariantMap& args) {
    proto::Writer w;
    w.u32(reqId);
    w.str(u8(op));
    w.u16(uint16_t(std::min<qsizetype>(args.size(), 24)));
    int n = 0;
    for (auto it = args.constBegin(); it != args.constEnd() && n < 24; ++it, ++n) {
        w.str(u8(it.key()));
        w.str(u8(it.value().toString()));
    }
    send(proto::Msg::AdminRequest, w.buf);
}
void ControlClient::clearDm(const QString& peer) {
    proto::Writer w; w.str(u8(peer)); send(proto::Msg::ClearDm, w.buf);
}
void ControlClient::setProfile(quint8 kind, const QString& d) {
    proto::Writer w; w.u8(kind); w.str(u8(d)); send(proto::Msg::SetProfile, w.buf);
}
void ControlClient::setProfileImage(quint8 kind, const QByteArray& b) {
    proto::Writer w;
    w.u8(kind);
    w.u32(uint32_t(b.size()));
    w.raw(b.constData(), size_t(b.size()));
    send(proto::Msg::SetProfileImage, w.buf);
}
void ControlClient::requestProfileImage(const QString& name, quint8 kind) {
    proto::Writer w; w.str(u8(name)); w.u8(kind); send(proto::Msg::RequestProfileImage, w.buf);
}
// Persistent id specific to the computer: MachineGuid on Windows, machine-id on Linux (QSysInfo::machineUniqueId).
// If it cannot be read, generated randomly once and written to settings. Derived separately per name.
std::array<uint8_t, 32> ControlClient::deviceIdFor(const QString& username) {
    QByteArray base = QSysInfo::machineUniqueId();
    if (base.isEmpty()) {
        QSettings st(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz");
        base = QByteArray::fromHex(st.value("identity/secret").toByteArray());
        if (base.size() != 32) {
            base.resize(32);
            for (int i = 0; i < 32; i += 4) {
                const quint32 r = QRandomGenerator::system()->generate();
                std::memcpy(base.data() + i, &r, 4);
            }
            st.setValue("identity/secret", base.toHex());
        }
    }
    const QByteArray msg = "telsiz-device-v1|" + base + "|" + username.toLower().toUtf8();
    const auto d = proto::Sha256::hash(msg.constData(), size_t(msg.size()));
    std::array<uint8_t, 32> out{};
    std::copy(d.begin(), d.end(), out.begin());
    return out;
}

void ControlClient::setServerInfo(const QString& name, quint8 op, const QString& preset, const QByteArray& b) {
    proto::Writer w;
    w.str(u8(name));
    w.u8(op);
    w.str(u8(preset));
    w.u32(uint32_t(b.size()));
    if (!b.isEmpty()) w.raw(b.constData(), size_t(b.size()));
    send(proto::Msg::SetServerInfo, w.buf);
}

void ControlClient::sendTyping(quint32 channelId, const QString& dmPeer) {
    proto::Writer w; w.u32(channelId); w.str(u8(dmPeer)); send(proto::Msg::Typing, w.buf);
}

void ControlClient::sendStreamFeedback(quint32 sid, int loss, int kbps, int raw, int qdelay) {
    proto::Writer w; w.u32(sid); w.u16(uint16_t(std::clamp(loss, 0, 1000))); w.u32(uint32_t(std::max(0, kbps)));
    w.u16(uint16_t(std::clamp(raw, 0, 1000))); w.u16(uint16_t(std::clamp(qdelay, 0, 60000)));
    send(proto::Msg::StreamFeedback, w.buf);
}
void ControlClient::deleteMessage(quint32 ch, const QString& peer, quint64 mid) {
    proto::Writer w; w.u32(ch); w.str(u8(peer)); w.u64(mid);
    send(proto::Msg::DeleteMessage, w.buf);
}
void ControlClient::sendStreamQuality(int kbps, int fps, bool degraded) {
    proto::Writer w; w.u32(uint32_t(kbps)); w.u8(uint8_t(fps)); w.u8(degraded ? 1 : 0);
    send(proto::Msg::StreamQuality, w.buf);
}
void ControlClient::createChannel(const QString& name, quint32 color, const QString& icon) {
    proto::Writer w;
    w.str(u8(name));
    if (color || !icon.isEmpty()) { w.u32(color); w.str(u8(icon)); }   // only if chosen (compatible with old servers)
    send(proto::Msg::CreateChannel, w.buf);
}
void ControlClient::deleteChannel(quint32 id) { proto::Writer w; w.u32(id); send(proto::Msg::DeleteChannel, w.buf); }
void ControlClient::markRead(quint32 channelId, const QString& dmPeer, quint64 messageId) {
    proto::Writer w;
    w.u32(channelId);
    w.str(u8(dmPeer));
    w.u64(messageId);
    send(proto::Msg::MarkRead, w.buf);
}

void ControlClient::updateChannel(quint32 id, const QString& name, quint32 color, const QString& icon) {
    proto::Writer w;
    w.u32(id);
    w.str(u8(name));
    w.u32(color);
    w.str(u8(icon));
    send(proto::Msg::UpdateChannel, w.buf);
}
