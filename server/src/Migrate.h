#pragma once
// =============================================================================
//  Flat files -> SQLite migration, verification, backup and export (OFFLINE tools).
//  Commands (main.cpp):  --migrate-sqlite [--dry-run] [--allow-malformed] | --verify-db | --backup <target> | --export-files <dir>
//
//  Safety rules (docs/SQLITE_STORAGE_PLAN.md §10-11):
//   - Source files are only READ; never written, moved or deleted.
//   - Target sona.db.migrating: a single transaction; it is not renamed to sona.db and STORAGE_OWNER is not written
//     before verification passes (counts + order-independent row digests + integrity_check). Interrupting leaves the source unchanged.
//   - A damaged/incomplete source line is NOT skipped silently: counted and reported as file:line; without --allow-malformed the migration stops.
//   - Reports hold NO message/DM content, password or device digest (only counts and digests).
// =============================================================================
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Sha256.h"
#include "Storage.h"
#include "SqliteStore.h"

namespace migrate {

// Order-independent digest: the SHA-256 of every row is added into four 64-bit lanes (mod 2^64). Catches damaged,
// missing or extra rows; it is NOT meant to protect against an attacker.
struct Digest {
    uint64_t n = 0;
    uint64_t lane[4] = {0, 0, 0, 0};
    void add(const std::string& row) {
        const auto d = proto::Sha256::hash(row.data(), row.size());
        for (int i = 0; i < 4; ++i) {
            uint64_t v = 0;
            for (int j = 0; j < 8; ++j) v |= uint64_t(d[size_t(i * 8 + j)]) << (8 * j);
            lane[i] += v;
        }
        ++n;
    }
    std::string str() const {
        char buf[96];
        std::snprintf(buf, sizeof buf, "%llu:%016llx%016llx%016llx%016llx", (unsigned long long)n, (unsigned long long)lane[0],
                      (unsigned long long)lane[1], (unsigned long long)lane[2], (unsigned long long)lane[3]);
        return buf;
    }
    bool operator==(const Digest& o) const { return n == o.n && lane[0] == o.lane[0] && lane[1] == o.lane[1] && lane[2] == o.lane[2] && lane[3] == o.lane[3]; }
};

inline std::string row(std::initializer_list<std::string> f) {   // fields are separated by 0x1f (text is on one line, unescaped)
    std::string o;
    for (const auto& s : f) { o += s; o += '\x1f'; }
    return o;
}
inline std::string msgRow(const std::string& conv, const proto::ChatEntry& e, bool deleted) {
    return row({conv, std::to_string(e.messageId), std::to_string(e.userId), std::to_string(e.timestampMs), e.userName, e.toName,
                std::to_string(e.fileId), std::to_string(e.fileSize), e.fileName, deleted ? "1" : "0", e.text});
}

struct Report {
    std::map<std::string, Digest> src, dst;          // "messages", "messages/<conv>", "channels", "accounts", ...
    std::vector<std::string> malformed;              // first 200: "file:line: reason"
    uint64_t malformedCount = 0, missingContent = 0, orphanTombstones = 0, duplicateKeys = 0, fileCount = 0;
    bool integrityOk = false, verified = false, activated = false, dryRun = false;
    std::string integrityText, sqliteVersion, dbPath, reportPath;
    double importMs = 0, verifyMs = 0;
    int64_t dbBytes = 0;
    void bad(const std::string& where, const std::string& why) {
        ++malformedCount;
        if (malformed.size() < 200) malformed.push_back(where + ": " + why);
    }
};

inline void fsyncPath(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd >= 0) { ::fsync(fd); ::close(fd); }
}

// Reads line by line; torn=true if the last line does not end in '\n' (may be half written). false if the file is missing.
inline bool forLines(const std::string& path, const std::function<void(std::string&, uint64_t, bool)>& fn) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string line;
    uint64_t no = 0;
    while (std::getline(in, line)) {
        ++no;
        const bool torn = in.eof();   // if getline hit eof the last line had no '\n'
        if (!line.empty() && line.back() == '\r') line.pop_back();
        fn(line, no, torn);
    }
    return true;
}

inline std::string stamp() {
    char b[32];
    const std::time_t t = std::time(nullptr);
    std::strftime(b, sizeof b, "%Y%m%d-%H%M%S", std::gmtime(&t));
    return b;
}

inline void removeDb(const std::string& base) {
    std::error_code ec;
    for (const char* x : {"", "-wal", "-shm"}) fs::remove(base + x, ec);
}

// ---------------------------------------------------------------------------------------------- DB side digests
// Digests the database (original text, deleted records included) in the SAME form as the source.
inline bool digestDb(SqliteStore& db, Report& R, std::string& err) {
    sq::Stmt s;
    if (!s.prepare(db.db(), "SELECT conv,id,user_id,ts_ms,user_name,to_name,file_id,file_size,file_name,deleted,text FROM messages")) {
        err = db.db().error();
        return false;
    }
    Digest all;
    while (s.step() == SQLITE_ROW) {
        proto::ChatEntry e;
        const std::string conv = s.colText(0);
        e.messageId = s.colU64(1); e.userId = uint32_t(s.colU64(2)); e.timestampMs = s.colU64(3);
        e.userName = s.colText(4); e.toName = s.colText(5); e.fileId = s.colU64(6); e.fileSize = s.colU64(7);
        e.fileName = s.colText(8); e.text = s.colText(10);
        const std::string r = msgRow(conv, e, s.colI64(9) != 0);
        all.add(r);
        R.dst["messages/" + conv].add(r);
    }
    R.dst["messages"] = all;
    auto simple = [&](const char* name, const char* sql, int cols) {
        sq::Stmt q;
        if (!q.prepare(db.db(), sql)) { err = db.db().error(); return false; }
        Digest d;
        while (q.step() == SQLITE_ROW) {
            std::string r;
            for (int c = 0; c < cols; ++c) { r += q.colText(c); r += '\x1f'; }
            d.add(r);
        }
        R.dst[name] = d;
        return true;
    };
    return simple("channels", "SELECT id,name,color,icon FROM channels", 4) &&
           simple("accounts", "SELECT lname,id,name,device_hash,created_ms,last_seen_ms FROM accounts", 6) &&
           simple("profiles", "SELECT lname,display,avatar,banner FROM profiles", 4) &&
           simple("reads", "SELECT conv,lname,msg_id FROM reads", 3) &&
           simple("files", "SELECT id,size,name,uploader,ts_ms,channel_id,dm_a,dm_b FROM files", 8) &&
           simple("dm_threads", "SELECT a,b,last_ts FROM dm_threads", 3);
}

inline bool compare(const Report& R, std::string& err) {
    for (const auto& [k, d] : R.src) {
        auto it = R.dst.find(k);
        if (it == R.dst.end() || !(it->second == d)) {
            err = "verification mismatch: " + k + " source " + d.str() + " / target " + (it == R.dst.end() ? "none" : it->second.str());
            return false;
        }
    }
    for (const auto& [k, d] : R.dst)
        if (!R.src.count(k) && d.n != 0) { err = "verification mismatch: extra in target: " + k; return false; }
    return true;
}

// ---------------------------------------------------------------------------------------------- JSON rapor
inline std::string jsonEsc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}
inline std::string toJson(const Report& R) {
    std::ostringstream o;
    o << "{\n  \"dry_run\": " << (R.dryRun ? "true" : "false") << ",\n  \"activated\": " << (R.activated ? "true" : "false")
      << ",\n  \"verified\": " << (R.verified ? "true" : "false") << ",\n  \"sqlite\": \"" << jsonEsc(R.sqliteVersion)
      << "\",\n  \"integrity\": \"" << jsonEsc(R.integrityText) << "\",\n  \"import_ms\": " << R.importMs
      << ",\n  \"verify_ms\": " << R.verifyMs << ",\n  \"db_bytes\": " << R.dbBytes
      << ",\n  \"malformed_count\": " << R.malformedCount << ",\n  \"missing_file_content\": " << R.missingContent
      << ",\n  \"orphan_tombstones\": " << R.orphanTombstones << ",\n  \"duplicate_keys\": " << R.duplicateKeys
      << ",\n  \"malformed\": [";
    for (size_t i = 0; i < R.malformed.size(); ++i) o << (i ? "," : "") << "\n    \"" << jsonEsc(R.malformed[i]) << "\"";
    o << "\n  ],\n  \"tables\": {";
    bool first = true;
    for (const auto& [k, d] : R.src) {
        if (k.rfind("messages/", 0) == 0) continue;   // digests per conversation separately
        auto it = R.dst.find(k);
        o << (first ? "" : ",") << "\n    \"" << k << "\": {\"source\": \"" << d.str() << "\", \"target\": \""
          << (it == R.dst.end() ? "none" : it->second.str()) << "\"}";
        first = false;
    }
    o << "\n  },\n  \"conversations\": " << std::count_if(R.src.begin(), R.src.end(), [](const auto& kv) { return kv.first.rfind("messages/", 0) == 0; })
      << "\n}\n";
    return o.str();
}

// ---------------------------------------------------------------------------------------------- MIGRATION
// The caller must hold the Storage directory lock. true = (dry run) verification passed / (real run) activated.
inline bool run(const std::string& dir, bool dryRun, bool allowMalformed, Report& R, std::string& err) {
    namespace chr = std::chrono;
    const auto t0 = chr::steady_clock::now();
    R.dryRun = dryRun;
    R.sqliteVersion = SqliteStore::versionString();
    if (Storage::readOwner(dir) == "sqlite") { err = "the data directory is already migrated to SQLite (STORAGE_OWNER=sqlite)"; return false; }

    const std::string finalDb = dir + "/sona.db";
    const std::string tmpDb = dir + (dryRun ? "/sona.db.dryrun" : "/sona.db.migrating");
    removeDb(tmpDb);                          // leftover of an earlier partial attempt
    if (!dryRun) removeDb(finalDb);           // the owner is NOT sqlite: an old/half sona.db is not valid data (the source files are authoritative)
    R.dbPath = dryRun ? tmpDb : finalDb;

    {
        SqliteStore db;
        if (!db.open(tmpDb, err)) return false;
        sq::Tx tx(db.db());
        if (!tx.ok()) { err = "could not start a transaction: " + db.db().error(); return false; }
        auto fail = [&](const std::string& what) { err = what + ": " + db.db().error(); return false; };

        // ---- odalar
        {
            std::map<uint32_t, proto::Channel> chs;
            const std::string f = dir + "/channels.txt";
            forLines(f, [&](std::string& line, uint64_t no, bool) {
                if (line.empty()) return;
                const auto tab = line.find('\t');
                proto::Channel c;
                if (tab == std::string::npos) { R.bad("channels.txt:" + std::to_string(no), "no tab"); return; }
                try { c.id = uint32_t(std::stoul(line.substr(0, tab))); } catch (...) { R.bad("channels.txt:" + std::to_string(no), "room id is not a number"); return; }
                std::string rest = line.substr(tab + 1);
                const auto t2 = rest.find('\t');
                c.name = rest.substr(0, t2);
                if (t2 != std::string::npos) {
                    rest = rest.substr(t2 + 1);
                    const auto t3 = rest.find('\t');
                    try { c.color = uint32_t(std::stoul(rest.substr(0, t3), nullptr, 16)); } catch (...) { c.color = 0; }
                    if (t3 != std::string::npos) c.icon = rest.substr(t3 + 1);
                }
                if (!c.id || c.name.empty()) { R.bad("channels.txt:" + std::to_string(no), "room id is 0 or the name is empty"); return; }
                if (chs.count(c.id)) ++R.duplicateKeys;
                chs[c.id] = c;
            });
            for (const auto& [id, c] : chs) {
                if (!db.saveChannel(c)) return fail("oda eklenemedi");
                R.src["channels"].add(row({std::to_string(c.id), c.name, std::to_string(c.color), c.icon}));
            }
        }
        // ---- hesaplar
        {
            std::map<std::string, Account> accs;
            forLines(dir + "/accounts.tsv", [&](std::string& line, uint64_t no, bool) {
                if (line.empty()) return;
                const auto f = Storage::split(line, 6);
                const std::string w = "accounts.tsv:" + std::to_string(no);
                if (f.size() < 4) { R.bad(w, "fewer than 4 fields"); return; }
                Account a;
                try {
                    a.id = uint32_t(std::stoul(f[1]));
                    if (f.size() >= 5) a.createdMs = std::stoull(f[4]);
                    if (f.size() >= 6) a.lastSeenMs = std::stoull(f[5]);
                } catch (...) { R.bad(w, "invalid numeric field"); return; }
                a.name = f[2];
                a.deviceHash = f[3];
                if (!a.id || f[0].empty()) { R.bad(w, "id is 0 or the name is empty"); return; }
                if (accs.count(f[0])) ++R.duplicateKeys;
                accs[f[0]] = a;
            });
            for (const auto& [l, a] : accs) {
                if (!db.saveAccount(l, a)) return fail("hesap eklenemedi (yinelenen kimlik?)");
                R.src["accounts"].add(row({l, std::to_string(a.id), cleanField(a.name), a.deviceHash, std::to_string(a.createdMs), std::to_string(a.lastSeenMs)}));
            }
        }
        // ---- profiller
        {
            std::map<std::string, std::pair<std::string, Profile>> profs;
            forLines(dir + "/profiles.tsv", [&](std::string& line, uint64_t no, bool) {
                if (line.empty()) return;
                const auto f = Storage::split(line, 4);
                if (f.size() < 4) { R.bad("profiles.tsv:" + std::to_string(no), "fewer than 4 fields"); return; }
                if (profs.count(f[0])) ++R.duplicateKeys;
                profs[f[0]] = {f[1], Profile{f[2], f[3]}};
            });
            for (const auto& [l, v] : profs) {
                if (!db.saveProfile(l, v.first, v.second)) return fail("profil eklenemedi");
                R.src["profiles"].add(row({l, v.first, v.second.avatar, v.second.banner}));
            }
        }
        // ---- okundu
        {
            std::map<std::pair<std::string, std::string>, uint64_t> rd;
            forLines(dir + "/reads.tsv", [&](std::string& line, uint64_t no, bool) {
                if (line.empty()) return;
                const auto t1 = line.find('\t');
                const auto t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
                if (t2 == std::string::npos) { R.bad("reads.tsv:" + std::to_string(no), "fewer than 3 fields"); return; }
                try {
                    const auto key = std::make_pair(line.substr(0, t1), line.substr(t1 + 1, t2 - t1 - 1));
                    if (rd.count(key)) ++R.duplicateKeys;
                    rd[key] = std::stoull(line.substr(t2 + 1));
                } catch (...) { R.bad("reads.tsv:" + std::to_string(no), "message number is not a number"); }
            });
            for (const auto& [k, id] : rd) {
                if (!db.upsertReadRaw(k.first, k.second, id)) return fail("okundu eklenemedi");
                R.src["reads"].add(row({k.first, k.second, std::to_string(id)}));
            }
        }
        // ---- file index (content stays in files)
        {
            std::map<uint64_t, StoredFile> fl;
            forLines(dir + "/files/index.tsv", [&](std::string& line, uint64_t no, bool) {
                if (line.empty()) return;
                const auto f = Storage::split(line, 8);
                if (f.size() < 8) { R.bad("files/index.tsv:" + std::to_string(no), "fewer than 8 fields"); return; }
                StoredFile s;
                try {
                    s.id = std::stoull(f[0]); s.size = std::stoull(f[1]); s.ts = std::stoull(f[4]); s.channelId = uint32_t(std::stoul(f[5]));
                } catch (...) { R.bad("files/index.tsv:" + std::to_string(no), "invalid numeric field"); return; }
                s.name = f[2]; s.uploader = f[3]; s.dmA = f[6]; s.dmB = f[7];
                std::error_code ec;
                if (!fs::exists(dir + "/files/" + std::to_string(s.id) + ".bin", ec)) ++R.missingContent;   // skipped at run time today too; the line is kept
                if (fl.count(s.id)) ++R.duplicateKeys;
                fl[s.id] = s;
            });
            for (const auto& [id, s] : fl) {
                if (!db.saveFile(s)) return fail("could not add the file row");
                R.src["files"].add(row({std::to_string(s.id), std::to_string(s.size), cleanField(s.name), cleanField(s.uploader),
                                        std::to_string(s.ts), std::to_string(s.channelId), s.dmA, s.dmB}));
            }
        }
        // ---- messages: history/<ch>.log and dm/<hexA>__<hexB>.log (the ORIGINAL text of deleted records is kept)
        std::unordered_set<uint64_t> seen;
        auto importLog = [&](const std::string& path, const std::string& label, const std::string& conv, const std::string& dmA, const std::string& dmB) -> bool {
            std::unordered_set<uint64_t> tomb;
            const bool exists = forLines(path, [&](std::string& line, uint64_t no, bool) {
                if (line.compare(0, 5, "#DEL\t") == 0) {
                    try { tomb.insert(std::stoull(line.substr(5))); }
                    catch (...) { R.bad(label + ":" + std::to_string(no), "invalid id in a deletion record"); }
                }
            });
            if (!exists) return true;
            uint64_t matched = 0, maxTs = 0;
            bool ok = true;
            forLines(path, [&](std::string& line, uint64_t no, bool torn) {
                if (!ok || line.empty() || line[0] == '#') return;
                proto::ChatEntry e;
                if (!Storage::parseLine(line, e)) {
                    R.bad(label + ":" + std::to_string(no), torn ? "half written last line" : "cannot parse the message line");
                    return;
                }
                const bool del = tomb.count(e.messageId) != 0;
                if (del) ++matched;
                if (!seen.insert(e.messageId).second) { err = "duplicate message id " + std::to_string(e.messageId) + " (" + label + ":" + std::to_string(no) + ")"; ok = false; return; }
                if (!db.insertMessageRaw(conv, e, del)) { err = std::string("mesaj eklenemedi (") + label + ":" + std::to_string(no) + "): " + db.db().error(); ok = false; return; }
                const std::string r = msgRow(conv, e, del);
                R.src["messages"].add(r);
                R.src["messages/" + conv].add(r);
                maxTs = std::max(maxTs, e.timestampMs);
            });
            if (!ok) return false;
            R.orphanTombstones += tomb.size() - std::min<uint64_t>(tomb.size(), matched);
            ++R.fileCount;
            if (!dmA.empty()) {
                if (!db.upsertThreadRaw(dmA, dmB, maxTs)) { err = "could not add the DM thread: " + db.db().error(); return false; }
                R.src["dm_threads"].add(row({std::min(dmA, dmB), std::max(dmA, dmB), std::to_string(maxTs)}));
            }
            return true;
        };
        std::error_code ec;
        for (const auto& ent : fs::directory_iterator(dir + "/history", ec)) {
            const std::string name = ent.path().filename().string();
            if (ent.path().extension() != ".log") continue;
            const std::string stem = ent.path().stem().string();
            if (stem.empty() || !std::all_of(stem.begin(), stem.end(), [](unsigned char c) { return std::isdigit(c); })) {
                R.bad("history/" + name, "file name is not a room id");
                continue;
            }
            if (!importLog(ent.path().string(), "history/" + name, SqliteStore::convCh(uint32_t(std::stoul(stem))), "", "")) return false;
        }
        for (const auto& ent : fs::directory_iterator(dir + "/dm", ec)) {
            const std::string name = ent.path().filename().string();
            if (ent.path().extension() != ".log") continue;
            const std::string stem = ent.path().stem().string();
            const auto sep = stem.find("__");
            std::string la, lb;
            bool okName = sep != std::string::npos && sep % 2 == 0 && (stem.size() - sep - 2) % 2 == 0;
            if (okName) {
                for (size_t i = 0; i < stem.size(); ++i)
                    if (i != sep && i != sep + 1 && !std::isxdigit((unsigned char)stem[i])) okName = false;
            }
            if (!okName) { R.bad("dm/" + name, "file name is not <hex>__<hex>"); continue; }
            la = hexDecode(stem.substr(0, sep));
            lb = hexDecode(stem.substr(sep + 2));
            if (!importLog(ent.path().string(), "dm/" + name, SqliteStore::convDm(la, lb), std::min(la, lb), std::max(la, lb))) return false;
        }
        if (R.malformedCount && !allowMalformed) {
            err = std::to_string(R.malformedCount) + " damaged or incomplete source records found; they are not skipped silently. Inspect them or pass --allow-malformed";
            return false;   // ROLLBACK when Tx leaves scope
        }
        if (!tx.commit()) { err = "COMMIT failed: " + db.db().error(); return false; }
        if (!db.close()) { err = "the database did not close cleanly"; return false; }
    }
    R.importMs = double(chr::duration_cast<chr::microseconds>(chr::steady_clock::now() - t0).count()) / 1000.0;

    // ---- verification: reopen (real disk state), compare digests, integrity
    const auto t1 = chr::steady_clock::now();
    {
        SqliteStore db;
        if (!db.open(tmpDb, err)) return false;
        if (!digestDb(db, R, err)) return false;
        if (!compare(R, err)) return false;
        R.integrityOk = db.integrityOk(R.integrityText);
        if (!R.integrityOk) { err = "integrity_check/foreign_key_check failed: " + R.integrityText; return false; }
        R.integrityText = "ok";
        if (!db.close()) { err = "the verification connection did not close cleanly"; return false; }
    }
    R.verified = true;
    R.verifyMs = double(chr::duration_cast<chr::microseconds>(chr::steady_clock::now() - t1).count()) / 1000.0;
    std::error_code ec;
    R.dbBytes = int64_t(fs::file_size(tmpDb, ec));

    if (dryRun) { removeDb(tmpDb); return true; }
    // ---- activation: sync the db to disk, rename, sync the directory, THEN the ownership mark
    ::chmod(tmpDb.c_str(), 0600);
    fsyncPath(tmpDb);
    fs::rename(tmpDb, finalDb, ec);
    if (ec) { err = "could not rename sona.db.migrating: " + ec.message(); return false; }
    fsyncPath(dir);
    if (!Storage::writeOwner(dir, "sqlite")) { err = "could not write STORAGE_OWNER"; return false; }
    fsyncPath(dir);
    R.activated = true;
    return true;
}


// ---------------------------------------------------------------------------------------------- BACKUP / RESTORE
// Online Backup API: safe while the server runs. Copying a live .db file is not a backup.
// REFUSED if the target exists (never overwritten). Target mode 0600; integrity_check at the end.
inline bool backup(const std::string& dir, const std::string& dest, std::string& msg, int64_t& bytes) {
    std::error_code ec;
    const std::string src = dir + "/sona.db";
    if (!fs::exists(src, ec)) { msg = "the source sona.db does not exist"; return false; }
    if (fs::exists(dest, ec)) { msg = "the target already exists and is not overwritten: " + dest; return false; }
    const std::string tmp = dest + ".partial";
    removeDb(tmp);
    sq::Db in, out;
    if (!in.open(src, msg, SQLITE_OPEN_READONLY)) return false;
    sqlite3_busy_timeout(in.get(), 5000);
    if (!out.open(tmp, msg)) return false;
    sqlite3_backup* b = sqlite3_backup_init(out.get(), "main", in.get(), "main");
    if (!b) { msg = "backup_init: " + out.error(); removeDb(tmp); return false; }
    int rc;
    do {
        rc = sqlite3_backup_step(b, 256);
        if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) { ::usleep(20000); rc = SQLITE_OK; }
    } while (rc == SQLITE_OK);
    sqlite3_backup_finish(b);
    if (rc != SQLITE_DONE) { msg = "backup failed (code " + std::to_string(rc) + ")"; removeDb(tmp); return false; }
    out.close();
    in.close();
    {   // verify (not opened read-only before switching to WAL: opening SqliteStore checks integrity and version)
        SqliteStore chk;
        if (!chk.open(tmp, msg)) { removeDb(tmp); return false; }
        std::string rep;
        if (!chk.integrityOk(rep)) { msg = "backup integrity check failed: " + rep; chk.close(); removeDb(tmp); return false; }
        chk.close();
    }
    ::chmod(tmp.c_str(), 0600);
    for (const char* x : {"-wal", "-shm"}) fs::remove(tmp + x, ec);
    fsyncPath(tmp);
    fs::rename(tmp, dest, ec);
    if (ec) { msg = "rename failed: " + ec.message(); return false; }
    bytes = int64_t(fs::file_size(dest, ec));
    msg = "ok";
    return true;
}

// With the server STOPPED (the caller holds the directory lock). The current sona.db is not deleted: moved aside as sona.db.onceki-<ts>.
inline bool restore(const std::string& dir, const std::string& from, std::string& msg) {
    std::error_code ec;
    if (!fs::exists(from, ec)) { msg = "the backup file does not exist"; return false; }
    {
        SqliteStore chk;   // checked on a copy of the backup: the original backup is unchanged
        const std::string probe = dir + "/sona.db.restoring";
        removeDb(probe);
        fs::copy_file(from, probe, fs::copy_options::overwrite_existing, ec);
        if (ec) { msg = "could not copy the backup: " + ec.message(); return false; }
        ::chmod(probe.c_str(), 0600);
        if (!chk.open(probe, msg)) { removeDb(probe); return false; }
        std::string rep;
        if (!chk.integrityOk(rep)) { msg = "yedek bozuk: " + rep; chk.close(); removeDb(probe); return false; }
        chk.close();
        for (const char* x : {"-wal", "-shm"}) fs::remove(probe + x, ec);
        fsyncPath(probe);
    }
    const std::string cur = dir + "/sona.db";
    if (fs::exists(cur, ec)) {
        const std::string aside = cur + ".onceki-" + stamp();
        fs::rename(cur, aside, ec);
        if (ec) { msg = "could not set the current sona.db aside: " + ec.message(); return false; }
        for (const char* x : {"-wal", "-shm"})
            if (fs::exists(cur + x, ec)) fs::rename(cur + x, aside + x, ec);
    }
    fs::rename(dir + "/sona.db.restoring", cur, ec);
    if (ec) { msg = "could not rename the restored file: " + ec.message(); return false; }
    fsyncPath(dir);
    if (!Storage::writeOwner(dir, "sqlite")) { msg = "could not write STORAGE_OWNER"; return false; }
    msg = "ok";
    return true;
}

// ---------------------------------------------------------------------------------------------- EXPORT (going back)
// SQLite -> today's flat file format, into a NEW directory. The source db is used read-only. Old binaries can read it.
// Going back to the old files does not include later changes written to SQLite: only what existed at this export.
inline bool exportFiles(const std::string& dir, const std::string& outDir, std::string& err, uint64_t& nMsgs) {
    std::error_code ec;
    if (fs::exists(outDir, ec) && !fs::is_empty(outDir, ec)) { err = "the target directory is not empty: " + outDir; return false; }
    fs::create_directories(outDir, ec);
    if (ec) { err = "could not create the target: " + ec.message(); return false; }
    Storage out(outDir, false);
    if (!out.init(err)) return false;   // prepares the directories (BEFORE the marker: init refuses a marked directory)
    // an interrupted export leaves data missing: while this marker exists no back end starts with the directory (Storage::init)
    { std::ofstream mk(outDir + "/EXPORT_INCOMPLETE"); mk << "the export did not finish; delete the directory and export again\n"; }
    // file contents, profile images, uploads and activity data are copied as they are (except DB and lock)
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        const std::string n = ent.path().filename().string();
        if (n.rfind("sona.db", 0) == 0 || n == ".sona.lock" || n == "STORAGE_OWNER" || n.rfind("migration-report-", 0) == 0) continue;
        // flat file data that may be stale after migration is NOT copied (it is rewritten; copying would duplicate records)
        if (n == "history" || n == "dm" || n == "channels.txt" || n == "accounts.tsv" || n == "profiles.tsv" || n == "reads.tsv" || n == "manifest.json") continue;
        fs::copy(ent.path(), outDir + "/" + n, fs::copy_options::recursive, ec);
        if (ec) { err = "copy failed: " + n + ": " + ec.message(); return false; }
    }
    SqliteStore db;
    if (!db.open(dir + "/sona.db", err)) return false;
    nMsgs = 0;
    {
        sq::Stmt s;
        if (!s.prepare(db.db(), "SELECT conv,id,user_id,ts_ms,user_name,to_name,file_id,file_size,file_name,deleted,text FROM messages ORDER BY id")) {
            err = db.db().error();
            return false;
        }
        while (s.step() == SQLITE_ROW) {
            proto::ChatEntry e;
            const std::string conv = s.colText(0);
            e.messageId = s.colU64(1); e.userId = uint32_t(s.colU64(2)); e.timestampMs = s.colU64(3);
            e.userName = s.colText(4); e.toName = s.colText(5); e.fileId = s.colU64(6); e.fileSize = s.colU64(7);
            e.fileName = s.colText(8); e.text = s.colText(10);
            std::string la, lb, file;
            if (SqliteStore::parseConvDm(conv, la, lb)) file = out.dmFile(la, lb);
            else file = out.channelFile(uint32_t(std::stoul(conv.substr(2))));
            if (!out.append(file, e)) { err = "could not write to the file: " + file; return false; }
            if (s.colI64(9) != 0 && !out.markDeleted(file, e.messageId)) { err = "could not write #DEL"; return false; }
            ++nMsgs;
        }
    }
    uint64_t maxFile = 0;
    {
        std::map<uint32_t, proto::Channel> chs;
        for (auto& c : db.loadChannels()) chs[c.id] = c;
        out.saveChannels(chs);
        out.saveAccounts(db.loadAccounts());
        out.saveProfiles(db.loadProfiles());
        out.saveReads(db.loadReads());
        std::map<uint64_t, StoredFile> fl;
        for (auto& [id, f] : db.loadFiles()) fl[id] = f;
        out.saveFiles(fl);
    }
    (void)maxFile;
    db.close();
    if (!Storage::writeOwner(outDir, "file")) { err = "could not write STORAGE_OWNER"; return false; }
    fsyncPath(outDir);
    fs::remove(outDir + "/EXPORT_INCOMPLETE", ec);
    return true;
}

}  // namespace migrate
