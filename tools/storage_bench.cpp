// Storage benchmark (in process, single thread — same condition as the server network loop).
// Build (Linux):  g++ -std=c++20 -O2 -I common -I server/src tools/storage_bench.cpp -o storage_bench
// Use: storage_bench <backend:file> <data_dir> <hotRoom> <dmA> <dmB> <heavyUser> <largestMsgNo> [repeat]
// The data directory must be a WORKING COPY (writes/deletes change it). Output: JSON lines.
// NO REAL DATA USED: works with tools/storage_gen.py output.
#include <sys/resource.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Storage.h"

using Clock = std::chrono::steady_clock;

static double nowUs() {
    return std::chrono::duration<double, std::micro>(Clock::now().time_since_epoch()).count();
}

static long procKb(const char* key) {
    std::ifstream f("/proc/self/status");
    std::string l;
    while (std::getline(f, l))
        if (l.rfind(key, 0) == 0) return std::strtol(l.c_str() + std::string(key).size(), nullptr, 10);
    return -1;
}

static void ioBytes(unsigned long long& r, unsigned long long& w) {
    r = w = 0;
    std::ifstream f("/proc/self/io");
    std::string k;
    unsigned long long v;
    while (f >> k >> v) {
        if (k == "read_bytes:") r = v;
        if (k == "write_bytes:") w = v;
    }
}

struct Stat {
    std::vector<double> us;
    void add(double v) { us.push_back(v); }
    double pct(double q) {
        if (us.empty()) return 0;
        std::sort(us.begin(), us.end());
        return us[size_t(q * double(us.size() - 1))];
    }
};

static void report(const char* backend, const char* op, Stat& s, size_t units = 0) {
    std::printf("{\"backend\":\"%s\",\"op\":\"%s\",\"n\":%zu,\"p50_us\":%.1f,\"p95_us\":%.1f,\"p99_us\":%.1f,\"max_us\":%.1f,\"units\":%zu}\n",
                backend, op, s.us.size(), s.pct(0.5), s.pct(0.95), s.pct(0.99), s.pct(1.0), units);
    std::fflush(stdout);
}

// Common interface: to apply the same workload to every backend (in this tool only)
struct Backend {
    virtual ~Backend() = default;
    virtual const char* name() const = 0;
    virtual void startup(size_t historySize) = 0;
    virtual size_t recent(uint32_t ch, size_t n) = 0;
    virtual size_t pageCh(uint32_t ch, uint64_t before, size_t limit, bool& more) = 0;
    virtual size_t pageDm(const std::string& a, const std::string& b, uint64_t before, size_t limit, bool& more) = 0;
    virtual bool writeCh(uint32_t ch, const proto::ChatEntry& e) = 0;
    virtual bool writeDm(const std::string& a, const std::string& b, const proto::ChatEntry& e) = 0;
    virtual bool delCh(uint32_t ch, uint64_t id) = 0;
    virtual size_t peers(const std::string& lname) = 0;
    virtual void saveReads() = 0;
    virtual void touchAccount(const std::string& lname, uint64_t ms) = 0;
    virtual void touchProfile(const std::string& lname) = 0;
    virtual std::string checkpoint() { return {}; }
    virtual uint64_t maxId() const = 0;
};

struct FileBackend : Backend {
    explicit FileBackend(std::string dir) : st(dir), dir_(dir) {}
    const char* name() const override { return "file"; }
    void startup(size_t historySize) override {
        std::string err;
        st.init(err);
        reads = st.loadReads();
        for (const auto& c : st.loadChannels()) hist[c.id] = st.loadRecent(st.channelFile(c.id), historySize, maxId_);
        std::error_code ec;
        for (const auto& ent : fs::directory_iterator(dir_ + "/dm", ec)) st.loadRecent(ent.path().string(), 1, maxId_);
        profiles = st.loadProfiles();
        accounts = st.loadAccounts();
        uint64_t mf = 0;
        files = st.loadFiles(mf);
    }
    size_t recent(uint32_t ch, size_t n) override { uint64_t m = 0; return st.loadRecent(st.channelFile(ch), n, m).size(); }
    size_t pageCh(uint32_t ch, uint64_t before, size_t limit, bool& more) override {
        return st.loadBefore(st.channelFile(ch), before, limit, more).size();
    }
    size_t pageDm(const std::string& a, const std::string& b, uint64_t before, size_t limit, bool& more) override {
        return st.loadBefore(st.dmFile(a, b), before, limit, more).size();
    }
    bool writeCh(uint32_t ch, const proto::ChatEntry& e) override { return st.append(st.channelFile(ch), e); }
    bool writeDm(const std::string& a, const std::string& b, const proto::ChatEntry& e) override {
        return st.append(st.dmFile(a, b), e);
    }
    bool delCh(uint32_t ch, uint64_t id) override {
        proto::ChatEntry e;
        const auto f = st.channelFile(ch);
        if (!st.findEntry(f, id, e)) return false;
        return st.markDeleted(f, id);
    }
    size_t peers(const std::string& lname) override { return st.dmPeers(lname).size(); }
    void saveReads() override { st.saveReads(reads); }
    void touchAccount(const std::string& l, uint64_t ms) override {
        auto it = accounts.find(l);
        if (it != accounts.end()) it->second.lastSeenMs = ms;
        st.saveAccounts(accounts);
    }
    void touchProfile(const std::string& l) override {
        auto it = profiles.find(l);
        if (it != profiles.end()) it->second.second.avatar = "preset:" + std::to_string(rand() % 8);
        st.saveProfiles(profiles);
    }
    uint64_t maxId() const override { return maxId_; }

    Storage st;
    std::string dir_;
    uint64_t maxId_ = 0;
    std::map<uint32_t, std::deque<proto::ChatEntry>> hist;
    Storage::ReadMap reads;
    std::map<std::string, std::pair<std::string, Profile>> profiles;
    std::map<std::string, Account> accounts;
    std::map<uint64_t, StoredFile> files;
};

#ifdef SONA_BENCH_SQLITE
#include "SqliteStore.h"

// SQLite backend: data is first IMPORTED from the file format (time also reported; migration prototype),
// then "startup" measures the SQLite equivalent of the real server start (open + load cache).
struct SqliteBackend : Backend {
    explicit SqliteBackend(std::string dir) : dir_(dir) {}
    const char* name() const override { return "sqlite"; }

    static std::string unhexS(const std::string& h) {
        std::string o;
        for (size_t i = 0; i + 1 < h.size(); i += 2) o += char(std::stoi(h.substr(i, 2), nullptr, 16));
        return o;
    }

    // Imports the file data in one transaction. A whole conversation is held in memory (prototype; the real
    // migration tool reads in a stream and keeps the original text of deleted messages).
    double importFiles() {
        const double t0 = nowUs();
        Storage st(dir_);
        std::string err;
        st.init(err);
        if (!db.open(dir_ + "/sona.db", err)) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(1); }
        sq::Tx tx(db.db());
        for (const auto& c : st.loadChannels()) db.saveChannel(c);
        for (const auto& [l, a] : st.loadAccounts()) db.saveAccount(l, a);
        for (const auto& [l, p] : st.loadProfiles()) db.saveProfile(l, p.first, p.second);
        uint64_t mf = 0;
        for (const auto& [id, f] : st.loadFiles(mf)) db.saveFile(f);
        uint64_t dummy = 0;
        for (const auto& c : st.loadChannels())
            for (const auto& e : st.loadRecent(st.channelFile(c.id), SIZE_MAX, dummy))
                db.insertMessageRaw(SqliteStore::convCh(c.id), e, e.deleted != 0);
        std::error_code ec;
        for (const auto& ent : fs::directory_iterator(dir_ + "/dm", ec)) {
            const std::string fn = ent.path().stem().string();
            const auto sep = fn.find("__");
            const std::string la = unhexS(fn.substr(0, sep)), lb = unhexS(fn.substr(sep + 2));
            for (const auto& e : st.loadRecent(ent.path().string(), SIZE_MAX, dummy)) {
                db.insertMessageRaw(SqliteStore::convDm(la, lb), e, e.deleted != 0);
                db.upsertThreadRaw(la, lb, e.timestampMs);
            }
        }
        if (!tx.commit()) { std::fprintf(stderr, "import commit: %s\n", db.db().error().c_str()); std::exit(1); }
        std::vector<SqliteStore::ReadRow> rows;
        for (const auto& [k, m] : st.loadReads())
            for (const auto& [l, id] : m) rows.push_back({k, l, id});
        db.saveReads(rows);
        int a = 0, b = 0;
        db.checkpoint(SQLITE_CHECKPOINT_TRUNCATE, a, b);
        return nowUs() - t0;
    }

    void startup(size_t historySize) override {
        std::string err;
        if (!db.db()) {   // if import used a separate connection measure the real start: close-reopen
            if (!db.open(dir_ + "/sona.db", err)) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(1); }
        } else {
            db.close();
            if (!db.open(dir_ + "/sona.db", err)) { std::fprintf(stderr, "%s\n", err.c_str()); std::exit(1); }
        }
        for (const auto& c : db.loadChannels()) hist[c.id] = db.loadRecent(SqliteStore::convCh(c.id), historySize, maxId_);
        maxId_ = std::max(maxId_, db.maxMessageId());
        reads = db.loadReads();
        profiles = db.loadProfiles();
        accounts = db.loadAccounts();
        files = db.loadFiles();
    }
    size_t recent(uint32_t ch, size_t n) override { uint64_t m = 0; return db.loadRecent(SqliteStore::convCh(ch), n, m).size(); }
    size_t pageCh(uint32_t ch, uint64_t before, size_t limit, bool& more) override {
        return db.loadBefore(SqliteStore::convCh(ch), before, limit, more).size();
    }
    size_t pageDm(const std::string& a, const std::string& b, uint64_t before, size_t limit, bool& more) override {
        return db.loadBefore(SqliteStore::convDm(a, b), before, limit, more).size();
    }
    bool writeCh(uint32_t ch, const proto::ChatEntry& e) override { return db.appendMessage(SqliteStore::convCh(ch), e); }
    bool writeDm(const std::string& a, const std::string& b, const proto::ChatEntry& e) override {
        return db.appendMessage(SqliteStore::convDm(a, b), e, a, b);
    }
    bool delCh(uint32_t ch, uint64_t id) override {
        proto::ChatEntry e;
        if (!db.findEntry(SqliteStore::convCh(ch), id, e)) return false;
        return db.markDeleted(id);
    }
    size_t peers(const std::string& lname) override { return db.dmPeers(lname).size(); }
    void saveReads() override {   // only DIRTY rows (the server writes changed ones every 5 s): 25 rows
        std::vector<SqliteStore::ReadRow> rows;
        for (const auto& [k, m] : reads)
            for (const auto& [l, id] : m) { if (rows.size() < 25) rows.push_back({k, l, id}); }
        db.saveReads(rows);
    }
    void touchAccount(const std::string& l, uint64_t ms) override {
        auto it = accounts.find(l);
        if (it == accounts.end()) return;
        it->second.lastSeenMs = ms;
        db.saveAccount(l, it->second);   // single row (the file backend rewrites the whole file)
    }
    void touchProfile(const std::string& l) override {
        auto it = profiles.find(l);
        if (it == profiles.end()) return;
        it->second.second.avatar = "preset:" + std::to_string(rand() % 8);
        db.saveProfile(l, it->second.first, it->second.second);
    }
    std::string checkpoint() override {   // PASSIVE: does not wait for writer/reader; return: JSON fragment
        int log = 0, done = 0;
        const bool ok = db.checkpoint(SQLITE_CHECKPOINT_PASSIVE, log, done);
        char buf[160];
        std::snprintf(buf, sizeof buf, "\"ok\":%d,\"wal_frames\":%d,\"checkpointed\":%d,\"wal_bytes\":%lld", ok ? 1 : 0, log,
                      done, (long long)db.walBytes());
        return buf;
    }
    uint64_t maxId() const override { return maxId_; }

    SqliteStore db;
    std::string dir_;
    uint64_t maxId_ = 0;
    std::map<uint32_t, std::deque<proto::ChatEntry>> hist;
    Storage::ReadMap reads;
    std::map<std::string, std::pair<std::string, Profile>> profiles;
    std::map<std::string, Account> accounts;
    std::map<uint64_t, StoredFile> files;
};
#endif

int main(int argc, char** argv) {
    if (argc < 8) {
        std::fprintf(stderr, "usage: %s <file|sqlite> <folder> <hotRoom> <dmA> <dmB> <heavyUser> <largestMessageNo> [repeats]\n", argv[0]);
        return 2;
    }
    const std::string kind = argv[1], dir = argv[2], dmA = argv[4], dmB = argv[5], heavy = argv[6];
    const uint32_t hot = uint32_t(std::atoi(argv[3]));
    const uint64_t topId = std::strtoull(argv[7], nullptr, 10);
    const int reps = argc > 8 ? std::atoi(argv[8]) : 20;
    auto lower = [](std::string s) { for (auto& c : s) c = char(std::tolower((unsigned char)c)); return s; };

    std::unique_ptr<Backend> b;
    if (kind == "file") b = std::make_unique<FileBackend>(dir);
#ifdef SONA_BENCH_SQLITE
    else if (kind == "sqlite-import") {   // separate process: so memory measurement is not affected by the import
        SqliteBackend sb(dir);
        Stat s;
        s.add(sb.importFiles());
        report("sqlite", "import_from_files", s);
        std::printf("{\"backend\":\"sqlite\",\"op\":\"sqlite_version\",\"value\":\"%s\"}\n", SqliteStore::versionString().c_str());
        std::printf("{\"backend\":\"sqlite\",\"op\":\"import_rss_peak_kb\",\"value\":%ld}\n", procKb("VmHWM:"));
        return 0;
    }
    else if (kind == "sqlite") b = std::make_unique<SqliteBackend>(dir);
#endif
    if (!b) { std::fprintf(stderr, "bilinmeyen backend: %s\n", kind.c_str()); return 2; }
    const char* nm = b->name();
    const std::string a = lower(dmA), c = lower(dmB), hv = lower(heavy);

    unsigned long long r0, w0, r1, w1;
    ioBytes(r0, w0);
    rusage ru0{};
    getrusage(RUSAGE_SELF, &ru0);

    // 1) startup (equivalent of data loading in Server::start)
    {
        Stat s;
        const double t0 = nowUs();
        b->startup(200);
        s.add(nowUs() - t0);
        report(nm, "startup", s);
    }
    std::printf("{\"backend\":\"%s\",\"op\":\"rss_after_startup_kb\",\"value\":%ld}\n", nm, procKb("VmRSS:"));

    const uint64_t maxId = std::max(b->maxId(), topId);
    auto timed = [&](const char* op, int n, const std::function<size_t(int)>& fn) {
        Stat s;
        size_t units = 0;
        for (int i = 0; i < n; ++i) {
            const double t0 = nowUs();
            units += fn(i);
            s.add(nowUs() - t0);
        }
        report(nm, op, s, units);
    };

    // 2) okuma
    timed("recent200", reps, [&](int) { return b->recent(hot, 200); });
    bool more = false;
    timed("page_head", reps, [&](int) { return b->pageCh(hot, maxId + 1, 100, more); });     // newest page (disk)
    timed("page_mid", reps, [&](int) { return b->pageCh(hot, maxId / 2, 100, more); });
    timed("page_oldest", reps, [&](int) { return b->pageCh(hot, 200, 100, more); });
    timed("dm_page_head", reps, [&](int) { return b->pageDm(a, c, 0, 100, more); });
    timed("dm_page_mid", reps, [&](int) { return b->pageDm(a, c, maxId / 2, 100, more); });
    timed("dm_peers_heavy", reps, [&](int) { return b->peers(hv); });

    // 3) yazma
    uint64_t id = maxId + 1;
    auto mk = [&](int i) {
        proto::ChatEntry e;
        e.messageId = id++;
        e.userId = 1 + uint32_t(i % 100);
        e.timestampMs = 1800000000000ull + uint64_t(i);
        e.userName = "Kullanici0001";
        e.text = "Merhaba dünya, bu bir ölçüm mesajıdır — ğüşiöç 👍 satır " + std::to_string(i);
        e.channelId = hot;
        return e;
    };
    timed("write_channel", 5000, [&](int i) { return size_t(b->writeCh(hot, mk(i))); });
    timed("write_dm", 1000, [&](int i) { auto e = mk(i); e.toName = dmB; return size_t(b->writeDm(a, c, e)); });
    timed("delete_message", 100, [&](int i) { return size_t(b->delCh(hot, maxId - uint64_t(i) * 7)); });

    // 4) meta updates (account on every login; read every 5 s; profile rarely)
    timed("account_touch", 50, [&](int i) { b->touchAccount(hv, 1800000000000ull + uint64_t(i)); return size_t(1); });
    timed("reads_save", 50, [&](int) { b->saveReads(); return size_t(1); });
    timed("profile_save", 50, [&](int) { b->touchProfile(hv); return size_t(1); });
    {   // checkpoint of accumulated WAL at once (after 6000 writes) — the stall that would occur if done on the network loop
        Stat s;
        const double t0 = nowUs();
        const std::string note = b->checkpoint();
        s.add(nowUs() - t0);
        if (!note.empty()) {
            report(nm, "checkpoint_backlog", s);
            std::printf("{\"backend\":\"%s\",\"op\":\"checkpoint_backlog_info\",%s}\n", nm, note.c_str());
        }
    }
    {   // frequent small checkpoint: PASSIVE every 500 writes (≈1250 frames ≈ 5 MB)
        Stat ws, cs;
        std::string note;
        for (int round = 0; round < 10; ++round) {
            for (int i = 0; i < 500; ++i) {
                const auto e = mk(round * 500 + i);
                const double t0 = nowUs();
                b->writeCh(hot, e);
                ws.add(nowUs() - t0);
            }
            const double t1 = nowUs();
            note = b->checkpoint();
            if (!note.empty()) cs.add(nowUs() - t1);
        }
        if (!note.empty()) {
            report(nm, "write_with_ckpt500", ws);
            report(nm, "checkpoint_every500", cs);
            std::printf("{\"backend\":\"%s\",\"op\":\"checkpoint_every500_info\",%s}\n", nm, note.c_str());
        }
    }

    rusage ru1{};
    getrusage(RUSAGE_SELF, &ru1);
    ioBytes(r1, w1);
    auto tv = [](const timeval& t) { return double(t.tv_sec) + double(t.tv_usec) / 1e6; };
    std::printf("{\"backend\":\"%s\",\"op\":\"totals\",\"cpu_user_s\":%.3f,\"cpu_sys_s\":%.3f,\"rss_peak_kb\":%ld,\"io_read_b\":%llu,\"io_write_b\":%llu}\n",
                nm, tv(ru1.ru_utime) - tv(ru0.ru_utime), tv(ru1.ru_stime) - tv(ru0.ru_stime), procKb("VmHWM:"), r1 - r0, w1 - w0);
    return 0;
}
