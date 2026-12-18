#pragma once
// =============================================================================
//  Sona Server (protocol v5)
//   - TCP control: sessions, rooms, chat, private messages, profiles, stream signalling
//   - TCP file:    separate connection; resumable upload/download, quota
//   - UDP:         SFU forwarding (voice -> room, video -> subscribers)
//   Single-threaded Asio event loop: no locks, no races.
// =============================================================================

#include <asio.hpp>

#include <cstring>

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <fstream>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <atomic>
#include <thread>

#include "Admin.h"
#include "Config.h"
#include "Protocol.h"
#include "Storage.h"
#include "Activities.h"
#include "PluginPackage.h"
#include "Tls.h"
#include "MediaCrypto.h"

using Clock = std::chrono::steady_clock;
using Frame = std::shared_ptr<const std::vector<uint8_t>>;

// Ring cache of the last video packets per streamer: when a viewer sends a NACK the lost pieces are resent
// by the server without going to the streamer (delay = server<->viewer RTT, no key frame needed).
struct RtxCache {
    // ≈4.8 MB / streamer. Covered time = slots / packet rate: 8 Mbps ≈ 4.7 s, 50 Mbps (client ceiling,
    // ≈5300 pkt/s) ≈ 0.77 s. 2048 slots held only ≈0.39 s at 50 Mbps: with 300 ms RTT the 2nd NACK round
    // (≈0.53 s after the first send) asked for packets already evicted (measured with test_video_recovery rtx_yuva).
    static constexpr size_t kSlots = 4096;
    struct Slot {
        uint64_t key = ~0ull;
        uint16_t len = 0;
        uint8_t data[proto::kMaxUdpPacket];
    };
    std::vector<Slot> slots = std::vector<Slot>(kSlots);
    std::unordered_map<uint64_t, uint32_t> index;
    size_t next = 0;

    static uint64_t keyOf(uint32_t frameId, uint16_t idx) { return (uint64_t(frameId) << 16) | idx; }
    void put(uint32_t frameId, uint16_t idx, const uint8_t* p, size_t n) {
        if (n > proto::kMaxUdpPacket) return;
        Slot& s = slots[next];
        if (s.key != ~0ull) index.erase(s.key);
        s.key = keyOf(frameId, idx);
        s.len = uint16_t(n);
        std::memcpy(s.data, p, n);
        // so the receiver can tell a retransmission
        s.data[proto::kUdpHeaderSize + 8] |= proto::VideoRetransmit;
        index[s.key] = uint32_t(next);
        next = (next + 1) % kSlots;
    }
    const Slot* get(uint32_t frameId, uint16_t idx) const {
        auto it = index.find(keyOf(frameId, idx));
        return it == index.end() ? nullptr : &slots[it->second];
    }
};

class Server;

class Session : public std::enable_shared_from_this<Session> {
public:
    enum class State { AwaitHello, AwaitAuth, Ready, Closed };

    Session(Server& srv, asio::ip::tcp::socket sock, asio::ssl::context& tls);
    void start();   // peeks at the first byte and does the TLS handshake; reading starts only afterwards
    void send(Frame f);
    void send(proto::Msg type, const std::vector<uint8_t>& payload = {});
    void close(const std::string& reason);
    void closeAfterFlush() { closeAfterWrite_ = true; if (!writing_) close("işlem tamam"); }
    size_t pendingOut() const { return outBytes_; }

    State state = State::AwaitHello;
    proto::User user;
    std::string lname;                           // lower-case name (persistent identity)
    std::string ip;
    std::string ipKey;   // rate/ban limiter key (/64 for IPv6); the log shows the full address, ip
    uint8_t nonce[proto::kNonceSize]{};
    // v5 media protection (authenticated main connection only)
    uint32_t connId = 0;
    uint8_t fileToken[32]{};
    std::unique_ptr<sona::media::Sealer> sealer, nextSealer;      // server -> client
    std::unique_ptr<sona::media::Opener> opener, prevOpener;      // client -> server
    std::unique_ptr<sona::media::Opener> nextOpener;
    uint8_t epoch = 0;
    Clock::time_point keyedAt{}, prevUntil{}, lastRebind{};
    bool udpBound = false;
    asio::ip::udp::endpoint udpEndpoint;
    std::unordered_set<uint32_t> subscribers;   // viewers of this user's stream
    std::unique_ptr<RtxCache> rtx;               // video packet cache while streaming
    double nackTokens = 1500;                    // retransmission rate limit (packets)
    Clock::time_point nackRefill;
    double udpTokens = 500;                      // video + NACK packet rate limit (packets/s)
    Clock::time_point udpRefill;
    double audioTokens = 300;                    // voice + stream audio: separate bucket (a video flood must not choke audio)
    Clock::time_point audioRefill;
    double ctrlTokens = 50;                      // control plane message limit (messages/s)
    Clock::time_point ctrlRefill;
    double histTokens = 8;                       // history/delete requests that need a file scan (requests/s, burst 8)
    Clock::time_point histRefill;
    Clock::time_point created, lastRecv, lastKeyForward;
    double chatTokens = 8;                       // chat rate limit (token bucket)
    Clock::time_point chatRefill;
    double chatByteTokens = 1024.0 * 1024.0;     // chat BYTE budget per session (it. 24.9; long messages cost their size)
    Clock::time_point chatByteRefill;
    bool longChat = false;                       // the client announced kCapLongChat (ClientCaps): it may get *Long messages
    Clock::time_point lastTyping;
    Clock::time_point actWindow;                 // activity message rate limit (one second window)
    int actCount = 0;
    Clock::time_point actListAt{};               // ActivityList: at most once a second per session
    // administrator session: belongs to THIS connection only (lost on disconnect/reconnect); kept on the server,
    // a client's claim of being an administrator is never used
    std::string adminName, adminRole;
    uint64_t adminEpoch = 0;
    Clock::time_point adminSince{};
    double adminTokens = 30;
    Clock::time_point adminRefill{};
    bool serverMuted = false;                    // administrator mute (for the session)

    // file connection
    bool fileConn = false;
    uint32_t fileOwner = 0;
    struct Download {
        uint64_t fileId;
        uint64_t offset;
        uint64_t size;
        std::string path;
        std::shared_ptr<std::ifstream> in;   // kept open so the file is not reopened for every chunk
    };
    std::deque<Download> downloads;

private:
    void handshake();
    void rejectPlaintext();
    void drainAndClose(size_t drained);
    void readHeader();
    void readBody();
    void doWrite();

    Server& srv_;
    asio::ssl::stream<asio::ip::tcp::socket> stream_;
    uint8_t peek_[2]{};
    std::vector<uint8_t> wbuf_;   // small frames are merged into one TLS write
    uint8_t hdr_[6]{};
    std::vector<uint8_t> body_;
    uint16_t type_ = 0;
    std::deque<Frame> outq_;
    size_t outBytes_ = 0;
    bool writing_ = false;
    bool closeAfterWrite_ = false;
};

class Server {
public:
    Server(asio::io_context& io, Config cfg);
    ~Server() { stopConversions(); if (adminWorker_.joinable()) adminWorker_.join(); }
    bool start(std::string& err);
    // diagnostics (--convert-test): converts the given presentation once with the configured isolation/limits and prints the result.
    // Called only on a Server with a temporary data directory (main.cpp). Returns 0 on success.
    int convertSelfTest(const std::string& path);
    // Re-reads the TLS certificate/key files (SIGHUP). On failure the old identity stays in use.
    void reloadTlsFromSignal();

    // Session callbacks
    void onMessage(const std::shared_ptr<Session>& s, proto::Msg type, const std::vector<uint8_t>& body);
    void onClosed(const std::shared_ptr<Session>& s, const std::string& reason);
    void onWritable(Session& s);
    void stopConversions();
    void flush();   // at shutdown (Server.cpp)
    const Config& config() const { return cfg_; }

private:
    struct Upload {
        std::string ownerL, ownerName, fileName, dmTo, caption, path;
        uint64_t size = 0, received = 0;
        uint32_t channelId = 0;
        Clock::time_point last;
        // dmTo == "#etkinlik": file uploaded to the activity session (not posted to chat, deleted when it ends)
        std::shared_ptr<std::ofstream> out;   // open write handle (closed when idle)
    };

    void accept();
    void receiveUdp();
    void drainUdp();
    void handleUdp(uint8_t* p, size_t n, const asio::ip::udp::endpoint& from);
    void handleNack(Session& viewer, const uint8_t* body, size_t n);
    void flushUdp();
    void housekeeping();
    bool reloadTls(const char* why);
    void pollTlsFiles(Clock::time_point now);
    void loopProbeTick();   // network loop delay probe (SONA_LOOP_PROBE=1 only)

    void handleHello(const std::shared_ptr<Session>& s, proto::Reader& r);
    void handleFileHello(const std::shared_ptr<Session>& s, proto::Reader& r);
    void handleAuth(const std::shared_ptr<Session>& s, proto::Reader& r);
    void handleReady(const std::shared_ptr<Session>& s, proto::Msg type, proto::Reader& r);
    void handleFile(const std::shared_ptr<Session>& s, proto::Msg type, proto::Reader& r);
    void authFail(const std::shared_ptr<Session>& s, const std::string& reason, uint8_t failCode = 0);
    void noteFailure(const std::string& ip);
    void sendError(Session& s, const std::string& m);

    void broadcast(proto::Msg type, const std::vector<uint8_t>& payload, uint32_t exceptId = 0);
    void broadcastUser(proto::Msg type, const Session& s);
    void stopStream(Session& s);
    void forwardKeyRequest(Session& streamer);
    // inner: plain inner packet; sealed with the receiver's key and queued
    void sendUdp(Session& to, const uint8_t* inner, size_t n);
    bool issueMediaKeys(Session& s);   // first key or renewal
    // Verifies the outer packet; on success gives the sending session and the opened inner packet
    Session* openUdp(const uint8_t* wire, size_t n, const asio::ip::udp::endpoint& from, uint8_t* inner, size_t& innerLen);
    std::vector<uint8_t> serverStatePayload() const;
    Session* findUser(uint32_t id);
    Session* findUserByName(const std::string& lname);
    void deleteMessage(Session& s, uint32_t ch, const std::string& peerL, uint64_t mid);
    bool historyAllowed(Session& s);   // paging/search scans the whole file with the file back end; per session limit
    std::string serverDisplayName() const;
    std::vector<uint8_t> serverInfoPayload() const;

    // messages
    // Returns false if the disk write fails: the caller tells the client.
    bool postMessage(proto::ChatEntry e, const std::string& dmPeerL);
    proto::ChatEntry decorate(proto::ChatEntry e) const;
    // longFmt: ChatEntryLong (u32 text length, for clients with kCapLongChat); else the legacy entry (text shortened if > 4000 bytes)
    void writeEntries(proto::Writer& w, const std::vector<proto::ChatEntry>& list, bool longFmt = false) const;
    // Sends one stored message to the sessions: ChatMessageLong to long-capable clients for a long text, else the legacy frame.
    void sendChat(const std::vector<std::shared_ptr<Session>>& targets, const proto::ChatEntry& e);
    void handleChatText(Session& s, proto::Msg type, proto::Reader& r);

    // profiller / dosyalar
    void saveProfiles() { storage_.saveProfiles(profiles_); }

    // ---- read marks
    uint64_t dmClearedThrough(const std::string& meL, const std::string& peerL) const;
    static std::string convKey(uint32_t ch, const std::string& aL, const std::string& bL);
    void sendReadState(Session& s, uint32_t ch, const std::string& peerL);
    std::string displayName(const std::string& lname) const;

    // ---- activities (one activity at a time on the server)
    struct ActivitySession {
        bool active = false;
        std::string id, name, icon, version, entry;
        std::string starterL, hostL;
        std::vector<std::string> participants;       // lower-case names, in join order
        std::map<std::string, std::string> state;     // ortak durum (anahtar -> JSON metni)
        size_t stateBytes = 0;
        uint64_t startedMs = 0;
        int maxPlayers = 16;
        bool persistDirty = false;                    // "kalici/" keys changed, must be written to disk
    };
    static bool isPersistKey(const std::string& k) { return k.rfind("kalici/", 0) == 0; }
    std::string activityDataPath(const std::string& id) const { return cfg_.dataDir + "/activity-data/" + id + ".tsv"; }
    void loadActivityPersist();
    void saveActivityPersist();
    std::string activityDataBody() const;
    bool writeActivityData(const std::string& id, const std::string& body);
    void retryPendingActivityData();
    // Persistent data that could not be written at session end (id -> file content): retried, not lost when the session is reset
    std::map<std::string, std::string> pendingPersist_;

    // ---- activity files: belong to the activity session and leave the server when it ends (or on delete)
    struct ActBlob { std::string path, name; uint64_t size = 0; };
    struct ActDoc {
        uint64_t id = 0;
        std::string name, uploaderL, uploader, kind, status, error;   // status: donusturuluyor | hazir | hata
        uint64_t size = 0;
        std::vector<uint64_t> pages;                                   // downloadable chunk ids
        int width = 0, height = 0;
        std::string dir;
    };
    struct ConvertJob { uint64_t docId = 0; std::string dir, src, ext; };
    struct ConvertResult { bool ok = false; std::string error; std::vector<std::string> pages; };
    std::map<uint64_t, ActBlob> actBlobs_;
    std::map<uint64_t, ActDoc> actDocs_;
    uint64_t actSession_ = 1;                 // which session a conversion result belongs to (dropped if the session changed)
    std::deque<ConvertJob> convertQueue_;
    bool converting_ = false;
    std::thread convertThread_;
    std::atomic<int> convertPid_{0};
    std::atomic<bool> stopping_{false};
    std::string actFilesDir() const { return cfg_.dataDir + "/activity-files"; }
    uint64_t finalizeActivityUpload(Upload& up);
    void actPublishDoc(const ActDoc& d);
    void actDeleteDoc(uint64_t id);
    void actClearFiles();
    void actStartConvert();
    void actConverted(const ConvertJob& job, uint64_t session, ConvertResult res);
    ConvertResult runConversion(const ConvertJob& job);   // on a separate thread: does not touch member state

    // ---- plugin package upload/install (ServerAdmin.inl). Single slot: the uploaded ZIP is verified and extracted to a
    // temporary folder on a worker thread (no ZIP/hashing on the event loop); after the owner confirms the summary it is
    // installed atomically by a rename on the same file system, switched OFF.
    struct PluginStage {
        int state = 0;                         // 0 none, 1 verifying, 2 ready (awaiting approval), 3 error
        uint64_t token = 0;
        std::string error, archive, dir, uploader, fileName;
        plugin::Summary sum;
    };
    PluginStage plugin_;
    uint64_t pluginToken_ = 0;
    std::thread pluginThread_;
    uint64_t finalizePluginUpload(Upload& up);
    void pluginValidated(uint64_t token, plugin::Result res);
    void pluginDiscard();
    std::string pluginStagingDir() const { return activities_.dir() + "/.staging"; }
    std::string pluginInfoPath(const std::string& id) const { return activities_.dir() + "/.state/" + id + ".info"; }
    std::map<std::string, std::string> pluginInfo(const std::string& id) const;
    bool activityTrusted(const std::string& id) const;
    admin::Reply pluginSetAllowed(Session& s, const std::string& id, bool on);
    // Isolated child process. Returns: exit code (≥0), -1 signal, -2 timeout, -3 could not start, -4 cancelled,
    // -5 memory budget exceeded. d: diagnostics (administrator log only; not sent to clients).
    struct ProcDiag {
        int pid = 0, exitCode = -1, signal = 0, landlockAbi = 0;
        bool landlock = false, seccomp = false, timedOut = false, memExceeded = false;
        uint64_t peakRssMb = 0, peakVmMb = 0, durationMs = 0, asMb = 0, rssBudgetMb = 0;
        std::string err, head, tail;   // stdout/stderr: bounded head and tail, control characters removed
        // A shell wrapper (the soffice script) turns a signal death of soffice.bin into exit code 128+signal
        int effectiveSignal() const { return signal ? signal : (exitCode > 128 && exitCode < 128 + 65) ? exitCode - 128 : 0; }
        std::string summary() const;
    };
    int runProcess(const std::vector<std::string>& argv, const std::string& dir, uint64_t asMb, uint64_t rssMb, ProcDiag& d);
    uint64_t convertMemBudgetMb() const;   // convert_mem_mb or automatic (half of the physical RAM, 768..4096 MiB)
    std::atomic<bool> convertCancel_{false};
    void setServerKey(const std::string& key, const std::string& value);
    void handleActivity(Session& s, proto::Msg type, proto::Reader& r);
    std::vector<uint8_t> activityStatusPayload() const;
    void broadcastActivityStatus();
    void sendToParticipants(proto::Msg type, const std::vector<uint8_t>& payload, const std::string& onlyL = {});
    void activityRemove(const std::string& lname);   // left / disconnected
    void endActivity(const std::string& why);
    bool isParticipant(const std::string& lname) const;
    void applyProfile(Session& s);
    uint64_t finalizeUpload(const std::string& key, Upload& up);
    void enforceQuota(uint64_t keepId);
    void loadPendingUploads();
    void writeUploadMeta(const Upload& up) const;

    asio::io_context& io_;
    Config cfg_;
    Storage storage_;
    std::unique_ptr<asio::ssl::context> tls_;   // before sessions_: outlives the sessions
    // Certificate renewal: a new context is built when the file stamp (mtime/size/inode) changes or on SIGHUP;
    // open sessions keep a reference to the old SSL_CTX and are not cut.
    std::array<int64_t, 6> tlsStamp_{};
    Clock::time_point tlsNextPoll_{};
    std::string tlsFp_, tlsLastFail_;
    Clock::time_point tlsFailLogged_{};
    asio::ip::tcp::acceptor acceptor_;
    asio::ip::udp::socket udp_;
    asio::steady_timer timer_;
    std::vector<uint8_t> udpBuf_;
    asio::ip::udp::endpoint udpFrom_;

    std::set<std::shared_ptr<Session>> sessions_;
    std::unordered_map<uint32_t, std::shared_ptr<Session>> users_;
    std::unordered_map<uint32_t, uint32_t> connMap_;   // connId -> userId
    double badOpenTokens_ = 200;                       // bucket for failed opening from unbound addresses
    Clock::time_point badOpenRefill_{};
    // retransmission (RTX) buckets: per viewer (Session::nackTokens) + server wide
    static constexpr double kNackViewerRate = 1500, kNackViewerBurst = 1500;
    static constexpr double kNackGlobalRate = 12000, kNackGlobalBurst = 12000;
    double rtxGlobalTokens_ = kNackGlobalBurst;
    Clock::time_point rtxGlobalRefill_ = Clock::now();
    uint64_t rtxGlobalLimited_ = 0;                    // retransmissions refused because of the server-wide RTX budget
    uint64_t udpRejected_ = 0;                        // unverified / replayed packets
    std::map<uint32_t, proto::Channel> channels_;
    std::map<uint32_t, std::deque<proto::ChatEntry>> history_;
    std::set<uint32_t> historyTrimmed_;   // rooms whose in-memory history was cut by the byte budget (older messages exist on disk)
    double chatGlobalBytes_ = 4.0 * 1024 * 1024;   // server-wide budget for LONG messages (> 4000 bytes), refilled continuously
    Clock::time_point chatGlobalRefill_ = Clock::now();
    std::map<std::string, std::pair<std::string, Profile>> profiles_;  // lname -> (name, profile)
    // Profile picture reply frame cache: repeated requests for a picture neither re-read the file nor
    // copy it; copies in the queues of clients that do not read point at one shared frame (16 MB queue
    // limit and disconnect behaviour unchanged). Key: lname + kind; refreshed when the shown name or descriptor changes.
    // weak: the frame is reused while it lives in any send queue (no extra memory); strong: hot cache within the
    // budget (32 MB).
    struct ImgFrame { std::string name, desc; Frame strong; std::weak_ptr<const std::vector<uint8_t>> weak; };
    std::unordered_map<std::string, ImgFrame> imgFrames_;
    size_t imgFrameBytes_ = 0;
    std::map<uint64_t, StoredFile> files_;
    uint64_t filesTotal_ = 0;
    std::map<std::string, Upload> uploads_;   // ownerL|uploadKey
    uint32_t nextUserId_ = 1;
    std::map<std::string, Account> accounts_;   // lname -> persistent account
    Storage::ReadMap reads_;
    bool readsDirty_ = false;
    Clock::time_point readsSaved_;
    ActivityRegistry activities_;
    // activities_allow: "*" = all; otherwise only the listed ones (catalog, start and package download)
    bool activityAllowed(const std::string& id) const {
        for (const auto& a : cfg_.activitiesAllow)
            if (a == "*" || a == id) return true;
        return false;
    }
    ActivitySession act_;

    // ---- administration panel (ServerAdmin.inl)
    struct Ban { std::string lname, name, deviceHash, by, reason; uint64_t untilMs = 0, createdMs = 0; };   // untilMs 0 = permanent
    admin::AdminStore adminStore_;
    admin::AuditLog audit_;
    admin::LoginLimiter adminLimiter_;
    std::map<std::string, Ban> bans_;
    std::thread adminWorker_;                       // password hashing (scrypt) must not block the network loop: one worker thread
    std::atomic<bool> adminBusy_{false};
    Clock::time_point startedAt_ = Clock::now();
    Clock::time_point adminSweepAt_{};
    double cpuPrevTicks_ = 0;
    Clock::time_point cpuPrevAt_{};
    uint64_t cpuPrevUdpIn_ = 0, cpuPrevUdpOut_ = 0;
    void adminInit();
    void adminLoginMsg(const std::shared_ptr<Session>& s, proto::Reader& r);
    void adminLogout(Session& s, const char* why, bool notify = true);
    void adminRequestMsg(Session& s, proto::Reader& r);
    void adminSendState(Session& s, const std::string& note = {});
    void adminSweep(Clock::time_point now);
    bool adminStillValid(Session& s);
    admin::Reply adminDispatch(Session& s, const std::string& op, const admin::Args& a);
    admin::Reply adminOverview();
    admin::Reply adminSettingsGet();
    admin::Reply adminSettingsSet(Session& s, const admin::Args& a);
    void loadBans();
    bool saveBans();
    const Ban* activeBan(const std::string& lname, const std::string& devHash);
    bool adminDeleteChannelMessage(Session& s, uint32_t ch, uint64_t mid, std::string& err);
    uint32_t nextAccountId_ = 1;
    uint64_t ckptSeen_ = 0;   // last logged checkpoint count
    uint32_t accountIdOf(const std::string& lname) const {
        auto it = accounts_.find(lname);
        return it == accounts_.end() ? 0 : it->second.id;
    }
    uint32_t nextChannelId_ = 1;
    uint64_t nextMessageId_ = 1;
    uint64_t nextFileId_ = 1;

    struct Failures { int count = 0; Clock::time_point first, bannedUntil; };
    std::unordered_map<std::string, Failures> failures_;

    // (A fixed-seed RNG is not used for the authentication nonce or the UDP token.)
    uint64_t udpIn_ = 0, udpOut_ = 0, lastUdpIn_ = 0, lastUdpOut_ = 0;
    uint64_t rtxSent_ = 0, udpDropped_ = 0, lastRtx_ = 0;
    uint64_t udpRateLimited_ = 0;             // dropped by the rate limiter (separate from OS drops)
    uint64_t udpPktIn_ = 0, udpPktOut_ = 0;   // packet counters (benchmark: cost per packet)
    // batched send queue (Linux: sendmmsg)
    struct OutPkt {
        asio::ip::udp::endpoint to;
        uint16_t len = 0;
        uint8_t data[proto::kMaxUdpPacket + 64];
    };
    std::vector<OutPkt> outQ_ = std::vector<OutPkt>(256);
    size_t outN_ = 0;
    std::vector<std::vector<uint8_t>> rxBufs_;
    Clock::time_point lastStats_, lastUploadSweep_;

    // Network loop delay probe: lateness of a 1 ms timer (µs). No cost when off.
    asio::steady_timer probeTimer_;
    bool probeOn_ = false;
    Clock::time_point probeExpect_;
    std::vector<uint32_t> probeLat_;
};

void logLine(const char* fmt, ...);
