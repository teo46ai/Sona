// =============================================================================
//  Telsiz - shared protocol definitions (client + server)
//  This file does NOT depend on Qt; the server uses it unchanged.
//
//  TCP control channel frame (little-endian):
//      [u32 len][u16 type][payload ...]      len = 2 + payload size
//
//  UDP media packet (little-endian):
//      [u8 magic=0xA7][u8 type][u16 reserved][u32 userId][body specific to type]
// =============================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace proto {

// ------------------------------------------------------------------ sabitler
constexpr uint16_t kProtocolVersion   = 5;             // TLS + protected UDP
constexpr uint16_t kLegacyProtocolVersion = 4;         // only the client's explicit "legacy server" mode
constexpr uint16_t kDefaultPort       = 7777;          // TCP and UDP on the same port
constexpr uint32_t kMaxTcpFrame       = 4u << 20;      // 4 MiB (profile picture, file chunk)
constexpr size_t   kMaxUdpPacket      = 1200;          // MTU-safe size
constexpr uint8_t  kUdpMagic          = 0xA7;
constexpr size_t   kUdpHeaderSize     = 8;
constexpr size_t   kVideoHeaderSize   = kUdpHeaderSize + 14;
constexpr size_t   kVideoMaxFragment  = kMaxUdpPacket - kVideoHeaderSize - 2;  // so that FEC packets also stay ≤1200 B
constexpr size_t   kAudioHeaderSize   = kUdpHeaderSize + 7;
constexpr int      kAudioSampleRate   = 48000;
constexpr int      kAudioFrameSamples = 960;           // 20 ms @ 48 kHz
constexpr size_t   kNonceSize         = 32;
constexpr size_t   kMaxChatLength     = 4000;          // LEGACY chat text limit (u16-string messages: ChatSend/DmSend, old servers)
// Long chat messages (it. 24.9): one logical message of up to 256 KiB of UTF-8 text, carried by the *Long messages with a
// u32 length (the u16 str() of the legacy messages cannot hold more than 65535 bytes). Only used after both sides announced
// the capability (ClientCaps / ServerCaps); an old peer never sees them.
constexpr size_t   kMaxChatBytes      = 256 * 1024;    // 262144 UTF-8 bytes per logical message
constexpr size_t   kHistoryTextBudget = 2u << 20;      // text bytes of one history response (the frame limit is 4 MiB)
constexpr uint32_t kCapLongChat       = 1u << 0;       // ClientCaps/ServerCaps flag
constexpr size_t   kMaxNameLength     = 32;
constexpr size_t   kMaxChannelName    = 64;            // bytes (may contain emoji)
constexpr size_t   kFileChunk         = 256 * 1024;    // file transfer chunk
constexpr size_t   kMaxProfileImage   = 1536 * 1024;   // avatar / arka plan resmi
constexpr int      kHistoryPage       = 100;           // history page size
constexpr size_t   kActivityChunk     = 128 * 1024;    // activity file chunk (on the control channel)
constexpr size_t   kActivityValueMax  = 60000;         // shared state value / event payload (bytes)

// --------------------------------------------------------- TCP message types
enum class Msg : uint16_t {
    // Client -> server
    Hello             = 1,   // u16 protoVersion, str clientName
    Auth              = 2,   // str username, bytes[32] proof, bytes[32] deviceId (v4: device identity, binds the name to this device)
    JoinChannel       = 3,   // u32 channelId   (join a voice channel)
    LeaveChannel      = 4,   // -               (leave the voice channel)
    ChatSend          = 5,   // u32 channelId, str text
    SetState          = 6,   // u8 flags (UserFlags: Muted|Deafened)
    StreamStart       = 7,   // u16 width, u16 height, u8 fps, u8 hasAudio
    StreamStop        = 8,   // -
    StreamSubscribe   = 9,   // u32 streamerId
    StreamUnsubscribe = 10,  // u32 streamerId
    KeyframeRequest   = 11,  // u32 streamerId  (the server forwards it to the streamer)
    Ping              = 12,  // u64 clientTimeMs
    RequestHistory    = 13,  // u32 channelId, u64 beforeMessageId (0 = newest)
    CreateChannel     = 14,  // str name [, u32 color, str icon]   (OPTIONAL trailing color/icon: the room is created with them in one step; an old server ignores the extra)
    DeleteChannel     = 15,  // u32 channelId
    DmSend            = 16,  // str toName, str text
    RequestDmHistory  = 17,  // str peerName, u64 beforeMessageId (0 = newest)
    RequestDmList     = 18,  // -
    SetProfile        = 19,  // u8 kind (ProfileKind), str descriptor ("" | "preset:N")
    SetProfileImage   = 20,  // u8 kind, u32 len, bytes (JPEG/PNG)
    RequestProfileImage = 21,// str userName, u8 kind
    StreamFeedback    = 22,  // u32 streamerId, u16 lossPermille, u32 rxKbps, u16 rawLossPermille, u16 queueDelayMs
    StreamQuality     = 23,  // u32 kbps, u8 fps, u8 degraded                  (streamer -> server)
    DeleteMessage     = 24,  // u32 channelId (0 for DM), str dmPeer, u64 messageId  (own messages only)
    Typing            = 25,  // u32 channelId (0 for DM), str dmPeer   (typing notice, ≤1 per 2 s)
    SetServerInfo     = 26,  // str name ("" = keep), u8 iconOp (0 keep, 1 preset, 2 image, 3 remove),
                             // str preset, bytes image   (everyone, if allow_channel_edit is on)
    UpdateChannel     = 27,  // u32 channelId, str name, u32 color (0 = default, else 0xFFRRGGBB), str icon
                             // icon: "" (default #), "preset:<key>", "emoji:<emoji>"   (allow_channel_edit)
    MarkRead          = 28,  // u32 channelId, str dmPeer ("" = room), u64 messageId  (window open + message seen on screen)
    // ---- activities (packages hosted by the server; one activity at a time per server)
    ActivityList      = 29,  // -
    ActivityStart     = 30,  // str activityId
    ActivityJoin      = 31,  // -
    ActivityLeave     = 32,  // -
    ActivityStop      = 33,  // -   (starter or host)
    ActivityManifestReq = 34, // str activityId
    ActivityFileReq   = 35,  // str activityId, str path, u32 offset   (in chunks; the client asks for the next one)
    ActivitySend      = 36,  // str type, str to ("" = everyone), str payload (JSON text)   — live event, not stored
    ActivitySet       = 37,  // str key, str value (JSON metni; "" = sil)                  — ortak durum, oturum boyunca
    ActivityDeleteFile = 38, // u64 fileId   (uploader, starter or host) — delete an activity file from the server
    AdminLogin        = 41,  // str adminName, str password   (TLS v5 only; administrator account independent of the server password)
    AdminLogout       = 42,  // -
    AdminRequest      = 43,  // u32 reqId, str op, u16 n, { str key, str value }*n   (every request is authorized again on the server)
    ClientCaps        = 44,  // u32 flags (kCapLongChat): sent once after AuthResult; an old server ignores it
    ChatSendLong      = 45,  // u32 channelId, u32 len, bytes text   (only to a server that announced kCapLongChat)
    DmSendLong        = 46,  // str toName, u32 len, bytes text
    ClearDm           = 40,  // str dmPeer   (clears only your OWN view and history of the DM up to now; the peer is not affected)
    ActivityClearPrefix = 39,// str prefix   (cannot start with "_") — delete all shared state keys with this prefix
    // Activity file upload uses the file connection: UploadBegin with dmTo = "#etkinlik", caption = "slides"
    // (convert to a presentation) or "". The server writes the result as JSON to the shared state key "_dosya/<id>"; pages
    // are downloaded with DownloadBegin (participants only). All activity files are deleted when the session ends.

    // Server -> client
    Challenge         = 100, // bytes[32] nonce, str serverName
    AuthResult        = 101, // u8 ok, str reason, u32 userId, u64 udpToken, u16 udpPort [, u8 failCode]
                             // failCode (only if ok=0 and appended): 1 = user name required (empty name sent,
                             // server password CORRECT); old readers ignore the trailing byte and show the plain error text
    ServerState       = 102, // u16 nCh, Channel*n, u16 nUser, User*n
    UserJoined        = 103, // User
    UserLeft          = 104, // u32 userId
    UserUpdate        = 105, // User
    ChatMessage       = 106, // ChatEntry
    ChatHistory       = 107, // u32 channelId, u64 beforeId, u8 hasMore, u16 n, ChatEntry*n
    StreamStarted     = 108, // u32 userId, u16 w, u16 h, u8 fps, u8 hasAudio
    StreamStopped     = 109, // u32 userId
    KeyframeNeeded    = 110, // -  (to the streamer: a viewer wants a key frame)
    Pong              = 111, // u64 clientTimeMs (echoed from Ping), u64 server time (ms, 2.10+)
    Error             = 112, // str message
    ChannelAdded      = 113, // Channel
    ChannelRemoved    = 114, // u32 channelId
    DmHistory         = 115, // str peerName, u64 beforeId, u8 hasMore, u16 n, ChatEntry*n
    DmList            = 116, // u16 n, { str name, u64 lastTs, str avatar, str banner }*n
    ProfileImage      = 117, // str userName, u8 kind, str descriptor, u32 len, bytes
    StreamFeedbackFwd = 118, // u32 viewerId, u16 lossPermille, u32 rxKbps, u16 rawLossPermille, u16 queueDelayMs
    StreamQualityInfo = 119, // u32 userId, u32 kbps, u8 fps, u8 degraded
    FileRemoved       = 120, // u64 fileId (kota nedeniyle silindi)
    MessageDeleted    = 121, // u32 channelId, str dmPeer (as seen by the receiver), u64 messageId, str byName
    TypingInfo        = 122, // u32 channelId, str dmPeer (as seen by the receiver), u32 userId, str name
    ServerInfo        = 123, // str name, str iconDesc ("", "preset:N", "img:rev"; image = avatar of profile "#sunucu")
    ChannelMeta       = 124, // u32 channelId, str name, u32 color, str icon  (every room after ServerState + on change)
    ReadState         = 125, // u32 channelId, str dmPeer, u16 n, { str userName, u64 messageId }*n  (after history)
    ReadUpdate        = 126, // u32 channelId, str dmPeer, str userName, u64 messageId
    ActivityCatalog   = 127, // u16 n, { str id, str name, str description, str icon, str version, u16 minPlayers, u16 maxPlayers }*n
    ActivityStatus    = 128, // u8 active, str id, str name, str icon, str version, str entry, str host, str starter,
                             // u64 startedMs, u16 maxPlayers, u16 n, { str participant }*n      (herkese)
    ActivityFileChunk = 129, // str activityId, str path, u32 offset, u32 total, u32 len, bytes
    ActivityManifest  = 130, // str activityId, str version, str entry, u16 n, { str path, u32 size, str sha256hex }*n
    ActivityEvent     = 131, // str from, str type, str payload      (to participants)
    ActivityStateKey  = 132, // str key, str value, str by            (to participants)
    ActivitySnapshot  = 133, // u16 n, { str key, str value }*n       (on join)
    AdminState        = 136, // u8 loggedIn, str adminName, str role ("owner"|"moderator"), str note   (result of sign-in/out/revocation)
    AdminResult       = 137, // u32 reqId, u8 ok, str message, u16 nCols, str col*n, u32 nRows, (str cell*nCols)*nRows
    DmCleared         = 135, // str peerName   (result of ClearDm; to all sessions of that user)
    ServerCaps        = 138, // u32 maxChatBytes, u32 flags (kCapLongChat): after AuthResult; an old client ignores it
    ChatMessageLong   = 139, // ChatEntry with a u32-length text (to clients that sent kCapLongChat)
    ChatHistoryLong   = 140, // as ChatHistory with ChatEntryLong
    DmHistoryLong     = 141, // as DmHistory with ChatEntryLong
    MediaKeys         = 134, // v5, right after AuthResult and on key renewal: MediaKeys struct (inside TLS only)

    // ---- File connection (a SEPARATE TCP connection to the same port, so chat is not blocked)
    FileHello         = 200, // u32 userId, u64 sessionToken (= udpToken)
    FileHelloOk       = 201, // -
    UploadBegin       = 202, // str uploadKey, str fileName, u64 size, u32 channelId, str dmTo, str caption
    UploadReady       = 203, // str uploadKey, u64 offset (resume point)
    UploadRejected    = 204, // str uploadKey, str reason
    UploadChunk       = 205, // str uploadKey, u64 offset, <kalan bayt = veri>
    UploadDone        = 206, // str uploadKey, u64 fileId
    UploadCancel      = 207, // str uploadKey
    DownloadBegin     = 208, // u64 fileId, u64 offset
    DownloadInfo      = 209, // u64 fileId, u64 size, str name
    DownloadError     = 210, // u64 fileId, str reason
    DownloadChunk     = 211, // u64 fileId, u64 offset, <kalan bayt = veri>
    DownloadDone      = 212, // u64 fileId
    DownloadCancel    = 213, // u64 fileId
    FileHelloV5       = 214, // u32 userId, 32 bayt fileToken
};

enum ProfileKind : uint8_t { ProfileAvatar = 0, ProfileBanner = 1 };

enum UserFlags : uint8_t {
    FlagMuted     = 1 << 0,
    FlagDeafened  = 1 << 1,
    FlagStreaming = 1 << 2,
};

// ---------------------------------------------------------- UDP packet types
enum class Udp : uint8_t {
    Hello       = 1,  // body: u64 udpToken, 0 in v5 (client -> server, every 2 s)
    HelloAck    = 2,  // body: -                    (server -> client)
    Voice       = 3,  // body: u16 seq, u32 ts, u8 flags, opus...
    StreamAudio = 4,  // body: same as Voice (stream audio, stereo opus)
    Video       = 5,  // body: u32 frameId, u16 fragIdx, u16 fragCount, u8 flags, u8 rsv, u32 ptsMs, h264...
    Ping        = 6,  // body: u64 timeMs
    Pong        = 7,  // body: u64 timeMs
    VideoNack   = 8,  // body: u32 streamerId, u32 frameId, u16 n, u16 fragIdx*n  (0xFFFF = the whole frame)
                      //        viewer -> server; the server resends from its own cache
};

enum VoiceFlags : uint8_t { VoiceSpeaking = 1 << 0, VoiceFrame10ms = 1 << 1 };
enum VideoFlags : uint8_t {
    VideoKeyframe   = 1 << 0,
    VideoFec        = 1 << 1,   // XOR parity packet: fragIdx = group number, rsv = group size (K),
                                //   body = [u16 XOR of lengths][XOR of the group's payloads]
    VideoRetransmit = 1 << 2,   // resent by the server after a NACK
};
constexpr uint16_t kNackWholeFrame = 0xFFFF;
// The server icon is stored/requested as this pseudo user's avatar (names starting with '#' cannot be taken)
constexpr const char* kServerIconName = "#sunucu";
constexpr size_t   kMaxNackEntries = 96;

// ------------------------------------------------------------ data structures
struct Channel {
    uint32_t    id = 0;
    std::string name;
    uint32_t    color = 0;   // 0 = default; else 0xFFRRGGBB  (carried by ChannelMeta, not part of the Channel record)
    std::string icon;        // "", "preset:<anahtar>", "emoji:<emoji>"
};

struct User {
    uint32_t    id = 0;
    std::string name;
    uint32_t    channelId = 0;   // 0 = not in any voice channel
    uint8_t     flags = 0;
    // Stream information (valid if flags & FlagStreaming)
    uint16_t    streamWidth = 0;
    uint16_t    streamHeight = 0;
    uint8_t     streamFps = 0;
    uint8_t     streamHasAudio = 0;
    // v2
    std::string avatar;            // "" | "preset:N" | "img:<rev>"
    std::string banner;            // "" | "preset:N" | "img:<rev>"
    uint32_t    streamKbps = 0;
    uint8_t     streamDegraded = 0;
};

struct ChatEntry {
    uint32_t    channelId = 0;    // DM ise 0
    uint64_t    messageId = 0;
    uint32_t    userId = 0;
    std::string userName;
    uint64_t    timestampMs = 0;  // unix epoch ms
    std::string text;
    // v2
    std::string toName;           // DM recipient (empty for channel messages)
    uint64_t    fileId = 0;       // 0 = no file
    std::string fileName;
    uint64_t    fileSize = 0;
    uint8_t     fileAvailable = 0;
    // v3
    uint8_t     deleted = 0;      // deleted by the sender (text/file empty)
};

struct DmPeer {
    std::string name;
    uint64_t    lastTs = 0;
    std::string avatar, banner;
};

// ------------------------------------------------------------- serialization
// v5 session keys. suite 1 = AES-256-GCM (see common/MediaCrypto.h)
struct MediaKeys {
    uint32_t connId = 0;
    uint8_t epoch = 0;
    uint8_t suite = 1;
    uint8_t c2sKey[32]{}, c2sIv[12]{};   // client -> server
    uint8_t s2cKey[32]{}, s2cIv[12]{};   // server -> client
    uint8_t fileToken[32]{};             // file connection proof (fixed for the session)
};

class Writer {
public:
    std::vector<uint8_t> buf;

    void u8(uint8_t v) { buf.push_back(v); }
    void u16(uint16_t v) { for (int i = 0; i < 2; ++i) buf.push_back(uint8_t(v >> (8 * i))); }
    void u32(uint32_t v) { for (int i = 0; i < 4; ++i) buf.push_back(uint8_t(v >> (8 * i))); }
    void u64(uint64_t v) { for (int i = 0; i < 8; ++i) buf.push_back(uint8_t(v >> (8 * i))); }
    void raw(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    }
    void str(const std::string& s) {
        const size_t n = s.size() > 0xFFFF ? 0xFFFF : s.size();
        u16(uint16_t(n));
        raw(s.data(), n);
    }

    void channel(const Channel& c) { u32(c.id); str(c.name); }
    void channelMeta(const Channel& c) { u32(c.id); str(c.name); u32(c.color); str(c.icon); }
    void mediaKeys(const MediaKeys& k) {
        u32(k.connId);
        u8(k.epoch);
        u8(k.suite);
        raw(k.c2sKey, sizeof(k.c2sKey)); raw(k.c2sIv, sizeof(k.c2sIv));
        raw(k.s2cKey, sizeof(k.s2cKey)); raw(k.s2cIv, sizeof(k.s2cIv));
        raw(k.fileToken, sizeof(k.fileToken));
    }
    void user(const User& u) {
        u32(u.id); str(u.name); u32(u.channelId); u8(u.flags);
        u16(u.streamWidth); u16(u.streamHeight); u8(u.streamFps); u8(u.streamHasAudio);
        str(u.avatar); str(u.banner); u32(u.streamKbps); u8(u.streamDegraded);
    }
    void chat(const ChatEntry& e) {
        u32(e.channelId); u64(e.messageId); u32(e.userId); str(e.userName);
        u64(e.timestampMs); str(e.text);
        str(e.toName); u64(e.fileId); str(e.fileName); u64(e.fileSize); u8(e.fileAvailable);
        u8(e.deleted);
    }
    void bytes(const std::vector<uint8_t>& b) { u32(uint32_t(b.size())); raw(b.data(), b.size()); }
    // u32 length + bytes (long chat text). The caller has already limited the size; nothing is cut here.
    void lstr(const std::string& s) { u32(uint32_t(s.size())); raw(s.data(), s.size()); }
    void chatLong(const ChatEntry& e) {
        u32(e.channelId); u64(e.messageId); u32(e.userId); str(e.userName);
        u64(e.timestampMs); lstr(e.text);
        str(e.toName); u64(e.fileId); str(e.fileName); u64(e.fileSize); u8(e.fileAvailable);
        u8(e.deleted);
    }
};

class Reader {
public:
    Reader(const uint8_t* data, size_t size) : p_(data), n_(size) {}

    bool ok() const { return ok_; }
    size_t remaining() const { return ok_ ? n_ - pos_ : 0; }
    const uint8_t* cursor() const { return p_ + pos_; }

    uint8_t  u8()  { return uint8_t(le(1)); }
    uint16_t u16() { return uint16_t(le(2)); }
    uint32_t u32() { return uint32_t(le(4)); }
    uint64_t u64() { return le(8); }
    bool raw(void* out, size_t n) {
        if (!need(n)) return false;
        std::memcpy(out, p_ + pos_, n);
        pos_ += n;
        return true;
    }
    std::string str() {
        const uint16_t n = u16();
        if (!need(n)) return {};
        std::string s(reinterpret_cast<const char*>(p_ + pos_), n);
        pos_ += n;
        return s;
    }

    Channel channel() { Channel c; c.id = u32(); c.name = str(); return c; }
    // Success is checked with ok()
    MediaKeys mediaKeys() {
        MediaKeys k;
        k.connId = u32();
        k.epoch = u8();
        k.suite = u8();
        raw(k.c2sKey, sizeof(k.c2sKey)); raw(k.c2sIv, sizeof(k.c2sIv));
        raw(k.s2cKey, sizeof(k.s2cKey)); raw(k.s2cIv, sizeof(k.s2cIv));
        raw(k.fileToken, sizeof(k.fileToken));
        return k;
    }
    Channel channelMeta() { Channel c; c.id = u32(); c.name = str(); c.color = u32(); c.icon = str(); return c; }
    User user() {
        User u;
        u.id = u32(); u.name = str(); u.channelId = u32(); u.flags = u8();
        u.streamWidth = u16(); u.streamHeight = u16(); u.streamFps = u8(); u.streamHasAudio = u8();
        u.avatar = str(); u.banner = str(); u.streamKbps = u32(); u.streamDegraded = u8();
        return u;
    }
    ChatEntry chat() {
        ChatEntry e;
        e.channelId = u32(); e.messageId = u64(); e.userId = u32(); e.userName = str();
        e.timestampMs = u64(); e.text = str();
        e.toName = str(); e.fileId = u64(); e.fileName = str(); e.fileSize = u64(); e.fileAvailable = u8();
        e.deleted = u8();
        return e;
    }
    // u32 length + bytes, refused (ok() false, empty) above maxBytes or beyond the end of the frame
    std::string lstr(size_t maxBytes) {
        const uint32_t n = u32();
        if (!ok_ || n > maxBytes || !need(n)) { ok_ = false; return {}; }
        std::string s(reinterpret_cast<const char*>(p_ + pos_), n);
        pos_ += n;
        return s;
    }
    ChatEntry chatLong() {
        ChatEntry e;
        e.channelId = u32(); e.messageId = u64(); e.userId = u32(); e.userName = str();
        e.timestampMs = u64(); e.text = lstr(kMaxChatBytes);
        e.toName = str(); e.fileId = u64(); e.fileName = str(); e.fileSize = u64(); e.fileAvailable = u8();
        e.deleted = u8();
        return e;
    }
    std::vector<uint8_t> bytes() {
        const uint32_t n = u32();
        if (!need(n)) return {};
        std::vector<uint8_t> b(p_ + pos_, p_ + pos_ + n);
        pos_ += n;
        return b;
    }
    // All remaining bytes (file chunk data)
    const uint8_t* rest(size_t& n) {
        n = remaining();
        const uint8_t* p = p_ + pos_;
        pos_ = n_;
        return p;
    }

private:
    bool need(size_t n) {
        if (!ok_ || n_ - pos_ < n) { ok_ = false; return false; }
        return true;
    }
    uint64_t le(int bytes) {
        if (!need(size_t(bytes))) return 0;
        uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= uint64_t(p_[pos_ + i]) << (8 * i);
        pos_ += size_t(bytes);
        return v;
    }

    const uint8_t* p_;
    size_t n_;
    size_t pos_ = 0;
    bool ok_ = true;
};

// Builds a complete TCP frame: [u32 len][u16 type][payload]
inline std::vector<uint8_t> makeFrame(Msg type, const std::vector<uint8_t>& payload = {}) {
    Writer w;
    w.buf.reserve(6 + payload.size());
    w.u32(uint32_t(2 + payload.size()));
    w.u16(uint16_t(type));
    w.raw(payload.data(), payload.size());
    return std::move(w.buf);
}

// Writes the UDP header (8 bytes)
inline void writeUdpHeader(uint8_t* out, Udp type, uint32_t userId) {
    out[0] = kUdpMagic;
    out[1] = uint8_t(type);
    out[2] = 0;
    out[3] = 0;
    for (int i = 0; i < 4; ++i) out[4 + i] = uint8_t(userId >> (8 * i));
}

struct UdpHeader {
    Udp      type;
    uint32_t userId;
};

inline bool parseUdpHeader(const uint8_t* p, size_t n, UdpHeader& h) {
    if (n < kUdpHeaderSize || p[0] != kUdpMagic) return false;
    h.type = Udp(p[1]);
    h.userId = uint32_t(p[4]) | uint32_t(p[5]) << 8 | uint32_t(p[6]) << 16 | uint32_t(p[7]) << 24;
    return true;
}

inline void putU16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
inline void putU32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i)); }
inline void putU64(uint8_t* p, uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = uint8_t(v >> (8 * i)); }
inline uint16_t getU16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t getU32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline uint64_t getU64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i);
    return v;
}

// 16-bit sequence number comparison (wrap safe)
inline bool seqNewer(uint16_t a, uint16_t b) { return int16_t(a - b) > 0; }
inline bool seq32Newer(uint32_t a, uint32_t b) { return int32_t(a - b) > 0; }

} // namespace proto
