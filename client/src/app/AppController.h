#pragma once

#include "net/SecureSocket.h"
#include "SonaVersion.h"
// =============================================================================
//  AppController - bridge between QML and the engines (network, audio, video)
// =============================================================================

#include <QHash>
#include <QObject>
#include <QMap>
#include <QRect>
#include <QElapsedTimer>
#include <QSet>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "Models.h"
#include "runtime/RuntimeCoordinator.h"
#include "video/ReceiverSet.h"
#include "Protocol.h"
#include "Settings.h"
#include "video/ScreenCapture.h"

class ControlClient;
class MediaTransport;
class AudioEngine;
class StreamSender;
class StreamReceiver;
class FileTransferManager;
class TrayController;
class ProfileImageStore;
class SoundLibrary;
class ActivityManager;
class PerfMonitor;

class ShareHighlight;
class AppController : public QObject {
    Q_OBJECT
    Q_PROPERTY(int connectionState READ connectionState NOTIFY connectionStateChanged)
    // the saved automatic sign-in at startup is running (main interface + connection state shown instead of the connect screen)
    Q_PROPERTY(bool autoConnecting READ autoConnecting NOTIFY connectionStateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(QString serverName READ serverName NOTIFY serverInfoChanged)
    Q_PROPERTY(bool insecureConnection READ insecureConnection NOTIFY serverInfoChanged)
    Q_PROPERTY(QString trustProblem READ trustProblem NOTIFY trustProblemChanged)   // "pin-missing" | "pin-stale" | ""
    Q_PROPERTY(QString trustSummary READ trustSummary NOTIFY serverInfoChanged)     // how the connected server was verified
    Q_PROPERTY(bool nameRequired READ nameRequired NOTIFY nameRequiredChanged)   // first sign-in: the server asks for a user name
    Q_PROPERTY(QString serverIcon READ serverIcon NOTIFY serverInfoChanged)
    Q_PROPERTY(QString serverAddress READ serverAddress NOTIFY connectionStateChanged)
    Q_PROPERTY(quint32 myUserId READ myUserId NOTIFY connectionStateChanged)
    Q_PROPERTY(QString myName READ myName NOTIFY connectionStateChanged)
    Q_PROPERTY(quint32 currentChannelId READ currentChannelId NOTIFY currentChannelChanged)
    Q_PROPERTY(QString currentChannelName READ currentChannelName NOTIFY currentChannelInfoChanged)
    Q_PROPERTY(QString currentChannelColor READ currentChannelColor NOTIFY currentChannelInfoChanged)
    Q_PROPERTY(QString currentChannelIcon READ currentChannelIcon NOTIFY currentChannelInfoChanged)
    Q_PROPERTY(quint32 voiceChannelId READ voiceChannelId NOTIFY voiceChannelChanged)
    Q_PROPERTY(QString voiceChannelName READ voiceChannelName NOTIFY voiceChannelInfoChanged)
    Q_PROPERTY(bool muted READ muted NOTIFY selfStateChanged)
    Q_PROPERTY(bool deafened READ deafened NOTIFY selfStateChanged)
    Q_PROPERTY(bool streaming READ streaming NOTIFY streamingChanged)
    Q_PROPERTY(bool selfSpeaking READ selfSpeaking NOTIFY speakingChanged)
    Q_PROPERTY(QVariantList speakingUsers READ speakingUsers NOTIFY speakingChanged)
    Q_PROPERTY(int pingMs READ pingMs NOTIFY pingChanged)
    // UDP ping loss of the voice path (%), -1 if unknown; with pingChanged (on the 1 s tick, only when changed)
    Q_PROPERTY(int lossPct READ lossPct NOTIFY pingChanged)
    Q_PROPERTY(bool udpOk READ udpOk NOTIFY pingChanged)
    Q_PROPERTY(qreal inputLevel READ inputLevel NOTIFY inputLevelChanged)
    Q_PROPERTY(qreal inputLevelDb READ inputLevelDb NOTIFY inputLevelChanged)
    Q_PROPERTY(QVariantList activeStreams READ activeStreams NOTIFY usersChanged)
    Q_PROPERTY(QVariantList idleUsers READ idleUsers NOTIFY usersChanged)
    // same content as idleUsers, a model with targeted row updates (so the QML Repeater does not recreate on every change)
    Q_PROPERTY(QObject* idleUserModel READ idleUserModel CONSTANT)
    Q_PROPERTY(int onlineCount READ onlineCount NOTIFY usersChanged)
    Q_PROPERTY(QObject* channels READ channels CONSTANT)
    Q_PROPERTY(QObject* chat READ chat CONSTANT)
    Q_PROPERTY(QObject* streams READ streams CONSTANT)
    Q_PROPERTY(QObject* settings READ settings CONSTANT)
    Q_PROPERTY(quint32 focusedStream READ focusedStream WRITE setFocusedStream NOTIFY focusedStreamChanged)
    Q_PROPERTY(QVariantMap ownStreamStats READ ownStreamStats NOTIFY statsTick)
    Q_PROPERTY(bool micTest READ micTest WRITE setMicTest NOTIFY micTestChanged)
    Q_PROPERTY(bool loopbackSupported READ loopbackSupported CONSTANT)
    Q_PROPERTY(bool noiseSuppressionAvailable READ noiseSuppressionAvailable CONSTANT)
    Q_PROPERTY(bool globalPttSupported READ globalPttSupported CONSTANT)
    Q_PROPERTY(bool pttActive READ pttActive NOTIFY pttActiveChanged)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    // v2
    Q_PROPERTY(QString currentDm READ currentDm NOTIFY currentChannelChanged)
    // "NEW MESSAGES" divider: id of the first unread (someone else's) message if any when entering the conversation; else 0
    Q_PROPERTY(qreal firstUnreadId READ firstUnreadIdReal NOTIFY firstUnreadChanged)
    Q_PROPERTY(QVariantList dmConversations READ dmConversations NOTIFY dmChanged)
    // Largest chat text (UTF-8 bytes) the connected server accepts (4000 for an old server, 262144 for a long-chat server)
    Q_PROPERTY(int maxChatBytes READ maxChatBytes NOTIFY chatLimitChanged)
    Q_PROPERTY(QVariantMap dmPeerInfo READ dmPeerInfo NOTIFY dmChanged)
    Q_PROPERTY(QVariantList roomMembers READ roomMembers NOTIFY usersChanged)
    Q_PROPERTY(QString myAvatar READ myAvatar NOTIFY usersChanged)
    Q_PROPERTY(QString myBanner READ myBanner NOTIFY usersChanged)
    Q_PROPERTY(int recentImagesRevision READ recentImagesRevision NOTIFY recentImagesChanged)
    Q_PROPERTY(int imagesRevision READ imagesRevision NOTIFY imagesChanged)
    Q_PROPERTY(QObject* transfers READ transfers CONSTANT)
    Q_PROPERTY(QObject* activities READ activities CONSTANT)
    Q_PROPERTY(bool historyHasMore READ historyHasMore NOTIFY historyStateChanged)
    Q_PROPERTY(bool historyLoading READ historyLoading NOTIFY historyStateChanged)
    Q_PROPERTY(bool echoCancelAvailable READ echoCancelAvailable CONSTANT)
    Q_PROPERTY(bool maximized READ maximized NOTIFY maximizedChanged)
    Q_PROPERTY(bool windowMoving READ windowMoving NOTIFY windowMovingChanged)
    Q_PROPERTY(int thumbsRevision READ thumbsRevision NOTIFY thumbsChanged)
    Q_PROPERTY(QString typingText READ typingText NOTIFY typingChanged)
    Q_PROPERTY(QStringList typingNames READ typingNames NOTIFY typingChanged)   // names are shown bold
    Q_PROPERTY(bool quitting READ quitting NOTIFY quittingChanged)
    Q_PROPERTY(bool trayAvailable READ trayAvailable CONSTANT)
    Q_PROPERTY(bool shortcutsSupported READ shortcutsSupported CONSTANT)
    Q_PROPERTY(int dmUnreadTotal READ dmUnreadTotal NOTIFY dmChanged)
    // binding triggers (constant value; NOTIFY only makes bindings re-evaluate)
    Q_PROPERTY(int usersRevision READ zero NOTIFY usersChanged)
    Q_PROPERTY(int readRevision READ readRevision NOTIFY readsChanged)
    Q_PROPERTY(int dmRevision READ zero NOTIFY dmChanged)

public:
    enum ConnectionState { Disconnected = 0, Connecting = 1, Connected = 2, Reconnecting = 3 };
    Q_ENUM(ConnectionState)

    explicit AppController(QObject* parent = nullptr);
    ~AppController() override;

    // ---- connection
    Q_INVOKABLE void connectToServer(const QString& address, int port, const QString& username,
                                     const QString& password, bool rememberPassword, bool autoConnect,
                                     const QString& fingerprint = QString(), bool legacyInsecure = false);
    Q_INVOKABLE void connectSaved(int index);
    bool insecureConnection() const { return trust_.legacy; }
    bool nameRequired() const { return nameRequired_; }
    QString trustProblem() const { return trustProblem_; }
    QString trustSummary() const;
    // The saved fingerprint is stale (the server moved to a CA certificate): with user approval the pin is deleted and it reconnects
    Q_INVOKABLE void clearSavedPinAndReconnect();
    // After the server said "name required": validates the name and reconnects with the same address/password/trust setting
    Q_INVOKABLE void submitUsername(const QString& name);
    Q_INVOKABLE void cancelNameRequest();
    Q_INVOKABLE void disconnectFromServer();
    Q_INVOKABLE void tryAutoConnect();
    // Connection files (.sona): read and offer to the user. Nothing connects until the user confirms and presses Connect.
    Q_INVOKABLE void openConnectionFile(const QString& pathOrUrl);
    Q_INVOKABLE bool fileAssociated() const;
    Q_INVOKABLE bool setFileAssociation(bool on);
    void suppressAutoConnect() { noAutoConnect_ = true; }   // started with a connection file
    bool autoConnecting() const { return autoConnecting_; }

    // ---- odalar / sohbet
    Q_INVOKABLE void selectChannel(quint32 channelId);
    // Ctrl+K quick switcher list: rooms, online people, private messages
    Q_INVOKABLE QVariantList switcherItems() const;
    Q_INVOKABLE void joinVoice(quint32 channelId);
    Q_INVOKABLE void leaveVoice();
    // false: not sent (not connected / no target) — the input box is not cleared (B5)
    Q_INVOKABLE bool sendChat(const QString& text);
    Q_INVOKABLE int utf8Size(const QString& text) const;   // composer size counter (UTF-8 bytes of the text as it will be sent)
    int maxChatBytes() const;
    // Segments of a rich message (code blocks / long text) for MessageBody.qml: list of {code, html, lang, hl, text, preview, lines, plain}
    Q_INVOKABLE QVariantList richSegments(const QString& raw) const;
    Q_INVOKABLE void createChannel(const QString& name, const QString& color = QString(), const QString& icon = QString());
    Q_INVOKABLE void deleteChannel(quint32 channelId);
    // Room name, name color ("" = default, "#rrggbb") and icon ("", "preset:x", "emoji:x")
    Q_INVOKABLE void updateChannel(quint32 channelId, const QString& name, const QString& color, const QString& icon);

    // ---- ses
    Q_INVOKABLE void toggleMute();
    Q_INVOKABLE void toggleDeafen();
    Q_INVOKABLE QStringList inputDevices() const;
    Q_INVOKABLE QStringList outputDevices() const;
    Q_INVOKABLE void setUserVolume(quint32 userId, int percent);
    Q_INVOKABLE int userVolume(quint32 userId) const;
    Q_INVOKABLE void setStreamVolume(quint32 userId, int percent);
    Q_INVOKABLE void setPttPressed(bool pressed);
    // 16.2: while the microphone level meter in settings is open, capture DSP runs outside a voice channel too
    Q_INVOKABLE void setLevelMeterActive(bool on);
    Q_INVOKABLE void setPttKey(int qtKey, const QString& displayName);
    // Readable key name (e.g. "Num 5", "Pause"); empty if unknown
    Q_INVOKABLE QString keyName(int qtKey) const;

    // ---- stream
    Q_INVOKABLE QVariantList captureSources();
    // Builds thumbnails of the last captureSources() list in the background; thumbsRevision increases when done
    Q_INVOKABLE void refreshCaptureThumbnails();
    // Downloads links dragged/pasted from the web (http, data:) and prepares them as attachments
    Q_INVOKABLE void fetchRemoteAttachments(const QStringList& urls);
    Q_INVOKABLE QStringList availableEncoders() const;
    Q_INVOKABLE bool startStream(const QString& sourceId, int resolution, int fps, int bitrateKbps, bool withAudio);
    Q_INVOKABLE void stopStream();
    Q_INVOKABLE void setStreamBitrate(int kbps);
    Q_INVOKABLE void watchStream(quint32 userId);
    Q_INVOKABLE void unwatchStream(quint32 userId);
    Q_INVOKABLE bool isWatching(quint32 userId) const;
    Q_INVOKABLE void attachStreamSink(quint32 userId, QObject* videoSink);
    Q_INVOKABLE QVariantMap streamStats(quint32 userId) const;
    Q_INVOKABLE QString userName(quint32 userId) const;
    // Single user for a profile card: userToMap + online/channelName if online, else name + avatar
    Q_INVOKABLE QVariantMap userInfo(const QString& name) const;

    // ---- private messages
    Q_INVOKABLE void openDm(const QString& name);
    Q_INVOKABLE void clearDm(const QString& name);   // "Delete chat": your own view only (the other side and the server copy stay)
    Q_INVOKABLE QString avatarFor(const QString& name, int usersRev = 0, int dmRev = 0) const;
    Q_INVOKABLE void loadOlder();

    // ---- profil
    Q_INVOKABLE void setProfilePreset(int kind, int preset);
    Q_INVOKABLE void clearProfile(int kind);
    Q_INVOKABLE bool setProfileImageFile(int kind, const QString& fileUrl);
    Q_INVOKABLE QString profileUrl(const QString& name, int kind, const QString& descriptor, int revision);

    // ---- dosyalar
    Q_INVOKABLE void uploadFiles(const QVariant& urls, const QString& caption = QString());
    // Message + attachments (pasted screenshots, chosen files). The text becomes the first file's caption.
    Q_INVOKABLE void deleteMessage(quint64 messageId);
    Q_INVOKABLE void previewSound(int theme, int event);

    // ---- notification sound library: a separate sound for 3 events (slot: "message" | "stream" | "join")
    Q_PROPERTY(int soundsRevision READ soundsRevision NOTIFY soundsChanged)
    int soundsRevision() const { return soundsRevision_; }
    Q_INVOKABLE QVariantList soundList() const;
    Q_INVOKABLE QString soundTitle(const QString& id) const;
    Q_INVOKABLE QString soundForSlot(const QString& slot) const;      // effective (resolved) sound
    Q_INVOKABLE QString defaultSoundForSlot(const QString& slot) const;
    Q_INVOKABLE void setSoundForSlot(const QString& slot, const QString& id);
    Q_INVOKABLE void resetSounds();

    // ---- okundu bilgisi
    int readRevision() const { return readRevision_; }
    // ChatView calls it when the window is active and the message visible (newest visible message)
    Q_INVOKABLE void markSeen(quint64 messageId);
    // B4: search in the loaded messages of the open conversation (newest first, at most 50); result {messageId,row,userName,time,snippet}
    Q_INVOKABLE QVariantList searchLoaded(const QString& query) const;
    Q_INVOKABLE void clearUnreadMark() { unreadMark_ = 0; updateFirstUnread(); }
    // Who has read this message (except you and the author): [{name, avatar}]
    Q_INVOKABLE QVariantList readersOf(quint64 messageId, const QString& author) const;
    Q_INVOKABLE int playSound(const QString& id);                     // preview; returns the length (ms)
    Q_INVOKABLE void stopSoundPreview();
    Q_INVOKABLE QString importSound(const QString& pathOrUrl);       // new id or ""
    Q_INVOKABLE void removeSound(const QString& id);
    Q_INVOKABLE void setServerName(const QString& name);
    Q_INVOKABLE void setServerIconPreset(int preset);   // -1: remove
    Q_INVOKABLE int keyboardModifiers() const;
    Q_INVOKABLE void notifyTyping();
    Q_INVOKABLE void sendWithAttachments(const QString& text, const QVariant& paths);
    // url / file path / url list -> list of local paths
    Q_INVOKABLE QStringList localPaths(const QVariant& urls) const;
    // {path, url, name, size, ext, isImage, exists}
    Q_INVOKABLE QVariantMap describeFile(const QString& path) const;
    // Saves a clipboard image as PNG and returns its path, or the paths of a file list; else empty
    Q_INVOKABLE QStringList clipboardAttachments();
    Q_INVOKABLE bool copyImageToClipboard(const QString& pathOrUrl);
    Q_INVOKABLE void copyText(const QString& text);

    // ---- pencere / tepsi
    Q_INVOKABLE void toggleMaximize(QObject* window);
    Q_INVOKABLE void beginWindowDrag(QObject* window, qreal localX, qreal localY);
    Q_INVOKABLE void requestQuit();
    // Before an update: names of active work that would be interrupted (empty = safe)
    QStringList updateBusyReasons() const;
    Q_INVOKABLE void showTrayHint();
    void setTray(TrayController* t) { tray_ = t; }
    void setWindowMoving(bool moving);
    bool windowMoving() const { return windowMoving_; }

    // ---- getter'lar
    int connectionState() const { return state_; }
    PerfMonitor* perfMonitor() const { return perf_; }
    Q_INVOKABLE QObject* perf() const;   // QML: app.perf.attach()/detach()/summary
    // Adaptive Engine: 0 off, 1 shadow, 2 active-experimental (QSettings perf/adaptiveMode)
    Q_INVOKABLE int adaptiveMode() const { return int(rt_.adaptiveMode()); }
    Q_INVOKABLE void setAdaptiveMode(int mode);
    Q_INVOKABLE QVariantMap adaptiveStatus() const;
    // Self-Healing Engine: 0 off, 1 shadow, 2 active-experimental (QSettings perf/healingMode)
    Q_INVOKABLE int healingMode() const { return int(rt_.healingMode()); }
    Q_INVOKABLE void setHealingMode(int mode);
    Q_INVOKABLE QVariantMap healingStatus() const;   // called only while the Performance panel is open (no QVariantMap is built when closed)
    // Resource management: mode 0 off, 1 shadow, 2 active (perf/resourceMode)
    Q_INVOKABLE int resourceMode() const { return int(rt_.resourceMode()); }
    Q_INVOKABLE void setResourceMode(int mode);
    Q_INVOKABLE QVariantMap resourceStatus() const;   // called only while the panel is open
    Q_INVOKABLE void setStageVisible(bool visible);   // QML: is the stream stage visible (MainView.stageVisible)
    void setWindowState(int state);                   // resource::WindowState: 0 visible, 1 unfocused, 2 minimized, 3 hidden (tray)
    QString statusText() const { return statusText_; }
    QString lastError() const { return lastError_; }
    QString serverName() const { return serverName_; }
    QString serverAddress() const { return serverAddress_; }
    QString serverIcon() const { return serverIcon_; }
    quint32 myUserId() const { return myId_; }
    QString myName() const { return myName_; }
    quint32 currentChannelId() const { return currentChannel_; }
    QString currentChannelName() const;
    QString currentChannelColor() const { return channelModel_.get(channelModel_.rowOf(currentChannel_)).value("nameColor").toString(); }
    QString currentChannelIcon() const { return channelModel_.get(channelModel_.rowOf(currentChannel_)).value("icon").toString(); }
    quint32 voiceChannelId() const { return voiceChannel_; }
    QString voiceChannelName() const;
    bool muted() const { return muted_; }
    bool deafened() const { return deafened_; }
    bool streaming() const { return streaming_; }
    bool selfSpeaking() const { return selfSpeaking_; }
    QVariantList speakingUsers() const { return speaking_; }
    int pingMs() const { return pingMs_; }
    int lossPct() const { return lossPct_; }
    bool udpOk() const;
    qreal inputLevel() const { return inputLevel_; }
    qreal inputLevelDb() const { return inputLevelDb_; }
    QVariantList activeStreams() const;
    QVariantList idleUsers() const;
    QObject* idleUserModel() { return &idleUserModel_; }
    int onlineCount() const { return int(users_.size()); }
    QObject* channels() { return &channelModel_; }
    QObject* chat() { return &chatModel_; }
    QObject* streams() { return &streamModel_; }
    QObject* settings() { return settings_; }
    quint32 focusedStream() const { return focusedStream_; }
    void setFocusedStream(quint32 id);
    QVariantMap ownStreamStats() const;
    bool micTest() const { return micTest_; }
    void setMicTest(bool on);
    bool loopbackSupported() const;
    bool noiseSuppressionAvailable() const;
    bool globalPttSupported() const;
    bool pttActive() const { return pttActive_; }
    QString appVersion() const { return QStringLiteral(SONA_VERSION_STRING); }

    Settings* settingsObject() { return settings_; }
    ControlClient* controlClient() { return control_; }

    QString currentDm() const { return currentDm_; }
    QVariantList dmConversations() const;
    QVariantMap dmPeerInfo() const;
    QVariantList roomMembers() const;
    QString myAvatar() const;
    QString myBanner() const;
    int recentImagesRevision() const { return recentImagesRevision_; }
    // Last 5 avatar / banner pictures used (kept on this computer): [{rev, url, current}]
    Q_INVOKABLE QVariantList recentProfileImages(int kind);
    Q_INVOKABLE void useRecentProfileImage(int kind, const QString& rev);
    Q_INVOKABLE void forgetRecentProfileImage(int kind, const QString& rev);
    int imagesRevision() const { return imagesRevision_; }
    QObject* transfers();
    QObject* activities();
    ActivityManager* activityManager() const { return activities_; }
    void retranslate();   // language changed (LanguageManager::changed)
    bool historyHasMore() const { return historyHasMore_.value(viewKey(), false); }
    bool historyLoading() const { return historyLoading_; }
    bool echoCancelAvailable() const;
    bool maximized() const { return maximized_; }
    bool quitting() const { return quitting_; }
    bool trayAvailable() const;
    bool shortcutsSupported() const;
    Q_INVOKABLE void setStartMenuShortcut(bool on);
    Q_INVOKABLE void createDesktopShortcut();
    Q_INVOKABLE void setAutostart(bool on);
    int dmUnreadTotal() const;
    int zero() const { return 0; }
    bool windowMoving_ = false;
    int thumbsRevision() const { return thumbsRev_; }
    int thumbsRev_ = 0;
    QString typingText() const { return typingText_; }
    QStringList typingNames() const { return typers_.value(typingKeyCurrent()).keys(); }
    QString typingText_;
    QHash<QString, QHash<QString, qint64>> typers_;   // conversation -> name -> expiry time
    qint64 lastTypingSentMs_ = 0;
    void onTyping(quint32 channelId, const QString& dmPeer, quint32 userId, const QString& name);
    void clearTyper(const QString& key, const QString& name);
    void updateTyping();
    QString typingTextNow() const;
    QString typingKeyCurrent() const;
    void applySoundSettings();
    void onServerInfo(const QString& name, const QString& icon);
    std::shared_ptr<std::atomic<bool>> thumbsBusy_ = std::make_shared<std::atomic<bool>>(false);
    class QNetworkAccessManager* nam_ = nullptr;
    bool lastUdpOk_ = false;
    bool micMissing_ = false;   // the "selected microphone missing" notice was shown

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override;

signals:
    void connectionStateChanged();
    void statusTextChanged();
    void lastErrorChanged();
    void currentChannelChanged();
    void currentChannelInfoChanged();
    void voiceChannelInfoChanged();
    void voiceChannelChanged();
    void selfStateChanged();
    void streamingChanged();
    void speakingChanged();
    void pingChanged();
    void windowMovingChanged();
    void thumbsChanged();
    void typingChanged();
    void serverInfoChanged();
    void nameRequiredChanged();
    void trustProblemChanged();
    void remoteAttachmentReady(const QString& path);
    void remoteAttachmentFailed(const QString& url, const QString& reason);
    void inputLevelChanged();
    void usersChanged();
    // The user asked to watch a stream (new or already watched): the view shows the stage.
    void watchRequested();
    void focusedStreamChanged();
    void statsTick();
    void micTestChanged();
    void pttActiveChanged();
    void toast(const QString& message, bool isError);
    void chatLimitChanged();
    void restoreDraft(const QString& text);   // a send the server refused: put the text back into an empty composer
    void connectionFileOpened(const QVariantMap& draft);
    void dmChanged();
    void imagesChanged();
    void soundsChanged();
    void readsChanged();
    void recentImagesChanged();
    void historyStateChanged();
    void maximizedChanged();
    void quittingChanged();
    void historyPrepended(int count);
    void chatMessageArrived(quint32 channelId, const QString& author, bool mentionsMe);
    void firstUnreadChanged();

private:
    // ControlClient events
    void onAuthenticated(quint32 userId, quint64 token, quint16 udpPort, const QString& serverName);
    void onAuthFailed(const QString& reason, bool rejected);
    void onNameRequired();
    void onTrustProblem(const QString& kind);
    void onDisconnected(const QString& reason, bool wasAuthenticated);
    void onServerState(const std::vector<proto::Channel>& chs, const std::vector<proto::User>& users);
    void onUserJoined(const proto::User& u);
    void onUserLeft(quint32 id);
    void onUserUpdated(const proto::User& u);
    void onChatMessage(const proto::ChatEntry& e);
    void onChatHistory(quint32 channelId, quint64 beforeId, bool hasMore, const std::vector<proto::ChatEntry>& entries);
    void onDmHistory(const QString& peer, quint64 beforeId, bool hasMore, const std::vector<proto::ChatEntry>& entries);
    void onDmCleared(const QString& peer);
    void onDmList(const std::vector<proto::DmPeer>& peers);
    void onProfileImage(const QString& name, quint8 kind, const QString& desc, const QByteArray& bytes);
    void onStreamQuality(quint32 userId, int kbps, int fps, bool degraded);
    void onFileRemoved(quint64 fileId);
    void onMessageDeleted(quint32 channelId, const QString& dmPeer, quint64 messageId, const QString& byName);
    void queueImagesChanged();   // imagesChanged coalesced (once, on the next event turn)
    // notify=false: the caller (profileUrl, QML binding) uses the result in the same evaluation; emitting imagesChanged
    // would loop eviction -> reload -> notify when the visible avatar set exceeds the cache capacity
    void ensureProfileImage(const QString& name, int kind, const QString& desc, bool notify = true);
    void ensureUserImages(const proto::User& u);
    QString viewKey() const;
    void notifyUser(const QString& title, const QString& text);
    bool windowActive() const;
    void adaptStreams();
    void onStreamStarted(quint32 userId, int w, int h, int fps, bool audio);
    void onStreamStopped(quint32 userId);

    void setState(ConnectionState s);
    void setStatus(const QString& s);
    void setError(const QString& e);
    void teardownSession();
    void scheduleReconnect();
    void refreshChannelUsers();
    void applyAudioSettings();
    void sendSelfState();
    void onTick();
    void onSlowTick();
    void dropWatch(quint32 userId, bool notifyServer);
    void cue(int cue);
    ChatItem toChatItem(const proto::ChatEntry& e) const;
    QVariantMap userToMap(const proto::User& u) const;

    Settings* settings_;
    ControlClient* control_;
    std::shared_ptr<MediaTransport> transport_;
    std::unique_ptr<AudioEngine> audio_;
    std::unique_ptr<SoundLibrary> sounds_;
    int soundsRevision_ = 0;
    // read: conversation key ("c:<room>" | "d:<person lowercase>") -> name -> last message read
    QHash<QString, QHash<QString, quint64>> reads_;
    QHash<QString, quint64> seenSent_;
    int readRevision_ = 0;
    QTimer* readRefresh_ = nullptr;
    QTimer* seenTimer_ = nullptr;
    quint64 seenPending_ = 0;
    QString seenPendingKey_;
    QString currentConvKey() const;
    void refreshReadMarkers();
    void flushSeen();
    static QString soundKey(const QString& slot);
    std::unique_ptr<StreamSender> sender_;

    ChannelModel channelModel_;
    KeyedListModel idleUserModel_{QStringLiteral("userId"), this};
    // Unread divider: read position on entering the conversation (0 = no divider) and the computed first unread id
    quint64 unreadMark_ = 0;
    quint64 firstUnreadId_ = 0;
    void captureUnreadMark(bool hadUnread);
    void updateFirstUnread();
    qreal firstUnreadIdReal() const { return qreal(firstUnreadId_); }
    QTimer midnight_;   // refresh chat date labels at midnight (H6)
    QString lastSentText_;          // last chat text handed to the server (restored if the server refuses it)
    QElapsedTimer lastSent_;
    mutable QSet<QString> dmOnlinePeers_;   // online DM peers as last shown by dmConversations()   // lower-case DM peers seen online at the last usersChanged (see dmChanged emit)
    QTimer* idleUserRefresh_ = nullptr;   // coalesces usersChanged of one event turn into one update
    ChatModel chatModel_;
    StreamModel streamModel_;

    // oturum durumu
    ConnectionState state_ = Disconnected;
    QString statusText_, lastError_, serverName_, serverAddress_, serverIcon_;
    quint32 myId_ = 0;
    QString myName_;
    quint32 currentChannel_ = 0;
    quint32 voiceChannel_ = 0;
    bool voiceMedia_ = false;   // P-01: platform::beginMediaActivity (voice channel) in effect
    quint32 rejoinVoice_ = 0;
    bool muted_ = false;
    bool deafened_ = false;
    bool streaming_ = false;
    bool selfSpeaking_ = false;
    bool micTest_ = false;
    bool pttActive_ = false;
    bool pttUiPressed_ = false;
    int pttKey_ = 0;      // cache of settings (the event filter reads it on every event)
    int voiceMode_ = 0;
    int pingMs_ = -1;
    bool noAutoConnect_ = false;
    ShareHighlight* shareHighlight_ = nullptr;
    int lossPct_ = -1;
    qreal inputLevel_ = 0, inputLevelDb_ = -100;
    QVariantList speaking_;
    quint32 focusedStream_ = 0;

    std::map<quint32, proto::User> users_;
    // name (case insensitive) -> avatar index for avatarFor; invalidated by usersChanged.
    // Every chat line calls it on every user update: O(1) instead of a linear scan.
    mutable QHash<QString, QString> avatarIndex_;
    mutable bool avatarIndexDirty_ = true;
    std::map<quint32, proto::Channel> channels_;
    QHash<quint32, QVector<ChatItem>> history_;
    QHash<quint32, bool> historyRequested_;

    // watched streams: sole owner ReceiverSet (unique_ptr; no QObject parent). Writer = main thread; the network thread
    // reads only with withLocked/forEachLocked. Rules and lock order: video/ReceiverSet.h
    ReceiverSet<StreamReceiver> receivers_;
    QVector<quint32> rewatch_;

    // connection details (kept in memory to reconnect)
    QString host_;
    quint16 port_ = proto::kDefaultPort;
    QString username_, password_;
    sona::net::ServerTrust trust_;
    bool remember_ = false, autoConnect_ = false;
    bool autoConnecting_ = false;
    bool userDisconnect_ = false;
    bool nameRequired_ = false;
    QString trustProblem_;
    int reconnectAttempt_ = 0;
    QTimer reconnectTimer_;

    QTimer tick_;      // 50 ms: level, speakers
    QTimer slowTick_;  // 1 s: ping, statistics
    // Runtime management: Adaptive + Self-Healing + Resource orchestration is in runtime::Coordinator
    // (no Qt, no thread/timer); runs at 1 Hz from onSlowTick. Input collection/action application is in the RtHost adapter.
    // adaptStreams/adaptTick is still the only parameter applier; the coordinator does not touch media quality parameters.
    class RtHost;
    runtime::Coordinator rt_;
    std::unique_ptr<RtHost> rtHost_;
    void bumpAdaptGen() { ++adaptGen_; }
#ifdef TELSIZ_FAULT_INJECTION
    void applyFaultInjection(uint64_t nowNs);
#endif
    uint32_t audioEpoch_ = 0;          // increases when the user changes an audio device/setting (budget renewal)
#ifdef TELSIZ_FAULT_INJECTION
    struct FaultInjection {            // tests only: TELSIZ_FAULT (comma separated)
        int udpDropAfterS = -1, encErr = 0, decStallAfterS = -1, audioStallAfterS = -1, audioOpenFail = 0;
        uint64_t udpAt = 0, encAt = 0, decAt = 0, audioAt = 0;
        uint32_t encGen = 0;
        bool any = false;
        bool udpDone = false, decDone = false, audioDone = false;
    } fault_;
#endif
    bool pingDirty_ = false;           // on leaving E3 the next slow tick publishes ping/loss unconditionally
    bool uiQuiet_ = false;            // E3 applied: level/speaker/ping/statistics signals are suppressed while hidden
    uint32_t adaptGen_ = 1;            // stream/connection session generation
    bool degradeToastShown_ = false;
    PerfMonitor* perf_ = nullptr;   // Performance Monitor (observation; does NOT change media parameters)
    quint64 reconnectsTotal_ = 0;   // reconnect attempt during the session
    std::vector<CaptureSource> lastSources_;

    // v2 durumu
    struct DmConv { QString name; quint64 lastTs = 0; int unread = 0; QString avatar, banner; };
    QString currentDm_;
    QHash<QString, QVector<ChatItem>> dmHistory_;
    QHash<QString, bool> dmRequested_;
    QMap<QString, DmConv> dmConvs_;
    QHash<QString, bool> historyHasMore_;
    bool historyLoading_ = false;
    std::shared_ptr<ProfileImageStore> imageStore_;
    QSet<QString> pendingImages_;
    int imagesRevision_ = 0;
    bool imagesNotifyQueued_ = false;
    int recentImagesRevision_ = 0;
    void rememberRecentImage(int kind, const QString& rev, const QByteArray& bytes);
    bool uploadProfileImageBytes(int kind, const QByteArray& bytes, const QImage& img, bool serverIcon);
    FileTransferManager* transfers_ = nullptr;
    ActivityManager* activities_ = nullptr;
    TrayController* tray_ = nullptr;
    bool maximized_ = false;
    QRect normalGeometry_;
    bool quitting_ = false;
    int adaptCounter_ = 0;
    bool lastDegraded_ = false;
    bool lastInsufficient_ = false;

public:
    std::shared_ptr<ProfileImageStore> imageStore() const { return imageStore_; }
};
