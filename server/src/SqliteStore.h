#pragma once
#include <sys/stat.h>
// =============================================================================
//  SQLite (WAL) storage — the same data model and meaning as Storage.
//  EXPERIMENTAL: selected with "storage = sqlite" (default: files). Plan: docs/SQLITE_STORAGE_PLAN.md
//
//  Ownership: the connection belongs to one thread (the server's Asio loop). Writes are synchronous; success is
//  reported only after COMMIT returns. fsync happens only at checkpoints (synchronous=NORMAL):
//  a process crash (SIGKILL) loses nothing; a power cut may lose commits after the last checkpoint
//  but the database stays consistent. Data is NOT encrypted (same privacy level as the flat files).
// =============================================================================
#include <algorithm>
#include <array>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Protocol.h"
#include "Sqlite.h"
#include "StorageTypes.h"   // Account/Profile/StoredFile/ReadMap ortak veri tipleri

// same column order as readRow() (a macro for string concatenation)
#define SONA_MSG_SELECT "SELECT id,user_id,ts_ms,user_name,to_name,file_id,file_size,file_name,text,deleted"
// The query plan test (EXPLAIN QUERY PLAN) uses the same strings
#define SONA_SQL_FIND SONA_MSG_SELECT " FROM messages WHERE id=? AND conv=? AND deleted=0"
#define SONA_SQL_PAGE SONA_MSG_SELECT " FROM messages WHERE conv=? AND id<? ORDER BY id DESC LIMIT ?"
#define SONA_SQL_PEERS "SELECT CASE WHEN a=?1 THEN b ELSE a END, last_ts FROM dm_threads WHERE a=?1 OR b=?1"

class SqliteStore {
public:
    static constexpr int kSchemaVersion = 1;

    SqliteStore() = default;
    SqliteStore(const SqliteStore&) = delete;
    SqliteStore& operator=(const SqliteStore&) = delete;

    // Header and runtime version must come from the same source (static amalgamation).
    static bool versionConsistent() { return sqlite3_libversion_number() == SQLITE_VERSION_NUMBER; }
    static std::string versionString() {
        return std::string(sqlite3_libversion()) + " (" + sqlite3_sourceid() + ")";
    }

    bool open(const std::string& path, std::string& err) {
        if (!versionConsistent()) { err = "SQLite header and runtime versions differ"; return false; }
        path_ = path;
        if (!db_.open(path, err)) return false;
        // the returned journal_mode is checked: running the pragma does not show that WAL is on.
        if (pragmaText("PRAGMA journal_mode=WAL") != "wal") { err = "could not enable WAL mode (network or cloud file system?)"; return false; }
        for (const char* x : {"", "-wal", "-shm"}) ::chmod((path + x).c_str(), 0600);   // room/DM data: owner only (SQLite takes the -wal/-shm permissions from the main file)
        if (!db_.exec("PRAGMA synchronous=NORMAL") || pragmaInt("PRAGMA synchronous") != 1) { err = "could not set synchronous=NORMAL"; return false; }
        if (!db_.exec("PRAGMA foreign_keys=ON") || pragmaInt("PRAGMA foreign_keys") != 1) { err = "could not enable foreign_keys"; return false; }
        db_.exec("PRAGMA busy_timeout=0");            // one writer process (flock): the network loop never waits
        db_.exec("PRAGMA wal_autocheckpoint=0");      // we manage checkpoints (no surprise fsync on the network loop)
        db_.exec("PRAGMA journal_size_limit=67108864");
        db_.exec("PRAGMA cache_size=-4096");
        db_.exec("PRAGMA temp_store=MEMORY");
        sqlite3_wal_hook(db_.get(), [](void* self, sqlite3*, const char*, int pages) {
            static_cast<SqliteStore*>(self)->walFrames_ = pages;
            return int(SQLITE_OK);
        }, this);
        const int ver = int(pragmaInt("PRAGMA user_version"));
        if (ver == 0) {
            if (!createSchema()) { err = "could not create the schema: " + db_.error(); return false; }
        } else if (ver != kSchemaVersion) {
            err = "unknown schema version: " + std::to_string(ver);
            return false;
        }
        return true;
    }

    // Close: final checkpoint (TRUNCATE) + close. false => an open statement is left or the checkpoint failed.
    bool close() {
        bool ok = true;
        if (db_) {
            for (auto& s : stmts_) s.reset();
            int a = 0, b = 0;
            ok = sqlite3_wal_checkpoint_v2(db_.get(), nullptr, SQLITE_CHECKPOINT_TRUNCATE, &a, &b) == SQLITE_OK;
        }
        stmts_ = {};
        return db_.close() && ok;
    }

    sq::Db& db() { return db_; }
    const std::string& path() const { return path_; }

    // ------------------------------------------------------------- mesajlar
    static std::string convCh(uint32_t ch) { return "c:" + std::to_string(ch); }
    // DM conversation key: "d:<hex(lower name)>_<hex(upper name)>". Same mapping as the flat file name (dm/<hexA>__<hexB>.log);
    // with hex, characters such as '|' in a name can NEVER make two conversations share a key.
    static std::string convDm(const std::string& la, const std::string& lb) {
        return "d:" + hexEncode(std::min(la, lb)) + "_" + hexEncode(std::max(la, lb));
    }
    static bool parseConvDm(const std::string& conv, std::string& la, std::string& lb) {
        if (conv.rfind("d:", 0) != 0) return false;
        const auto us = conv.find('_', 2);
        if (us == std::string::npos) return false;
        la = hexDecode(conv.substr(2, us - 2));
        lb = hexDecode(conv.substr(us + 1));
        return true;
    }

    // Channel message (dm=false) or DM (dm=true; a,b lower-case names). One transaction: message + DM thread table.
    bool appendMessage(const std::string& conv, const proto::ChatEntry& e, const std::string& dmA = {}, const std::string& dmB = {}) {
        lastErr_ = 0;
        sq::Tx tx(db_);
        // The error code is saved BEFORE ROLLBACK (ROLLBACK resets the connection's error state).
        if (!tx.ok()) { lastErr_ = db_.errcode(); return false; }
        if (!insertMessageRaw(conv, e, e.deleted != 0)) { lastErr_ = db_.errcode(); return false; }
        if (!dmA.empty() && !upsertThreadRaw(dmA, dmB, e.timestampMs)) { lastErr_ = db_.errcode(); return false; }
        if (tx.commit()) return true;
        lastErr_ = tx.err();
        return false;
    }
    // Extended SQLite error code of the last failed operation (SQLITE_FULL, SQLITE_BUSY, ...); & 0xff = primary code.
    int errorCode() const { return lastErr_ ? lastErr_ : db_.errcode(); }

    // Does NOT open a transaction: the caller (bulk import) manages its own.
    bool insertMessageRaw(const std::string& conv, const proto::ChatEntry& e, bool deleted = false) {
        auto& s = st(InsMsg, "INSERT INTO messages(id,conv,user_id,ts_ms,user_name,to_name,file_id,file_size,file_name,text,deleted) "
                             "VALUES(?,?,?,?,?,?,?,?,?,?,?)");
        s.u64(1, e.messageId).text(2, conv).i64(3, e.userId).u64(4, e.timestampMs).text(5, e.userName).text(6, e.toName)
            .u64(7, e.fileId).u64(8, e.fileSize).text(9, e.fileName).text(10, e.text).i64(11, deleted ? 1 : 0);
        return s.done();
    }
    bool upsertThreadRaw(const std::string& x, const std::string& y, uint64_t ts) {
        auto& t = st(UpsThread, "INSERT INTO dm_threads(a,b,last_ts) VALUES(?,?,?) "
                                "ON CONFLICT(a,b) DO UPDATE SET last_ts=MAX(last_ts,excluded.last_ts)");
        t.text(1, std::min(x, y)).text(2, std::max(x, y)).u64(3, ts);
        return t.done();
    }

    bool markDeleted(uint64_t id) {
        auto& s = st(MarkDel, "UPDATE messages SET deleted=1 WHERE id=?");
        s.u64(1, id);
        return s.done();
    }

    // Find a record that is not deleted (delete permission check). Same as the file back end: false if deleted.
    bool findEntry(const std::string& conv, uint64_t id, proto::ChatEntry& out) {
        auto& s = st(FindMsg, SONA_SQL_FIND);
        s.u64(1, id).text(2, conv);
        if (s.step() != SQLITE_ROW) { return false; }
        readRow(s, out);
        sqlite3_reset(s.get());
        return true;
    }

    // At most 'limit' records older than beforeId (0 = no bound), in ASCENDING id order. Keyset paging.
    std::vector<proto::ChatEntry> loadBefore(const std::string& conv, uint64_t beforeId, size_t limit, bool& hasMore) {
        auto& s = st(Page, SONA_SQL_PAGE);
        s.text(1, conv).u64(2, beforeId ? beforeId : uint64_t(INT64_MAX)).i64(3, int64_t(limit) + 1);
        std::vector<proto::ChatEntry> rows;
        while (s.step() == SQLITE_ROW) { rows.emplace_back(); readRow(s, rows.back()); }
        hasMore = rows.size() > limit;
        if (hasMore) rows.pop_back();                       // the oldest extra one
        std::reverse(rows.begin(), rows.end());
        return rows;
    }

    // Last 'max' records (startup cache) + highest id
    std::deque<proto::ChatEntry> loadRecent(const std::string& conv, size_t max, uint64_t& maxMsgId) {
        bool more = false;
        auto v = loadBefore(conv, 0, max, more);
        for (const auto& e : v) maxMsgId = std::max(maxMsgId, e.messageId);
        return {v.begin(), v.end()};
    }

    uint64_t maxMessageId() {
        auto& s = st(MaxId, "SELECT COALESCE(MAX(id),0) FROM messages");
        uint64_t v = 0;
        if (s.step() == SQLITE_ROW) v = s.colU64(0);
        sqlite3_reset(s.get());
        return v;
    }

    // People the user has DMed (lower-case name, last message time)
    std::vector<std::pair<std::string, uint64_t>> dmPeers(const std::string& lname) {
        auto& s = st(Peers, SONA_SQL_PEERS);
        s.text(1, lname);
        std::vector<std::pair<std::string, uint64_t>> out;
        while (s.step() == SQLITE_ROW) out.emplace_back(s.colText(0), s.colU64(1));
        return out;
    }

    // ------------------------------------------------------------- odalar
    std::vector<proto::Channel> loadChannels() {
        std::vector<proto::Channel> out;
        auto& s = st(LoadCh, "SELECT id,name,color,icon FROM channels ORDER BY id");
        while (s.step() == SQLITE_ROW) {
            proto::Channel c;
            c.id = uint32_t(s.colU64(0)); c.name = s.colText(1); c.color = uint32_t(s.colU64(2)); c.icon = s.colText(3);
            out.push_back(std::move(c));
        }
        return out;
    }
    bool saveChannel(const proto::Channel& c) {
        auto& s = st(UpsCh, "INSERT INTO channels(id,name,color,icon) VALUES(?,?,?,?) "
                            "ON CONFLICT(id) DO UPDATE SET name=excluded.name,color=excluded.color,icon=excluded.icon");
        s.u64(1, c.id).text(2, c.name).u64(3, c.color).text(4, c.icon);
        return s.done();
    }
    bool deleteChannel(uint32_t id) {            // message history is deliberately NOT deleted (current behaviour)
        auto& s = st(DelCh, "DELETE FROM channels WHERE id=?");
        s.u64(1, id);
        return s.done();
    }

    // ------------------------------------------------------------- hesaplar / profiller / okundu
    std::map<std::string, Account> loadAccounts() {
        std::map<std::string, Account> out;
        auto& s = st(LoadAcc, "SELECT lname,id,name,device_hash,created_ms,last_seen_ms FROM accounts");
        while (s.step() == SQLITE_ROW) {
            Account a;
            a.id = uint32_t(s.colU64(1)); a.name = s.colText(2); a.deviceHash = s.colText(3);
            a.createdMs = s.colU64(4); a.lastSeenMs = s.colU64(5);
            out[s.colText(0)] = std::move(a);
        }
        return out;
    }
    bool saveAccount(const std::string& lname, const Account& a) {
        auto& s = st(UpsAcc, "INSERT INTO accounts(lname,id,name,device_hash,created_ms,last_seen_ms) VALUES(?,?,?,?,?,?) "
                             "ON CONFLICT(lname) DO UPDATE SET name=excluded.name,device_hash=excluded.device_hash,"
                             "last_seen_ms=excluded.last_seen_ms");
        s.text(1, lname).u64(2, a.id).text(3, cleanField(a.name)).text(4, a.deviceHash).u64(5, a.createdMs).u64(6, a.lastSeenMs);
        return s.done();
    }

    bool deleteAccount(const std::string& lname) {
        auto& s = st(DelAcc, "DELETE FROM accounts WHERE lname=?");
        s.text(1, lname);
        return s.done();
    }
    bool deleteProfile(const std::string& lname) {
        auto& s = st(DelProf, "DELETE FROM profiles WHERE lname=?");
        s.text(1, lname);
        return s.done();
    }

    std::map<std::string, std::pair<std::string, Profile>> loadProfiles() {
        std::map<std::string, std::pair<std::string, Profile>> out;
        auto& s = st(LoadProf, "SELECT lname,display,avatar,banner FROM profiles");
        while (s.step() == SQLITE_ROW) out[s.colText(0)] = {s.colText(1), Profile{s.colText(2), s.colText(3)}};
        return out;
    }
    bool saveProfile(const std::string& lname, const std::string& display, const Profile& p) {
        auto& s = st(UpsProf, "INSERT INTO profiles(lname,display,avatar,banner) VALUES(?,?,?,?) "
                              "ON CONFLICT(lname) DO UPDATE SET display=excluded.display,avatar=excluded.avatar,banner=excluded.banner");
        s.text(1, lname).text(2, display).text(3, p.avatar).text(4, p.banner);
        return s.done();
    }

    ReadMap loadReads() {
        ReadMap out;
        auto& s = st(LoadReads, "SELECT conv,lname,msg_id FROM reads");
        while (s.step() == SQLITE_ROW) out[s.colText(0)][s.colText(1)] = s.colU64(2);
        return out;
    }
    struct ReadRow { std::string conv, lname; uint64_t msgId; };
    // Dirty rows in one transaction (from the 5 s timer)
    bool saveReads(const std::vector<ReadRow>& rows) {
        sq::Tx tx(db_);
        if (!tx.ok()) return false;
        for (const auto& r : rows)
            if (!upsertReadRaw(r.conv, r.lname, r.msgId)) return false;
        return tx.commit();
    }
    bool upsertReadRaw(const std::string& conv, const std::string& lname, uint64_t msgId) {   // does not open a transaction
        auto& s = st(UpsRead, "INSERT INTO reads(conv,lname,msg_id) VALUES(?,?,?) "
                              "ON CONFLICT(conv,lname) DO UPDATE SET msg_id=MAX(msg_id,excluded.msg_id)");
        s.text(1, conv).text(2, lname).u64(3, msgId);
        return s.done();
    }
    bool deleteReadsFor(const std::string& conv) {
        auto& s = st(DelReads, "DELETE FROM reads WHERE conv=?");
        s.text(1, conv);
        return s.done();
    }

    // ------------------------------------------------------------- file index (content is in the file system)
    std::map<uint64_t, StoredFile> loadFiles() {
        std::map<uint64_t, StoredFile> out;
        auto& s = st(LoadFiles, "SELECT id,size,name,uploader,ts_ms,channel_id,dm_a,dm_b FROM files");
        while (s.step() == SQLITE_ROW) {
            StoredFile f;
            f.id = s.colU64(0); f.size = s.colU64(1); f.name = s.colText(2); f.uploader = s.colText(3);
            f.ts = s.colU64(4); f.channelId = uint32_t(s.colU64(5)); f.dmA = s.colText(6); f.dmB = s.colText(7);
            out[f.id] = std::move(f);
        }
        return out;
    }
    bool saveFile(const StoredFile& f) {
        auto& s = st(UpsFile, "INSERT INTO files(id,size,name,uploader,ts_ms,channel_id,dm_a,dm_b) VALUES(?,?,?,?,?,?,?,?) "
                              "ON CONFLICT(id) DO UPDATE SET size=excluded.size,name=excluded.name");
        s.u64(1, f.id).u64(2, f.size).text(3, cleanField(f.name)).text(4, cleanField(f.uploader)).u64(5, f.ts)
            .u64(6, f.channelId).text(7, f.dmA).text(8, f.dmB);
        return s.done();
    }
    bool deleteFile(uint64_t id) {
        auto& s = st(DelFile, "DELETE FROM files WHERE id=?");
        s.u64(1, id);
        return s.done();
    }

    // ------------------------------------------------------------- maintenance
    // PASSIVE: does not wait for readers/writers. Result: frames left in the WAL and frames checkpointed.
    bool checkpoint(int mode, int& walFrames, int& done) {
        const bool ok = sqlite3_wal_checkpoint_v2(db_.get(), nullptr, mode, &walFrames, &done) == SQLITE_OK;
        if (ok) ckDone_ = done;
        return ok;
    }
    // Number of WAL frames not yet checkpointed (updated by sqlite3_wal_hook on every commit). Not the file SIZE:
    // the WAL file stays large after a reset (up to journal_size_limit); therefore the trigger is the frame count.
    int pendingFrames() const { return walFrames_ >= ckDone_ ? walFrames_ - ckDone_ : walFrames_; }
    int64_t walBytes() const {
        std::error_code ec;
        const auto n = fs::file_size(path_ + "-wal", ec);
        return ec ? -1 : int64_t(n);
    }
    // Full integrity check (slow; after backup/migration and for --verify-db)
    bool integrityOk(std::string& report) {
        sq::Stmt s;
        if (!s.prepare(db_, "PRAGMA integrity_check")) { report = db_.error(); return false; }
        report.clear();
        while (s.step() == SQLITE_ROW) report += s.colText(0) + "\n";
        if (report != "ok\n") return false;
        sq::Stmt f;
        if (!f.prepare(db_, "PRAGMA foreign_key_check")) { report = db_.error(); return false; }
        if (f.step() == SQLITE_ROW) { report = "foreign_key_check: ihlal var"; return false; }
        return true;
    }

private:
    enum Id { InsMsg, UpsThread, MarkDel, FindMsg, Page, MaxId, Peers, LoadCh, UpsCh, DelCh, LoadAcc, UpsAcc, LoadProf, UpsProf,
              LoadReads, UpsRead, DelReads, LoadFiles, UpsFile, DelFile, DelAcc, DelProf, Count };

    // Prepared statement cache: prepared on first use, kept for the object's life; reset+clear on every call.
    sq::Stmt& st(Id id, const char* sql) {
        auto& p = stmts_[size_t(id)];
        if (!p) {
            p = std::make_unique<sq::Stmt>();
            if (!p->prepare(db_, sql)) std::fprintf(stderr, "sqlite prepare error: %s\n", db_.error().c_str());
        } else {
            p->reset();
        }
        return *p;
    }

    // Same meaning as the file back end: text/file fields of a deleted record are cleared. channelId=0: records read
    // from disk carry no channel id today either (Storage::parseLine) — the wire behaviour is kept.
    static void readRow(sq::Stmt& s, proto::ChatEntry& e) {
        e.channelId = 0;
        e.messageId = s.colU64(0); e.userId = uint32_t(s.colU64(1)); e.timestampMs = s.colU64(2);
        e.userName = s.colText(3); e.toName = s.colText(4);
        e.fileId = s.colU64(5); e.fileSize = s.colU64(6); e.fileName = s.colText(7); e.text = s.colText(8);
        if (s.colI64(9)) { e.deleted = 1; e.text.clear(); e.fileId = 0; e.fileName.clear(); e.fileSize = 0; }
    }

    std::string pragmaText(const char* sql) {
        sq::Stmt s;
        if (!s.prepare(db_, sql) || s.step() != SQLITE_ROW) return {};
        return s.colText(0);
    }
    int64_t pragmaInt(const char* sql) {
        sq::Stmt s;
        if (!s.prepare(db_, sql) || s.step() != SQLITE_ROW) return -1;
        return s.colI64(0);
    }

    bool createSchema() {
        return db_.exec(
            "BEGIN IMMEDIATE;"
            "CREATE TABLE channels(id INTEGER PRIMARY KEY CHECK(id>0), name TEXT NOT NULL, color INTEGER NOT NULL DEFAULT 0, icon TEXT NOT NULL DEFAULT '');"
            "CREATE TABLE messages(id INTEGER PRIMARY KEY CHECK(id>0),"
            " conv TEXT NOT NULL CHECK(conv GLOB 'c:*' OR conv GLOB 'd:*'),"
            " user_id INTEGER NOT NULL, ts_ms INTEGER NOT NULL, user_name TEXT NOT NULL, to_name TEXT NOT NULL DEFAULT '',"
            " file_id INTEGER NOT NULL DEFAULT 0, file_size INTEGER NOT NULL DEFAULT 0, file_name TEXT NOT NULL DEFAULT '',"
            " text TEXT NOT NULL, deleted INTEGER NOT NULL DEFAULT 0 CHECK(deleted IN (0,1)));"
            "CREATE INDEX messages_conv_id ON messages(conv,id);"
            "CREATE TABLE dm_threads(a TEXT NOT NULL, b TEXT NOT NULL, last_ts INTEGER NOT NULL, PRIMARY KEY(a,b), CHECK(a<b)) WITHOUT ROWID;"
            "CREATE INDEX dm_threads_b ON dm_threads(b);"
            "CREATE TABLE reads(conv TEXT NOT NULL, lname TEXT NOT NULL, msg_id INTEGER NOT NULL, PRIMARY KEY(conv,lname)) WITHOUT ROWID;"
            "CREATE TABLE accounts(lname TEXT PRIMARY KEY, id INTEGER NOT NULL UNIQUE, name TEXT NOT NULL, device_hash TEXT NOT NULL,"
            " created_ms INTEGER NOT NULL, last_seen_ms INTEGER NOT NULL) WITHOUT ROWID;"
            "CREATE TABLE profiles(lname TEXT PRIMARY KEY, display TEXT NOT NULL, avatar TEXT NOT NULL, banner TEXT NOT NULL) WITHOUT ROWID;"
            "CREATE TABLE files(id INTEGER PRIMARY KEY, size INTEGER NOT NULL CHECK(size>=0), name TEXT NOT NULL, uploader TEXT NOT NULL,"
            " ts_ms INTEGER NOT NULL, channel_id INTEGER NOT NULL DEFAULT 0, dm_a TEXT NOT NULL DEFAULT '', dm_b TEXT NOT NULL DEFAULT '');"
            "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;"
            "PRAGMA user_version=1;"
            "COMMIT;");
    }

    sq::Db db_;
    std::string path_;
    int lastErr_ = 0;
    int walFrames_ = 0, ckDone_ = 0;   // sqlite3_wal_hook and the last checkpoint (pendingFrames)
    std::array<std::unique_ptr<sq::Stmt>, size_t(Count)> stmts_;
};
