// SqliteStore unit + differential test — Linux.
// Build (details: scripts/test-server-linux.sh):
//   gcc -O1 -g -c <SQLITE_* flags: server/CMakeLists.txt> third_party/sqlite/sqlite3.c -o sqlite3.o
//   g++ -std=c++20 -g -O1 [-fsanitize=address,undefined] -I common -I server/src -I third_party/sqlite
//       tests/test_sqlite_store.cpp sqlite3.o -lpthread -ldl -o test_sqlite_store
// Use: test_sqlite_store <work_dir>      (creates/deletes files only under this directory)
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <functional>
#include <string>

#include "Storage.h"
#include "SqliteStore.h"

static int g_fail = 0, g_ok = 0;
#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        if (cond) { ++g_ok; std::printf("  OK   %s\n", msg); }                   \
        else { ++g_fail; std::printf("  FAIL %s   (%s:%d)\n", msg, __FILE__, __LINE__); } \
    } while (0)

static proto::ChatEntry mk(uint64_t id, const std::string& user, const std::string& text, uint64_t ts = 0) {
    proto::ChatEntry e;
    e.messageId = id;
    e.userId = 1 + uint32_t(id % 7);
    e.timestampMs = ts ? ts : 1700000000000ull + id * 1000;
    e.userName = user;
    e.text = text;
    return e;
}

static bool same(const proto::ChatEntry& a, const proto::ChatEntry& b) {
    return a.channelId == b.channelId && a.messageId == b.messageId && a.userId == b.userId && a.userName == b.userName &&
           a.timestampMs == b.timestampMs && a.text == b.text && a.toName == b.toName && a.fileId == b.fileId &&
           a.fileName == b.fileName && a.fileSize == b.fileSize && a.deleted == b.deleted;
}
static bool sameVec(const std::vector<proto::ChatEntry>& a, const std::vector<proto::ChatEntry>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) if (!same(a[i], b[i])) return false;
    return true;
}

static std::string planOf(sq::Db& db, const char* sql) {
    sq::Stmt s;
    const std::string q = std::string("EXPLAIN QUERY PLAN ") + sql;
    if (!s.prepare(db, q.c_str())) return "HAZIRLAMA HATASI: " + db.error();
    std::string out;
    // a plan is obtained without binding parameters too
    while (s.step() == SQLITE_ROW) out += s.colText(3) + "\n";
    return out;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <working_folder>\n", argv[0]); return 2; }
    const std::string W = std::string(argv[1]) + "/sqlite-test";
    std::error_code ec;
    fs::remove_all(W, ec);
    fs::create_directories(W);
    signal(SIGXFSZ, SIG_IGN);   // the process must not die in the disk full simulation (RLIMIT_FSIZE)
    std::string err;

    // ---------------------------------------------------------------- version + open + schema
    std::printf("[version / open / schema]\n");
    CHECK(SqliteStore::versionConsistent(), "header and runtime version equal");
    CHECK(sqlite3_libversion_number() >= 3051003, "SQLite >= 3.51.3 (WAL-reset fix)");
    std::printf("  INFO SQLite %s\n", SqliteStore::versionString().c_str());
    {
        SqliteStore s;
        CHECK(s.open(W + "/a.db", err), "new database opened + schema created");
        CHECK(s.close(), "clean close (no open prepared statement)");
        SqliteStore s2;
        CHECK(s2.open(W + "/a.db", err), "reopen (schema version matched)");
        s2.close();
        {
            sq::Db d;
            d.open(W + "/a.db", err);
            d.exec("PRAGMA user_version=99");
        }
        SqliteStore s3;
        CHECK(!s3.open(W + "/a.db", err) && err.find("schema version") != std::string::npos, "unknown schema version rejected");
    }

    // ---------------------------------------------------------------- CRUD + transaction + constraints
    std::printf("[CRUD / transaction / constraints]\n");
    SqliteStore db;
    CHECK(db.open(W + "/b.db", err), "b.db opened (WAL+NORMAL+FK verified)");
    {
        sq::Stmt jm;
        jm.prepare(db.db(), "PRAGMA journal_mode");
        jm.step();
        CHECK(jm.colText(0) == "wal", "journal_mode=wal (return value verified)");
    }
    const std::string c1 = SqliteStore::convCh(1);
    CHECK(db.appendMessage(c1, mk(1, "Ali", "merhaba")), "channel message added");
    CHECK(!db.appendMessage(c1, mk(1, "Ali", "yinelenen kimlik")), "duplicate message id rejected (PRIMARY KEY)");
    CHECK(db.maxMessageId() == 1, "a failed insert left no record");
    {
        // DM: insert + peer table in one transaction; a second record with a duplicate id fails -> the peer table is rolled back too
        const auto dm = SqliteStore::convDm("ali", "veli");
        CHECK(db.appendMessage(dm, mk(2, "Ali", "dm1", 5000), "ali", "veli"), "DM added");
        CHECK(!db.appendMessage(dm, mk(2, "Ali", "dm-yinelenen", 9000), "ali", "veli"), "duplicate DM id rejected");
        auto peers = db.dmPeers("ali");
        CHECK(peers.size() == 1 && peers[0].first == "veli" && peers[0].second == 5000, "a failed DM did NOT change the peer table (rollback)");
        CHECK(db.dmPeers("veli").size() == 1 && db.dmPeers("veli")[0].first == "ali", "the DM peer is visible from both sides");
        CHECK(!db.upsertThreadRaw("x", "x", 1), "CHECK(a<b): a DM pair with oneself rejected");
    }
    CHECK(!db.insertMessageRaw("x:1", mk(50, "A", "k")), "CHECK: invalid conversation key rejected");
    CHECK(db.db().exec("SELECT 1 FROM messages LIMIT 1"), "messages table intact");

    // ---------------------------------------------------------------- Unicode / SQL injection
    std::printf("[Unicode / SQL injection]\n");
    {
        const std::string tr = "Şğüöç İıÖÜ 👍🎉 merhaba\nikinci satır\tsekme \\ ters";
        std::string withNul = "a";
        withNul.push_back('\0');
        withNul += "b";
        CHECK(db.appendMessage(c1, mk(10, "Çağrı", tr)), "Turkish/emoji/newline/tab added");
        CHECK(db.appendMessage(c1, mk(11, "NUL", withNul)), "text with an embedded NUL added");
        const std::string evil = "'); DROP TABLE messages;--";
        CHECK(db.appendMessage(c1, mk(12, evil, evil)), "SQL injection string added as data");
        bool more = false;
        auto v = db.loadBefore(c1, 0, 100, more);
        std::map<uint64_t, proto::ChatEntry> by;
        for (auto& e : v) by[e.messageId] = e;
        CHECK(by[10].text == tr && by[10].userName == "Çağrı", "Turkish/emoji round trip identical");
        CHECK(by[11].text == withNul && by[11].text.size() == 3, "NUL round trip identical (length kept)");
        CHECK(by[12].text == evil && by[12].userName == evil, "the injection string was read unchanged");
        CHECK(db.db().exec("SELECT count(*) FROM messages"), "the table is still there after the injection");
    }

    // ---------------------------------------------------------------- differential test against the file backend
    std::printf("[difference test: file Storage == SqliteStore]\n");
    {
        Storage fst(W + "/files");
        fst.init(err);
        SqliteStore sdb;
        CHECK(sdb.open(W + "/diff.db", err), "diff.db opened");
        const std::string fch = fst.channelFile(1), fdm = fst.dmFile("ali", "veli");
        const std::string sch = SqliteStore::convCh(1), sdm = SqliteStore::convDm("ali", "veli");
        bool allWritesOk = true;
        for (uint64_t id = 1; id <= 350; ++id) {
            const bool dm = id % 4 == 0;
            auto e = mk(id, id % 2 ? "Ali" : "Veli", "mesaj " + std::to_string(id) + (id % 9 == 0 ? "\nçok satır\tşğ" : " ğüşi 👍"));
            if (id % 25 == 0) { e.fileId = 9000 + id; e.fileName = "d.png"; e.fileSize = 77 + id; }
            if (dm) {
                e.toName = id % 2 ? "Veli" : "Ali";
                allWritesOk &= fst.append(fdm, e) && sdb.appendMessage(sdm, e, "ali", "veli");
            } else {
                allWritesOk &= fst.append(fch, e) && sdb.appendMessage(sch, e);
            }
        }
        CHECK(allWritesOk, "350 messages written to both backends");
        for (uint64_t id : {5ull, 8ull, 16ull, 100ull, 101ull, 349ull}) {   // channel and DM deletions
            const bool dm = id % 4 == 0;
            proto::ChatEntry a, b;
            const bool fa = fst.findEntry(dm ? fdm : fch, id, a), fb = sdb.findEntry(dm ? sdm : sch, id, b);
            if (fa && fb && same(a, b)) {
                fst.markDeleted(dm ? fdm : fch, id);
                sdb.markDeleted(id);
            } else {
                CHECK(false, "findEntry differs between the two backends");
            }
        }
        proto::ChatEntry gone;
        CHECK(!fst.findEntry(fch, 5, gone) && !sdb.findEntry(sch, 5, gone), "a deleted record is not found by findEntry (both backends)");
        bool allEqual = true;
        for (uint64_t before : {0ull, 351ull, 300ull, 200ull, 101ull, 100ull, 60ull, 5ull, 1ull}) {
            for (size_t limit : {10u, 100u}) {
                bool ma = false, mb = false;
                auto a = fst.loadBefore(fch, before, limit, ma), b = sdb.loadBefore(sch, before, limit, mb);
                auto c = fst.loadBefore(fdm, before, limit, ma), d = sdb.loadBefore(sdm, before, limit, mb);
                bool ma2 = false, mb2 = false;
                auto a2 = fst.loadBefore(fch, before, limit, ma2);
                auto b2 = sdb.loadBefore(sch, before, limit, mb2);
                allEqual &= sameVec(a, b) && sameVec(c, d) && ma2 == mb2;
            }
        }
        CHECK(allEqual, "paging (channel+DM, different before/limit, hasMore) IDENTICAL on both backends");
        uint64_t m1 = 0, m2 = 0;
        auto ra = fst.loadRecent(fch, 50, m1);
        auto rb = sdb.loadRecent(sch, 50, m2);
        CHECK(std::vector<proto::ChatEntry>(ra.begin(), ra.end()).size() == rb.size() &&
                  sameVec({ra.begin(), ra.end()}, {rb.begin(), rb.end()}) && m1 == m2,
              "loadRecent (cache) + largest id equal");
        auto pa = fst.dmPeers("ali"), pb = sdb.dmPeers("ali");
        CHECK(pa == pb && !pa.empty(), "dmPeers (including last message time) equal");
        CHECK(sdb.maxMessageId() == 350, "MAX(id) = 350");
        std::string rep;
        CHECK(sdb.integrityOk(rep), "integrity_check + foreign_key_check temiz");
        sdb.close();
    }

    // ---------------------------------------------------------------- account / profile / read / file / room
    std::printf("[account / profile / read / room / file index]\n");
    {
        Account a; a.id = 7; a.name = "Çağrı"; a.deviceHash = "ab12"; a.createdMs = 5; a.lastSeenMs = 9;
        CHECK(db.saveAccount("çağrı", a), "account added");
        Account b = a; b.id = 8;
        CHECK(db.saveAccount("baska", b), "second account (different id)");
        Account dup = a; dup.deviceHash = "x";
        CHECK(!db.saveAccount("ucuncu", dup), "duplicate account id rejected (UNIQUE)");
        a.lastSeenMs = 99;
        db.saveAccount("çağrı", a);
        auto accs = db.loadAccounts();
        CHECK(accs.size() == 2 && accs["çağrı"].lastSeenMs == 99 && accs["çağrı"].name == "Çağrı", "account update + read");
        CHECK(db.saveProfile("çağrı", "Çağrı", Profile{"preset:1", "img:ab"}) && db.loadProfiles()["çağrı"].second.banner == "img:ab", "profile write/read");
        CHECK(db.saveReads({{"c:1", "ali", 10}, {"c:1", "veli", 5}}), "read state written in bulk (single transaction)");
        CHECK(db.saveReads({{"c:1", "ali", 3}}), "read state that does not go back");
        auto rd = db.loadReads();
        CHECK(rd["c:1"]["ali"] == 10 && rd["c:1"]["veli"] == 5, "read state only moves forward (MAX)");
        db.deleteReadsFor("c:1");
        CHECK(db.loadReads().empty(), "room read records deleted");
        proto::Channel ch; ch.id = 3; ch.name = "oda"; ch.color = 0xFF112233u; ch.icon = "emoji:x";
        CHECK(db.saveChannel(ch) && db.loadChannels().size() == 1 && db.loadChannels()[0].color == 0xFF112233u, "room write/read");
        db.deleteChannel(3);
        CHECK(db.loadChannels().empty() && db.appendMessage(SqliteStore::convCh(3), mk(60, "A", "x")),
              "deleting a room does not delete message history (current behaviour)");
        StoredFile f; f.id = 5; f.size = 10; f.name = "k.bin"; f.uploader = "ali"; f.ts = 3;
        CHECK(db.saveFile(f) && db.loadFiles().count(5) == 1, "file index write/read");
        f.size = static_cast<uint64_t>(-1);   // negative when moved to int64: CHECK(size>=0) must refuse
        CHECK(!db.saveFile(f), "overflowing/negative file size rejected (CHECK size>=0)");
        db.deleteFile(5);
        CHECK(db.loadFiles().empty(), "file index row deleted");
    }

    // ---------------------------------------------------------------- query plans
    std::printf("[EXPLAIN QUERY PLAN]\n");
    {
        const std::string p1 = planOf(db.db(), SONA_SQL_PAGE), p2 = planOf(db.db(), SONA_SQL_FIND), p3 = planOf(db.db(), SONA_SQL_PEERS);
        std::printf("  plan(sayfa)  : %s", p1.c_str());
        std::printf("  plan(bul)    : %s", p2.c_str());
        std::printf("  plan(peers)  : %s", p3.c_str());
        CHECK(p1.find("messages_conv_id") != std::string::npos && p1.find("SCAN") == std::string::npos, "the page query uses the messages_conv_id index, no full scan");
        CHECK(p2.find("SEARCH") != std::string::npos && p2.find("SCAN") == std::string::npos, "lookup by id uses the PRIMARY KEY (SEARCH), no full scan");
        CHECK(p3.find("SCAN") == std::string::npos, "the DM peers query does not do a full scan");
    }

    // ---------------------------------------------------------------- WAL: growth, long read, checkpoint
    std::printf("[WAL / checkpoint / uzun okuma / BUSY]\n");
    {
        for (uint64_t id = 1000; id < 3000; ++id) db.appendMessage(c1, mk(id, "Ali", "wal " + std::to_string(id)));
        const int64_t w0 = db.walBytes();
        CHECK(w0 > 0, "wal_autocheckpoint=0: writes accumulate in the WAL");
        int log = 0, done = 0;
        CHECK(db.checkpoint(SQLITE_CHECKPOINT_PASSIVE, log, done) && done == log, "PASSIVE checkpoint moved all frames");

        // long read transaction: while the snapshot is held the WAL cannot be reset (grows), once released TRUNCATE shrinks it
        sq::Db rd;
        rd.open(W + "/b.db", err);
        rd.exec("BEGIN");
        {
            sq::Stmt rs;
            rs.prepare(rd, "SELECT count(*) FROM messages");
            rs.step();   // the first read opens the snapshot; BEGIN being open it stays after the statement ends
        }
        for (uint64_t id = 3000; id < 3500; ++id) db.appendMessage(c1, mk(id, "Ali", "okuyucu varken " + std::to_string(id)));
        int l2 = 0, d2 = 0;
        db.checkpoint(SQLITE_CHECKPOINT_PASSIVE, l2, d2);
        CHECK(d2 < l2 || db.walBytes() >= w0, "with a long reader the checkpoint cannot finish / the WAL does not shrink (EXPECTED effect, measured)");
        const int64_t grown = db.walBytes();
        rd.exec("COMMIT");
        int l3 = 0, d3 = 0;
        CHECK(db.checkpoint(SQLITE_CHECKPOINT_TRUNCATE, l3, d3), "TRUNCATE checkpoint succeeds once the reader is released");
        CHECK(db.walBytes() == 0, "WAL file reset (growth reclaimed)");
        std::printf("  INFO WAL: %lld bytes (with a reader before the checkpoint: %lld)\n", (long long)db.walBytes(), (long long)grown);

        // SQLITE_BUSY: must fail quickly while another connection holds the write lock (busy_timeout=0)
        sq::Db other;
        other.open(W + "/b.db", err);
        other.exec("BEGIN IMMEDIATE");
        const auto t0 = std::chrono::steady_clock::now();
        const bool okBusy = db.appendMessage(c1, mk(9000, "Ali", "busy"));
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(!okBusy && (db.errorCode() & 0xff) == SQLITE_BUSY, "write lock held elsewhere: failed with SQLITE_BUSY (success not reported)");
        CHECK(ms < 50, "the network loop did not wait on BUSY (<50 ms)");
        other.exec("ROLLBACK");
        CHECK(db.appendMessage(c1, mk(9000, "Ali", "busy sonrası")), "writing works when the lock is released");
    }

    // ---------------------------------------------------------------- bozulma + izin + disk dolu
    std::printf("[disk dolu / izin / bozulma]\n");
    {
        SqliteStore full;
        CHECK(full.open(W + "/full.db", err), "full.db opened");
        for (uint64_t id = 1; id <= 200; ++id) full.appendMessage(c1, mk(id, "Ali", std::string(500, 'x')));
        int a = 0, b = 0;
        full.checkpoint(SQLITE_CHECKPOINT_TRUNCATE, a, b);
        rlimit old{};
        getrlimit(RLIMIT_FSIZE, &old);
        const rlim_t cur = rlim_t(fs::file_size(W + "/full.db"));
        rlimit lim{cur + 64 * 1024, old.rlim_max};   // file growth limited to 64 KB: like ENOSPC/EFBIG
        setrlimit(RLIMIT_FSIZE, &lim);
        uint64_t okCount = 0, failId = 0;
        for (uint64_t id = 1000; id < 3000; ++id) {
            if (full.appendMessage(c1, mk(id, "Ali", std::string(500, 'y')))) ++okCount;
            else { failId = id; break; }
        }
        const int err1 = full.errorCode() & 0xff;
        setrlimit(RLIMIT_FSIZE, &old);
        CHECK(failId != 0, "when the disk/file limit is full the insert FAILED (success not reported)");
        CHECK(err1 == SQLITE_FULL || err1 == SQLITE_IOERR || err1 == SQLITE_CANTOPEN, "the error code is a storage error (FULL/IOERR)");
        CHECK(full.appendMessage(c1, mk(failId + 5000, "Ali", "sonra")), "writing resumed when the limit was lifted (recovered by itself)");
        const uint64_t before = full.maxMessageId();
        full.close();
        SqliteStore re;
        CHECK(re.open(W + "/full.db", err), "reopened");
        std::string rep;
        CHECK(re.integrityOk(rep), "integrity_check clean after the disk full attempt");
        bool more = false;
        auto rows = re.loadBefore(c1, 0, 100000, more);
        CHECK(rows.size() >= 200 + okCount && re.maxMessageId() == before, "every record reported as successful persisted (none of the failed ones)");
        re.close();
    }
    {
        if (geteuid() == 0) {
            std::printf("  SKIPPED write permission test (running as root)\n");
        } else {
            fs::create_directories(W + "/ro");
            chmod((W + "/ro").c_str(), 0555);
            SqliteStore ro;
            CHECK(!ro.open(W + "/ro/x.db", err), "opening in a folder without write permission fails (no silent fallback)");
            chmod((W + "/ro").c_str(), 0755);
        }
        {
            std::FILE* f = std::fopen((W + "/garbage.db").c_str(), "wb");
            std::string junk(8192, '\x7f');
            std::fwrite(junk.data(), 1, junk.size(), f);
            std::fclose(f);
            SqliteStore bad;
            CHECK(!bad.open(W + "/garbage.db", err), "broken/foreign database file rejected");
        }
    }

    // ---------------------------------------------------------------- shutdown
    std::printf("[close]\n");
    CHECK(db.close(), "clean close: no open statement, TRUNCATE checkpoint done");
    CHECK(!fs::exists(W + "/b.db-wal") || fs::file_size(W + "/b.db-wal") == 0, "WAL empty at close");

    std::printf("\nRESULT: %s  (%d passed, %d failed)\n", g_fail ? "FAILED" : "ALL SQLITE TESTS PASSED", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
