#pragma once

#include <array>
#include <cstdint>
// =============================================================================
//  ControlClient - TCP control channel (chat, state, session)
//  Authentication: Hello → Challenge(nonce) → Auth(SHA256(nonce||SHA256(password)))
// =============================================================================

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <vector>

#include "Protocol.h"
#include "SecureSocket.h"

class QSslSocket;

class ControlClient : public QObject {
    Q_OBJECT
public:
    explicit ControlClient(QObject* parent = nullptr);
    ~ControlClient() override;

    void connectToServer(const QString& host, quint16 port, const QString& username, const QString& password,
                         const sona::net::ServerTrust& trust);
    void disconnectFromServer();
    // Self-Healing: TCP open but media (UDP) dead; drops the connection through the existing error path → the reconnect
    // loop (with backoff) of AppController takes over. NOT a user disconnect (userDisconnect_ is not set).
    void dropForRecovery() { fail(tr("Medya bağlantısı yanıt vermiyor")); }
    bool isConnected() const;
    // v5 keys are given once and the copy here is erased (a second transport cannot be set up with the same key)
    bool takeMediaKeys(proto::MediaKeys& out);
    QByteArray fileToken() const { return fileToken_; }
    QString trustMode() const { return trustMode_; }   // "ca" | "pin" | "" (old mode / not connected)
    // Server clock (ms, Unix): synced by Ping/Pong; local clock with an old server
    qint64 serverTimeMs() const;
    QString peerAddress() const; // IP resolved for UDP

    void send(proto::Msg type, const std::vector<uint8_t>& payload = {});

    // convenience
    void joinChannel(quint32 id);
    void leaveChannel();
    // Chat text goes out as ONE message: ChatSendLong when the server announced long-chat support, else the legacy u16 message.
    // false = not sent (text over the server's limit); nothing is cut or split.
    bool sendChat(quint32 channelId, const QString& text);
    // Largest chat text (UTF-8 bytes) the connected server accepts: 4000 for an old server until ServerCaps arrives.
    quint32 maxChatBytes() const { return maxChatBytes_; }
    void setState(quint8 flags);
    void startStream(int w, int h, int fps, bool audio);
    void stopStream();
    void subscribeStream(quint32 userId);
    void unsubscribeStream(quint32 userId);
    void requestKeyframe(quint32 streamerId);
    void requestHistory(quint32 channelId, quint64 beforeId = 0);
    bool sendDm(const QString& toName, const QString& text);
    void requestDmHistory(const QString& peer, quint64 beforeId = 0);
    void requestDmList();
    void clearDm(const QString& peer);
    // Admin panel: authorization ONLY on the server; only forwarding here. The password is not stored or logged.
    void adminLogin(const QString& name, const QString& password);
    void adminLogout();
    void adminRequest(quint32 reqId, const QString& op, const QVariantMap& args);   // clears only one's own view
    void setProfile(quint8 kind, const QString& descriptor);
    void setProfileImage(quint8 kind, const QByteArray& bytes);
    void requestProfileImage(const QString& name, quint8 kind);
    void sendStreamFeedback(quint32 streamerId, int lossPermille, int rxKbps, int rawLossPermille, int queueDelayMs);
    void deleteMessage(quint32 channelId, const QString& dmPeer, quint64 messageId);
    void sendTyping(quint32 channelId, const QString& dmPeer);
    void setServerInfo(const QString& name, quint8 iconOp, const QString& preset, const QByteArray& image);
    static std::array<uint8_t, 32> deviceIdFor(const QString& username);
    void sendStreamQuality(int kbps, int fps, bool degraded);
    void createChannel(const QString& name, quint32 color = 0, const QString& icon = QString());
    void deleteChannel(quint32 id);
    void updateChannel(quint32 id, const QString& name, quint32 color, const QString& icon);
    void markRead(quint32 channelId, const QString& dmPeer, quint64 messageId);

    int rttMs() const { return rttMs_; }
    // Performance Monitor: TCP control channel byte totals (GUI thread only; monotonic)
    quint64 tcpBytesOut() const { return tcpOut_; }
    quint64 tcpBytesIn() const { return tcpIn_; }

signals:
    void connectionProgress(const QString& status);
    void authenticated(quint32 userId, quint64 udpToken, quint16 udpPort, const QString& serverName);
    void authFailed(const QString& reason, bool rejectedByServer);
    void trustProblem(const QString& kind);   // "pin-missing" | "pin-stale" (SecureSocket.h); comes before authFailed
    void nameRequired();   // server password correct but no name was sent (first sign-in): comes right before authFailed
    void disconnected(const QString& reason, bool wasAuthenticated);

    void mediaRekeyed();   // taken with takeMediaKeys()

    void serverState(const std::vector<proto::Channel>& channels, const std::vector<proto::User>& users);
    void userJoined(const proto::User& u);
    void userLeft(quint32 userId);
    void userUpdated(const proto::User& u);
    void chatMessage(const proto::ChatEntry& e);
    void chatLimitChanged();   // the server announced its chat size limit (ServerCaps) or the connection was reset
    void chatHistory(quint32 channelId, quint64 beforeId, bool hasMore, const std::vector<proto::ChatEntry>& entries);
    void dmHistory(const QString& peer, quint64 beforeId, bool hasMore, const std::vector<proto::ChatEntry>& entries);
    void dmList(const std::vector<proto::DmPeer>& peers);
    void dmCleared(const QString& peer);
    void adminState(bool loggedIn, const QString& name, const QString& role, const QString& note);
    void adminResult(quint32 reqId, bool ok, const QString& message, const QVariantList& rows);
    void profileImage(const QString& name, quint8 kind, const QString& descriptor, const QByteArray& bytes);
    void streamFeedback(quint32 viewerId, int lossPermille, int rxKbps, int rawLossPermille, int queueDelayMs);
    void messageDeleted(quint32 channelId, const QString& dmPeer, quint64 messageId, const QString& byName);
    void typing(quint32 channelId, const QString& dmPeer, quint32 userId, const QString& name);
    void serverInfo(const QString& name, const QString& iconDesc);
    void streamQuality(quint32 userId, int kbps, int fps, bool degraded);
    void fileRemoved(quint64 fileId);
    void streamStarted(quint32 userId, int w, int h, int fps, bool audio);
    void streamStopped(quint32 userId);
    void keyframeNeeded();
    void channelAdded(const proto::Channel& c);
    void channelRemoved(quint32 channelId);
    void channelMeta(const proto::Channel& c);
    void readState(quint32 channelId, const QString& dmPeer, const QVariantMap& nameToMessageId);
    void readUpdate(quint32 channelId, const QString& dmPeer, const QString& name, quint64 messageId);
    void activityMessage(int type, const QByteArray& body);   // ActivityCatalog..ActivitySnapshot (ActivityManager decodes)
    void serverError(const QString& message);
    void rttChanged(int ms);

private:
    void onReadyRead();
    void handleFrame(proto::Msg type, const uint8_t* data, size_t len);
    void fail(const QString& reason);

    QSslSocket* sock_ = nullptr;
    bool legacy_ = false;
    proto::MediaKeys keys_;
    bool haveKeys_ = false;
    QByteArray fileToken_;
    quint32 pendingUserId_ = 0;   // v5: AuthResult geldi, MediaKeys bekleniyor
    quint16 pendingUdpPort_ = 0;
    void wipeKeys();
    bool secured_ = false;   // channel verified (legacy: TCP connected); no data is sent before
    QByteArray buf_;
    QTimer pingTimer_;
    QTimer timeoutTimer_;
    QString username_;
    QString password_;
    QString serverName_;
    quint64 tcpOut_ = 0, tcpIn_ = 0;
    quint32 maxChatBytes_ = 4000;       // proto::kMaxChatLength until the server announces more (ServerCaps)
    bool serverLongChat_ = false;
    void announceCaps();                // ClientCaps right before the first request (ordering on the TCP stream)
    bool authenticated_ = false;
    bool closing_ = false;
    bool rejected_ = false;
    QString trustMode_;   // "ca" | "pin" | "" (old mode / not connected)
    int rttMs_ = -1;
    qint64 serverOffsetMs_ = 0;   // server clock - local clock
    int bestRtt_ = 1 << 30;
    qint64 offsetAtMs_ = 0;
    bool haveServerTime_ = false;
};
