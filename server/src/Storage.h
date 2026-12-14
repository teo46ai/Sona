#pragma once
// =============================================================================
//  Persistent storage (nothing is lost on restart)
//   <data>/channels.txt              id \t name
//   <data>/history/<id>.log          channel messages (the WHOLE history, never deleted)
//   <data>/dm/<hexA>__<hexB>.log     private messages
//   <data>/profiles.tsv              name \t avatar \t banner
//   <data>/profiles/<hex>_<k>.img    avatar/banner pictures
//   <data>/files/index.tsv           file index;  <data>/files/<id>.bin  content
//   <data>/uploads/                  unfinished uploads (resumable)
//  Message line (v2): id \t uid \t ts \t name \t recipient \t fileId \t size \t fileName \t text
//
//  TWO BACK ENDS (a data directory belongs to one; marked by <data>/STORAGE_OWNER):
//   - file (default): the flat files above.
//   - sqlite (EXPERIMENTAL, SONA_WITH_SQLITE): <data>/sona.db (WAL). Messages, DMs, accounts, profiles, read marks,
//     rooms and the file INDEX are in SQLite; file contents, profile pictures, uploads and activities stay in files.
//   The 'file' argument of the message API is an opaque CONVERSATION ID: the log path in file mode,
//   the conversation key in sqlite mode. The caller passes back what channelFile()/dmFile() returned.
//  Plan: docs/SQLITE_STORAGE_PLAN.md
// =============================================================================

#include <algorithm>
#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <cstdio>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Protocol.h"
#include "StorageTypes.h"
#ifdef SONA_WITH_SQLITE
#include "SqliteStore.h"
#endif
#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

class Storage {
public:
    explicit Storage(std::string dir, bool sqlite = false) : dir_(std::move(dir)), sqliteMode_(sqlite) {}
    ~Storage() {
#ifdef SONA_WITH_SQLITE
        if (sql_) sql_->close();
#endif
#ifndef _WIN32
        if (lockFd_ >= 0) ::close(lockFd_);
#endif
    }
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;

    bool sqliteMode() const { return sqliteMode_; }
    // Directory lock only (restore from backup / export: the server must be stopped, the database is not opened)
    bool lockOnly(std::string& err) { return lockDir(err); }
    std::string dbPath() const { return dir_ + "/sona.db"; }
    static std::string ownerFile(const std::string& dir) { return dir + "/STORAGE_OWNER"; }

    // Owner of the data directory: "" (no marker = file) | "file" | "sqlite". The migration tool writes the marker atomically.
    static std::string readOwner(const std::string& dir) {
        std::ifstream in(ownerFile(dir));
        std::string v;
        std::getline(in, v);
        while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
        return v;
    }
    static bool writeOwner(const std::string& dir, const std::string& owner) {
        atomicWrite(ownerFile(dir), owner + "\n");
        return readOwner(dir) == owner;
    }
    // Is there old (flat file) data? Tells a fresh install from a directory that needs migration.
    static bool hasLegacyData(const std::string& dir) {
        std::error_code ec;
        for (const char* f : {"channels.txt", "accounts.tsv", "profiles.tsv", "reads.tsv"})
            if (fs::exists(dir + "/" + f, ec)) return true;
        for (const char* d : {"history", "dm"})
            if (fs::exists(dir + "/" + d, ec) && fs::directory_iterator(dir + "/" + d, ec) != fs::directory_iterator()) return true;
        return false;
    }

    bool init(std::string& err) {
        std::error_code ec;
        std::vector<const char*> subs = {"profiles", "files", "uploads"};
        if (!sqliteMode_) { subs.insert(subs.begin(), "dm"); subs.insert(subs.begin(), "history"); }
        for (const char* sub : subs) {
            fs::create_directories(dir_ + "/" + sub, ec);
            if (ec) {
                err = "cannot create the data directory (" + dir_ + "): " + ec.message();
                return false;
            }
        }
        std::error_code iec;
        if (fs::exists(dir_ + "/EXPORT_INCOMPLETE", iec)) {
            err = "this directory is an unfinished export (EXPORT_INCOMPLETE): data is missing, so it is not used; delete it and run --export-files again";
            return false;
        }
        const std::string owner = readOwner(dir_);
        if (!lockDir(err)) return false;   // single writer: server, migration and administration commands cannot use one directory at the same time
        if (!sqliteMode_) {
            if (owner == "sqlite") {
                err = "this data directory belongs to the SQLite backend (STORAGE_OWNER=sqlite): set 'storage = sqlite' in the configuration "
                      "or run 'sona-server --export-files <new_dir>' to go back to the old format";
                return false;
            }
            return true;
        }
#ifndef SONA_WITH_SQLITE
        err = "this binary was built without SQLite support (SONA_SQLITE=OFF)";
        return false;
#else
        if (owner != "sqlite") {
            const bool fresh = owner.empty() && !hasLegacyData(dir_) && !fs::exists(dbPath(), ec);
            if (!fresh) {
                err = "the data directory belongs to the flat file backend: run 'sona-server --migrate-sqlite' first "
                      "(there is no automatic conversion; old data is not changed)";
                return false;
            }
            if (!writeOwner(dir_, "sqlite")) { err = "could not write STORAGE_OWNER (disk or permission problem)"; return false; }
        }
        if (!sql_) {
            auto db = std::make_unique<SqliteStore>();
            if (!db->open(dbPath(), err)) return false;   // there is NO automatic fallback to files
            sql_ = std::move(db);
        }
        return true;
#endif
    }

    // Shutdown: in sqlite a final TRUNCATE checkpoint + close. false = not a clean shutdown.
    bool close() {
#ifdef SONA_WITH_SQLITE
        if (sql_) { const bool ok = sql_->close(); sql_.reset(); return ok; }
#endif
        return true;
    }

#ifdef SONA_WITH_SQLITE
    SqliteStore* sql() const { return sql_.get(); }
#endif

    const std::string& dir() const { return dir_; }

    // ----------------------------------------------------------- back end independent helpers
    // Highest message id at startup: DM logs are scanned in file mode (channels are loaded by the caller);
    // a single MAX(id) over all conversations in sqlite mode.
    void scanMaxMessageId(uint64_t& maxId) {
#ifdef SONA_WITH_SQLITE
        if (sql_) { maxId = std::max(maxId, sql_->maxMessageId()); return; }
#endif
        std::error_code fec;
        for (const auto& ent : fs::directory_iterator(dir_ + "/dm", fec)) loadRecent(ent.path().string(), 1, maxId);
    }
    // A read mark changed (sqlite only: dirty rows are written in one transaction every 5 s; file mode writes the whole map)
    void noteRead(const std::string& key, const std::string& lname) {
#ifdef SONA_WITH_SQLITE
        if (sql_) readDirty_.insert({key, lname});
#else
        (void)key; (void)lname;
#endif
    }
    // Room deleted: its read records leave the persistent store too
    void dropReads(const std::string& key) {
#ifdef SONA_WITH_SQLITE
        if (sql_) {
            sql_->deleteReadsFor(key);
            for (auto it = readDirty_.begin(); it != readDirty_.end();) it = it->first == key ? readDirty_.erase(it) : std::next(it);
        }
#else
        (void)key;
#endif
    }

    // Maintenance once a second (from the network loop): PASSIVE checkpoint above the sqlite WAL threshold. Measure: stats().
    struct Stats {
        uint64_t checkpoints = 0, checkpointFails = 0, checkpointMaxUs = 0, checkpointTotalUs = 0, writeFails = 0, lastCheckpointUs = 0;
        int64_t lastCheckpointWalBytes = 0, walMaxBytes = 0;
        uint64_t walWarn = 0, pendingFramesMax = 0;
        int64_t walBytes = 0;
    };
    const Stats& stats() const { return stats_; }
    void maintenance() {
#ifdef SONA_WITH_SQLITE
        if (!sql_) return;
        stats_.walBytes = sql_->walBytes();
        stats_.walMaxBytes = std::max(stats_.walMaxBytes, stats_.walBytes);
        stats_.pendingFramesMax = std::max<uint64_t>(stats_.pendingFramesMax, uint64_t(sql_->pendingFrames()));
        if (stats_.walBytes > kWalWarnBytes) ++stats_.walWarn;   // reader pins/backups may be growing the WAL (journal_size_limit does NOT bound this)
        if (sql_->pendingFrames() < kCheckpointFrames) return;
        const auto t0 = std::chrono::steady_clock::now();
        int a = 0, b = 0;
        const bool ok = sql_->checkpoint(SQLITE_CHECKPOINT_PASSIVE, a, b);
        const uint64_t us = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
        ++stats_.checkpoints;
        if (!ok) ++stats_.checkpointFails;
        stats_.checkpointTotalUs += us;
        stats_.checkpointMaxUs = std::max(stats_.checkpointMaxUs, us);
        stats_.lastCheckpointUs = us;
        stats_.lastCheckpointWalBytes = stats_.walBytes;
#endif
    }

    static std::string hex(const std::string& s) {
        static const char* d = "0123456789abcdef";
        std::string o;
        for (unsigned char c : s) { o += d[c >> 4]; o += d[c & 15]; }
        return o;
    }

    // ----------------------------------------------------------------- odalar
    std::vector<proto::Channel> loadChannels() {
        std::vector<proto::Channel> out;
#ifdef SONA_WITH_SQLITE
        if (sql_) {
            out = sql_->loadChannels();
            chSnap_.clear();
            for (const auto& c : out) chSnap_[c.id] = c;
            return out;
        }
#endif
        std::ifstream in(dir_ + "/channels.txt");
        std::string line;
        while (std::getline(in, line)) {
            const auto tab = line.find('\t');
            if (tab == std::string::npos) continue;
            proto::Channel c;
            try { c.id = uint32_t(std::stoul(line.substr(0, tab))); } catch (...) { continue; }
            // id \t name [\t color(hex) \t icon]   (old files hold only id and name)
            std::string rest = line.substr(tab + 1);
            const auto t2 = rest.find('\t');
            c.name = rest.substr(0, t2);
            if (t2 != std::string::npos) {
                rest = rest.substr(t2 + 1);
                const auto t3 = rest.find('\t');
                try { c.color = uint32_t(std::stoul(rest.substr(0, t3), nullptr, 16)); } catch (...) { c.color = 0; }
                if (t3 != std::string::npos) c.icon = rest.substr(t3 + 1);
            }
            if (c.id && !c.name.empty()) out.push_back(c);
        }
        return out;
    }

    bool saveChannels(const std::map<uint32_t, proto::Channel>& chs) {
#ifdef SONA_WITH_SQLITE
        if (sql_) {   // changed rows only, one transaction
            sq::Tx tx(sql_->db());
            if (!tx.ok()) return failed("saveChannels");
            for (const auto& [id, c] : chSnap_)
                if (!chs.count(id) && !sql_->deleteChannel(id)) return failed("saveChannels");
            for (const auto& [id, c] : chs) {
                auto it = chSnap_.find(id);
                const bool same = it != chSnap_.end() && it->second.name == c.name && it->second.color == c.color && it->second.icon == c.icon;
                if (!same && !sql_->saveChannel(c)) return failed("saveChannels");
            }
            if (!tx.commit()) return failed("saveChannels");
            chSnap_ = chs;
            return true;
        }
#endif
        std::string body;
        char hex[16];
        for (const auto& [id, c] : chs) {
            body += std::to_string(id) + '\t' + c.name;
            if (c.color || !c.icon.empty()) {
                std::snprintf(hex, sizeof hex, "%08x", unsigned(c.color));
                body += std::string("\t") + hex + '\t' + c.icon;
            }
            body += '\n';
        }
        atomicWrite(dir_ + "/channels.txt", body);
        return true;
    }

    // ---------------------------------------------------------------- messages
    // Loads the last 'max' messages (for the startup memory cache)
    std::deque<proto::ChatEntry> loadRecent(const std::string& file, size_t max, uint64_t& maxMsgId) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) return sql_->loadRecent(file, max, maxMsgId);
#endif
        std::deque<proto::ChatEntry> out;
        forEachLine(file, [&](proto::ChatEntry&& e) {
            if (e.messageId > maxMsgId) maxMsgId = e.messageId;
            out.push_back(std::move(e));
            if (out.size() > max) out.pop_front();
        });
        return out;
    }

    // At most 'limit' messages older than beforeId (paging). hasMore: whether there are older ones
    std::vector<proto::ChatEntry> loadBefore(const std::string& file, uint64_t beforeId, size_t limit,
                                             bool& hasMore) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) return sql_->loadBefore(file, beforeId, limit, hasMore);
#endif
        std::deque<proto::ChatEntry> win;
        size_t older = 0;
        forEachLine(file, [&](proto::ChatEntry&& e) {
            if (beforeId && e.messageId >= beforeId) return;
            win.push_back(std::move(e));
            if (win.size() > limit) { win.pop_front(); ++older; }
        });
        hasMore = older > 0;
        return {win.begin(), win.end()};
    }

    bool append(const std::string& file, const proto::ChatEntry& e) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) {   // success is reported only after COMMIT returns
            std::string la, lb;
            const bool ok = SqliteStore::parseConvDm(file, la, lb) ? sql_->appendMessage(file, e, la, lb) : sql_->appendMessage(file, e);
            if (!ok) { ++stats_.writeFails; std::fprintf(stderr, "! sqlite could not write message (code %d)\n", sql_->errorCode()); }
            return ok;
        }
#endif
        std::ofstream o(file, std::ios::app | std::ios::binary);
        o << e.messageId << '\t' << e.userId << '\t' << e.timestampMs << '\t' << clean(e.userName) << '\t'
          << clean(e.toName) << '\t' << e.fileId << '\t' << e.fileSize << '\t' << clean(e.fileName) << '\t'
          << escape(e.text) << '\n';
        o.close();   // flush the buffer: ENOSPC only shows at flush
        return bool(o);
    }

    // Deleted message: a "#DEL\t<id>" line is appended to the log (the file is not rewritten, append order kept)
    bool markDeleted(const std::string& file, uint64_t id) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) { (void)file; return sql_->markDeleted(id); }
#endif
        {
            std::ofstream o(file, std::ios::app | std::ios::binary);
            o << "#DEL\t" << id << '\n';
            o.close();
            if (!o) return false;
        }
        deletedSet(file).insert(id);
        return true;
    }

    // Find the message in the record (for the delete permission check). False if deleted.
    bool findEntry(const std::string& file, uint64_t id, proto::ChatEntry& out) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) return sql_->findEntry(file, id, out);
#endif
        bool found = false;
        forEachLine(file, [&](proto::ChatEntry&& e) {
            if (e.messageId == id && !e.deleted) { out = std::move(e); found = true; }
        });
        return found;
    }

    std::string channelFile(uint32_t ch) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) return SqliteStore::convCh(ch);
#endif
        return dir_ + "/history/" + std::to_string(ch) + ".log";
    }
    void removeChannelHistory(uint32_t ch) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) return;   // sqlite: history is deliberately not deleted (current behaviour)
#endif
        std::error_code ec;
        fs::remove(channelFile(ch), ec);
        deleted_.erase(channelFile(ch));
    }

    std::string dmFile(const std::string& la, const std::string& lb) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) return SqliteStore::convDm(la, lb);
#endif
        const auto& a = la < lb ? la : lb;
        const auto& b = la < lb ? lb : la;
        return dir_ + "/dm/" + hex(a) + "__" + hex(b) + ".log";
    }

    // Lower-case names of the people a user has DMed + last message time
    std::vector<std::pair<std::string, uint64_t>> dmPeers(const std::string& lname) const {
#ifdef SONA_WITH_SQLITE
        if (sql_) return sql_->dmPeers(lname);
#endif
        std::vector<std::pair<std::string, uint64_t>> out;
        const std::string me = hex(lname);
        std::error_code ec;
        for (const auto& ent : fs::directory_iterator(dir_ + "/dm", ec)) {
            const std::string fn = ent.path().stem().string();
            const auto sep = fn.find("__");
            if (sep == std::string::npos) continue;
            const std::string a = fn.substr(0, sep), b = fn.substr(sep + 2);
            std::string other;
            if (a == me) other = b;
            else if (b == me) other = a;
            else continue;
            uint64_t last = 0;
            forEachLine(ent.path().string(), [&](proto::ChatEntry&& e) { last = std::max(last, e.timestampMs); });
            out.emplace_back(unhex(other), last);
        }
        return out;
    }

    // ---------------------------------------------------------------- profiller
    // ---------------------------------------------------------------- hesaplar
    std::map<std::string, Account> loadAccounts() {
        std::map<std::string, Account> out;
#ifdef SONA_WITH_SQLITE
        if (sql_) { out = sql_->loadAccounts(); accSnap_ = out; return out; }
#endif
        std::ifstream in(dir_ + "/accounts.tsv");
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto f = split(line, 6);
            if (f.size() < 4) continue;
            Account a;
            try {
                a.id = uint32_t(std::stoul(f[1]));
                if (f.size() >= 5) a.createdMs = std::stoull(f[4]);
                if (f.size() >= 6) a.lastSeenMs = std::stoull(f[5]);
            } catch (...) { continue; }
            a.name = f[2];
            a.deviceHash = f[3];
            if (a.id && !f[0].empty()) out[f[0]] = a;
        }
        return out;
    }

    bool saveAccounts(const std::map<std::string, Account>& accs) {
#ifdef SONA_WITH_SQLITE
        if (sql_) {   // changed/deleted accounts only (a one row UPDATE per sign-in)
            sq::Tx tx(sql_->db());
            if (!tx.ok()) return failed("saveAccounts");
            for (const auto& [l, a] : accSnap_)
                if (!accs.count(l) && !sql_->deleteAccount(l)) return failed("saveAccounts");
            for (const auto& [l, a] : accs) {
                auto it = accSnap_.find(l);
                const bool same = it != accSnap_.end() && it->second.id == a.id && it->second.name == a.name &&
                                  it->second.deviceHash == a.deviceHash && it->second.createdMs == a.createdMs &&
                                  it->second.lastSeenMs == a.lastSeenMs;
                if (!same && !sql_->saveAccount(l, a)) return failed("saveAccounts");
            }
            if (!tx.commit()) return failed("saveAccounts");
            accSnap_ = accs;
            return true;
        }
#endif
        std::string body;
        for (const auto& [l, a] : accs)
            body += l + '\t' + std::to_string(a.id) + '\t' + clean(a.name) + '\t' + a.deviceHash + '\t' +
                    std::to_string(a.createdMs) + '\t' + std::to_string(a.lastSeenMs) + '\n';
        return atomicWrite(dir_ + "/accounts.tsv", body, true);   // device digests: owner only
    }

    // ---- read marks: conversation key ("c:<room>" | "d:<a>|<b>") \t lower name \t message number
    using ReadMap = ::ReadMap;
    ReadMap loadReads() {
        ReadMap out;
#ifdef SONA_WITH_SQLITE
        if (sql_) return sql_->loadReads();
#endif
        std::ifstream in(dir_ + "/reads.tsv");
        std::string line;
        while (std::getline(in, line)) {
            const auto t1 = line.find('\t');
            const auto t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
            if (t2 == std::string::npos) continue;
            try { out[line.substr(0, t1)][line.substr(t1 + 1, t2 - t1 - 1)] = std::stoull(line.substr(t2 + 1)); } catch (...) {}
        }
        return out;
    }
    bool saveReads(const ReadMap& r) {
#ifdef SONA_WITH_SQLITE
        if (sql_) {   // dirty rows only (noteRead), one transaction
            std::vector<SqliteStore::ReadRow> rows;
            for (const auto& [k, l] : readDirty_) {
                auto it = r.find(k);
                if (it == r.end()) continue;
                auto jt = it->second.find(l);
                if (jt != it->second.end()) rows.push_back({k, l, jt->second});
            }
            if (!rows.empty() && !sql_->saveReads(rows)) return failed("saveReads");
            readDirty_.clear();
            return true;
        }
#endif
        std::string body;
        for (const auto& [k, m] : r)
            for (const auto& [l, id] : m) body += k + '\t' + l + '\t' + std::to_string(id) + '\n';
        atomicWrite(dir_ + "/reads.tsv", body);
        return true;
    }

    // Delete all data (server reset): rooms, messages, private messages, files, profiles, accounts
    bool wipeAll(std::string& err) {
        std::error_code ec;
#ifdef SONA_WITH_SQLITE
        if (sql_) { sql_->close(); sql_.reset(); }   // the connection is closed before the db files are deleted
        readDirty_.clear(); chSnap_.clear(); accSnap_.clear(); profSnap_.clear(); fileSnap_.clear();
#endif
        for (const auto& ent : fs::directory_iterator(dir_, ec)) {
            const auto name = ent.path().filename();
            if (name == "activities") continue;   // activity packages are not user data: kept
            if (name == ".sona.lock" || name == "STORAGE_OWNER") continue;   // ownership: a reset does not change the back end
            fs::remove_all(ent.path(), ec);
            if (ec) { err = ent.path().string() + ": " + ec.message(); return false; }
        }
        deleted_.clear();
        return init(err);
    }

    std::map<std::string, std::pair<std::string, Profile>> loadProfiles() {
        // lname -> (shown name, profile)
        std::map<std::string, std::pair<std::string, Profile>> out;
#ifdef SONA_WITH_SQLITE
        if (sql_) { out = sql_->loadProfiles(); profSnap_ = out; return out; }
#endif
        std::ifstream in(dir_ + "/profiles.tsv");
        std::string line;
        while (std::getline(in, line)) {
            const auto f = split(line, 4);
            if (f.size() < 4) continue;
            out[f[0]] = {f[1], Profile{f[2], f[3]}};
        }
        return out;
    }

    bool saveProfiles(const std::map<std::string, std::pair<std::string, Profile>>& p) {
#ifdef SONA_WITH_SQLITE
        if (sql_) {   // changed profiles only
            sq::Tx tx(sql_->db());
            if (!tx.ok()) return failed("saveProfiles");
            for (const auto& [l, v] : profSnap_)
                if (!p.count(l) && !sql_->deleteProfile(l)) return failed("saveProfiles");
            for (const auto& [l, v] : p) {
                auto it = profSnap_.find(l);
                const bool same = it != profSnap_.end() && it->second.first == v.first &&
                                  it->second.second.avatar == v.second.avatar && it->second.second.banner == v.second.banner;
                if (!same && !sql_->saveProfile(l, v.first, v.second)) return failed("saveProfiles");
            }
            if (!tx.commit()) return failed("saveProfiles");
            profSnap_ = p;
            return true;
        }
#endif
        std::string body;
        for (const auto& [l, v] : p) body += l + '\t' + v.first + '\t' + v.second.avatar + '\t' + v.second.banner + '\n';
        atomicWrite(dir_ + "/profiles.tsv", body);
        return true;
    }

    std::string profileImagePath(const std::string& lname, uint8_t kind) const {
        return dir_ + "/profiles/" + hex(lname) + "_" + std::to_string(kind) + ".img";
    }

    // ---------------------------------------------------------------- dosyalar
    std::map<uint64_t, StoredFile> loadFiles(uint64_t& maxId) {
        std::map<uint64_t, StoredFile> out;
#ifdef SONA_WITH_SQLITE
        if (sql_) {   // skip if the index row exists but the content (.bin) is lost: same rule as file mode
            fileSnap_.clear();
            for (auto& [id, f] : sql_->loadFiles()) {
                fileSnap_[id] = f;   // snapshot = what is in the database (skipped ones are deleted at the next save)
                std::error_code ec;
                if (!fs::exists(filePath(id), ec)) continue;
                maxId = std::max(maxId, id);
                out[id] = f;
            }
            return out;
        }
#endif
        std::ifstream in(dir_ + "/files/index.tsv");
        std::string line;
        while (std::getline(in, line)) {
            const auto f = split(line, 8);
            if (f.size() < 8) continue;
            StoredFile s;
            try {
                s.id = std::stoull(f[0]);
                s.size = std::stoull(f[1]);
                s.ts = std::stoull(f[4]);
                s.channelId = uint32_t(std::stoul(f[5]));
            } catch (...) { continue; }
            s.name = f[2];
            s.uploader = f[3];
            s.dmA = f[6];
            s.dmB = f[7];
            std::error_code ec;
            if (!fs::exists(filePath(s.id), ec)) continue; // skip if the content is lost
            maxId = std::max(maxId, s.id);
            out[s.id] = s;
        }
        return out;
    }

    bool saveFiles(const std::map<uint64_t, StoredFile>& files) {
#ifdef SONA_WITH_SQLITE
        if (sql_) {
            sq::Tx tx(sql_->db());
            if (!tx.ok()) return failed("saveFiles");
            for (const auto& [id, f] : fileSnap_)
                if (!files.count(id) && !sql_->deleteFile(id)) return failed("saveFiles");
            for (const auto& [id, f] : files) {
                auto it = fileSnap_.find(id);
                const bool same = it != fileSnap_.end() && it->second.size == f.size && it->second.name == f.name &&
                                  it->second.uploader == f.uploader && it->second.ts == f.ts &&
                                  it->second.channelId == f.channelId && it->second.dmA == f.dmA && it->second.dmB == f.dmB;
                if (!same && !sql_->saveFile(f)) return failed("saveFiles");
            }
            if (!tx.commit()) return failed("saveFiles");
            fileSnap_ = files;
            return true;
        }
#endif
        std::string body;
        for (const auto& [id, s] : files)
            body += std::to_string(id) + '\t' + std::to_string(s.size) + '\t' + clean(s.name) + '\t' + clean(s.uploader) +
                    '\t' + std::to_string(s.ts) + '\t' + std::to_string(s.channelId) + '\t' + s.dmA + '\t' + s.dmB + '\n';
        atomicWrite(dir_ + "/files/index.tsv", body);
        return true;
    }

    std::string filePath(uint64_t id) const { return dir_ + "/files/" + std::to_string(id) + ".bin"; }
    std::string uploadPath(const std::string& key) const { return dir_ + "/uploads/" + hex(key) + ".part"; }

    static bool atomicWrite(const std::string& path, const std::string& body, bool ownerOnly = false) {
        const std::string tmp = path + ".tmp";
        std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
        out << body;
        out.close();
        if (!out) {
            // Write failed (ENOSPC etc.): do not put partial content over the valid file.
            std::error_code ec;
            fs::remove(tmp, ec);
            return false;
        }
        std::error_code ec;
        if (ownerOnly) fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, ec);
        fs::rename(tmp, path, ec);
        return !ec;
    }

    static std::vector<std::string> split(const std::string& line, size_t maxFields) {
        std::vector<std::string> f;
        size_t start = 0;
        while (f.size() + 1 < maxFields) {
            const auto t = line.find('\t', start);
            if (t == std::string::npos) break;
            f.push_back(line.substr(start, t - start));
            start = t + 1;
        }
        f.push_back(line.substr(start));
        return f;
    }

    static std::string clean(const std::string& s) { return cleanField(s); }

private:
    // Data directory lock (flock, released when the process ends). Idempotent if the same object inits again.
    bool lockDir(std::string& err) {
#ifndef _WIN32
        if (lockFd_ >= 0) return true;
        lockFd_ = ::open((dir_ + "/.sona.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (lockFd_ < 0 || ::flock(lockFd_, LOCK_EX | LOCK_NB) != 0) {
            err = "another process is using the data directory (.sona.lock): stop the server first";
            if (lockFd_ >= 0) { ::close(lockFd_); lockFd_ = -1; }
            return false;
        }
#else
        (void)err;
#endif
        return true;
    }

    bool failed(const char* what) {
        ++stats_.writeFails;
#ifdef SONA_WITH_SQLITE
        std::fprintf(stderr, "! sqlite write error (%s): code %d\n", what, sql_ ? sql_->errorCode() : 0);
#else
        (void)what;
#endif
        return false;
    }

    // Deleted message ids per file (read from the log on first access, then kept in memory)
    mutable std::unordered_map<std::string, std::unordered_set<uint64_t>> deleted_;

    std::unordered_set<uint64_t>& deletedSet(const std::string& file) const {
        auto it = deleted_.find(file);
        if (it != deleted_.end()) return it->second;
        auto& set = deleted_[file];
        std::ifstream in(file, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (line.size() > 5 && line.compare(0, 5, "#DEL\t") == 0) {
                try { set.insert(std::stoull(line.substr(5))); } catch (...) {}
            }
        }
        return set;
    }

    template <typename F>
    void forEachLine(const std::string& file, F&& fn) const {
        const auto& del = deletedSet(file);
        std::ifstream in(file, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty() && line[0] == '#') continue;
            proto::ChatEntry e;
            if (!parseLine(line, e)) continue;
            if (!del.empty() && del.count(e.messageId)) {
                e.deleted = 1;
                e.text.clear();
                e.fileId = 0;
                e.fileName.clear();
                e.fileSize = 0;
            }
            fn(std::move(e));
        }
    }

public:   // migration/export tools use the same line format
    static bool parseLine(const std::string& line, proto::ChatEntry& e) {
        // v2: 9 alan; v1: 5 alan (id uid ts ad metin)
        auto f = split(line, 9);
        if (f.size() == 9) {
            try {
                e.messageId = std::stoull(f[0]);
                e.userId = uint32_t(std::stoul(f[1]));
                e.timestampMs = std::stoull(f[2]);
                e.fileId = std::stoull(f[5]);
                e.fileSize = std::stoull(f[6]);
            } catch (...) { return false; }
            e.userName = f[3];
            e.toName = f[4];
            e.fileName = f[7];
            e.text = unescape(f[8]);
            return true;
        }
        f = split(line, 5);
        if (f.size() != 5) return false;
        try {
            e.messageId = std::stoull(f[0]);
            e.userId = uint32_t(std::stoul(f[1]));
            e.timestampMs = std::stoull(f[2]);
        } catch (...) { return false; }
        e.userName = f[3];
        e.text = unescape(f[4]);
        return true;
    }

private:
    static std::string unhex(const std::string& h) {
        std::string o;
        for (size_t i = 0; i + 1 < h.size(); i += 2) o += char(std::stoi(h.substr(i, 2), nullptr, 16));
        return o;
    }

public:
    static std::string escape(const std::string& s) {
        std::string o;
        o.reserve(s.size());
        for (char c : s) {
            if (c == '\\') o += "\\\\";
            else if (c == '\n') o += "\\n";
            else if (c == '\t') o += "\\t";
            else if (c == '\r') continue;
            else o += c;
        }
        return o;
    }

    static std::string unescape(const std::string& s) {
        std::string o;
        o.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                const char n = s[++i];
                o += n == 'n' ? '\n' : n == 't' ? '\t' : n;
            } else {
                o += s[i];
            }
        }
        return o;
    }

private:
    std::string dir_;
    bool sqliteMode_ = false;
    mutable Stats stats_;
#ifndef _WIN32
    int lockFd_ = -1;
#endif
#ifdef SONA_WITH_SQLITE
    static constexpr int kCheckpointFrames = 250;                 // ≈ 1 MB: the trigger is the frame count (not the file size)
    static constexpr int64_t kWalWarnBytes = 256LL * 1024 * 1024; // a WAL above this size increases the warning counter
    std::unique_ptr<SqliteStore> sql_;
    // Last saved state: to write only the difference instead of the whole map for small tables
    std::map<uint32_t, proto::Channel> chSnap_;
    std::map<std::string, Account> accSnap_;
    std::map<std::string, std::pair<std::string, Profile>> profSnap_;
    std::map<uint64_t, StoredFile> fileSnap_;
    std::set<std::pair<std::string, std::string>> readDirty_;
#endif
};
