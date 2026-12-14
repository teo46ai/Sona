#pragma once
// =============================================================================
//  Server administration
//   - AdminStore: administrator accounts (<data>/admins.tsv, 0600). Passwords are hashed with scrypt (N=2^15, r=8, p=1,
//     16-byte random salt); no plain text is stored. The first account is created from a terminal only (--admin-add).
//     scrypt (EVP_PBE_scrypt in OpenSSL 3.0) was chosen: Argon2id needs OpenSSL ≥ 3.2, which 22.04 does not have.
//   - AuditLog: bounded audit log (<data>/audit.log, rotates at 512 KB; no password/token/DM content).
//   - ConfigEditor: updates the configuration file atomically (unknown lines, comments and TLS settings are kept).
//   - LoginLimiter: brute-force protection with growing delays per account name and IP.
//  No Qt; passwords are NOT verified on the network loop (Server hands it to a separate thread).
// =============================================================================
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "Config.h"
#include "StorageTypes.h"

namespace admin {

inline uint64_t nowMs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

constexpr uint32_t kScryptN = 1u << 15, kScryptR = 8, kScryptP = 1;
constexpr size_t kMinPassword = 10, kMaxPassword = 128;

inline bool validRole(const std::string& r) { return r == "owner" || r == "moderator"; }
inline bool validAdminName(const std::string& n) {
    if (n.empty() || n.size() > 32) return false;
    for (unsigned char c : n)
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-')) return false;
    return true;
}
inline std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

struct AdminAccount {
    std::string name, role = "moderator";
    std::string salt, hash;          // ham bayt (diskte hex)
    uint32_t n = kScryptN, r = kScryptR, p = kScryptP;
    bool disabled = false;
    uint64_t epoch = 1;              // increases on password/role/disable changes: open sessions become invalid
    uint64_t createdMs = 0, changedMs = 0;
};

inline bool scryptHash(const std::string& pw, const std::string& salt, uint32_t n, uint32_t r, uint32_t p, std::string& out) {
    out.assign(32, '\0');
    return EVP_PBE_scrypt(pw.data(), pw.size(), reinterpret_cast<const unsigned char*>(salt.data()), salt.size(), n, r, p,
                          256ull << 20, reinterpret_cast<unsigned char*>(&out[0]), out.size()) == 1;
}

inline bool ctEq(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char d = 0;
    for (size_t i = 0; i < a.size(); ++i) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0;
}

class AdminStore {
public:
    explicit AdminStore(std::string dir = {}) : path_(dir + "/admins.tsv") {}
    void setDir(const std::string& dir) { path_ = dir + "/admins.tsv"; stamp_ = -1; }

    // Re-reads if the file changed (through the CLI); open sessions expire by epoch. Cheap: stat only.
    void refresh() {
        struct stat st {};
        const int64_t stamp = ::stat(path_.c_str(), &st) == 0 ? int64_t(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec + int64_t(st.st_size) : 0;
        if (stamp == stamp_) return;
        stamp_ = stamp;
        load();
    }
    const std::map<std::string, AdminAccount>& all() const { return accounts_; }
    const AdminAccount* find(const std::string& name) const {
        auto it = accounts_.find(lower(name));
        return it == accounts_.end() ? nullptr : &it->second;
    }

    // Verifies a password (SLOW: call outside the network loop). Without an account it does a dummy computation of equal cost.
    bool verify(const AdminAccount* acc, const std::string& pw) const {
        std::string out;
        if (!acc) {
            static const std::string dummySalt(16, 'x');
            scryptHash(pw, dummySalt, kScryptN, kScryptR, kScryptP, out);
            return false;
        }
        if (!scryptHash(pw, acc->salt, acc->n, acc->r, acc->p, out)) return false;
        return ctEq(out, acc->hash) && !acc->disabled;
    }

    static std::string checkPassword(const std::string& pw) {
        if (pw.size() < kMinPassword) return "Parola en az 10 karakter olmalı";
        if (pw.size() > kMaxPassword) return "Parola çok uzun";
        for (unsigned char c : pw)
            if (c < 0x20 || c == 0x7f) return "Parola denetim karakteri içeremez";
        return {};
    }

    // CLI: add account / change password. Returns the error text (empty = success)
    std::string set(const std::string& name, const std::string& pw, const std::string& role, bool create) {
        if (!validAdminName(name)) return "Geçersiz yönetici adı (harf, rakam, . _ -; en çok 32)";
        if (!validRole(role)) return "Rol 'owner' ya da 'moderator' olmalı";
        if (const auto e = checkPassword(pw); !e.empty()) return e;
        refresh();
        const std::string key = lower(name);
        const bool exists = accounts_.count(key) > 0;
        if (create && exists) return "Bu yönetici zaten var (parola için --admin-passwd)";
        if (!create && !exists) return "Yönetici bulunamadı";
        AdminAccount a = exists ? accounts_[key] : AdminAccount{};
        a.name = name;
        if (create) { a.role = role; a.createdMs = nowMs(); }
        a.salt.assign(16, '\0');
        if (RAND_bytes(reinterpret_cast<unsigned char*>(&a.salt[0]), 16) != 1) return "Rastgele sayı üretilemedi";
        a.n = kScryptN; a.r = kScryptR; a.p = kScryptP;
        if (!scryptHash(pw, a.salt, a.n, a.r, a.p, a.hash)) return "Parola özeti hesaplanamadı";
        a.epoch += 1;
        a.changedMs = nowMs();
        accounts_[key] = a;
        return save() ? std::string() : "admins.tsv yazılamadı";
    }
    std::string setFlags(const std::string& name, const char* what, const std::string& value) {   // role / disable / delete
        refresh();
        const std::string key = lower(name);
        auto it = accounts_.find(key);
        if (it == accounts_.end()) return "Yönetici bulunamadı";
        const std::string w = what;
        if (w == "remove") accounts_.erase(it);
        else if (w == "role") { if (!validRole(value)) return "Geçersiz rol"; it->second.role = value; it->second.epoch++; }
        else if (w == "disabled") { it->second.disabled = value == "1"; it->second.epoch++; }
        // the last owner must not disappear
        bool owner = false;
        for (const auto& [k, a] : accounts_) owner |= a.role == "owner" && !a.disabled;
        if (!owner && !accounts_.empty()) { load(); return "En az bir etkin 'owner' yönetici kalmalı"; }
        it = accounts_.find(key);
        if (it != accounts_.end()) it->second.changedMs = nowMs();
        return save() ? std::string() : "admins.tsv yazılamadı";
    }

private:
    void load() {
        accounts_.clear();
        std::ifstream in(path_);
        std::string line;
        while (std::getline(in, line)) {
            std::vector<std::string> f;
            std::stringstream ss(line);
            for (std::string x; std::getline(ss, x, '\t');) f.push_back(x);
            if (f.size() < 10) continue;
            try {
                AdminAccount a;
                a.name = f[0]; a.role = validRole(f[1]) ? f[1] : "moderator";
                a.salt = hexDecode(f[2]); a.hash = hexDecode(f[3]);
                a.n = uint32_t(std::stoul(f[4])); a.r = uint32_t(std::stoul(f[5])); a.p = uint32_t(std::stoul(f[6]));
                a.disabled = f[7] == "1"; a.epoch = std::stoull(f[8]); a.createdMs = std::stoull(f[9]);
                if (f.size() > 10) a.changedMs = std::stoull(f[10]);
                if (a.n < 1024 || a.n > (1u << 20) || a.r > 32 || a.p > 4) continue;   // corrupt/hostile parameter
                accounts_[lower(a.name)] = a;
            } catch (...) {}
        }
    }
    bool save() {
        std::string body;
        for (const auto& [k, a] : accounts_)
            body += a.name + '\t' + a.role + '\t' + hexEncode(a.salt) + '\t' + hexEncode(a.hash) + '\t' + std::to_string(a.n) + '\t' +
                    std::to_string(a.r) + '\t' + std::to_string(a.p) + '\t' + (a.disabled ? "1" : "0") + '\t' +
                    std::to_string(a.epoch) + '\t' + std::to_string(a.createdMs) + '\t' + std::to_string(a.changedMs) + '\n';
        const std::string tmp = path_ + ".tmp";
        const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) return false;
        size_t off = 0;
        bool ok = true;
        while (off < body.size()) {
            const ssize_t n = ::write(fd, body.data() + off, body.size() - off);
            if (n <= 0) { ok = false; break; }
            off += size_t(n);
        }
        ok = ok && ::fsync(fd) == 0;
        ::close(fd);
        if (!ok || ::rename(tmp.c_str(), path_.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }
        struct stat st {};
        if (::stat(path_.c_str(), &st) == 0) stamp_ = int64_t(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec + int64_t(st.st_size);
        return true;
    }
    std::string path_;
    int64_t stamp_ = -1;
    std::map<std::string, AdminAccount> accounts_;
};

// ---- audit log: only "who/what/target/result"; never passwords, tokens or DM content
class AuditLog {
public:
    explicit AuditLog(std::string dir = {}) : path_(dir + "/audit.log") {}
    void setDir(const std::string& dir) { path_ = dir + "/audit.log"; }
    static std::string clean(const std::string& s, size_t max = 120) {
        std::string o;
        for (unsigned char c : s) {
            if (o.size() >= max) break;
            o += (c < 0x20 || c == 0x7f) ? ' ' : char(c);
        }
        return o;
    }
    void add(const std::string& who, const std::string& ip, const std::string& op, const std::string& target, bool ok, const std::string& note = {}) {
        struct stat st {};
        if (::stat(path_.c_str(), &st) == 0 && st.st_size > 512 * 1024) {
            ::rename(path_.c_str(), (path_ + ".1").c_str());   // a single backup: bounded growth (≤ ~1 MB)
        }
        std::ofstream out(path_, std::ios::app);
        if (!out) return;
        ::chmod(path_.c_str(), 0600);
        out << nowMs() << '\t' << clean(who, 32) << '\t' << clean(ip, 45) << '\t' << clean(op, 32) << '\t' << clean(target) << '\t'
            << (ok ? "ok" : "hata") << '\t' << clean(note) << '\n';
    }
    // last n entries (newest first)
    std::vector<std::vector<std::string>> recent(size_t n) const {
        std::vector<std::string> lines;
        for (const std::string& p : {path_ + ".1", path_}) {
            std::ifstream in(p);
            for (std::string l; std::getline(in, l);) lines.push_back(l);
        }
        std::vector<std::vector<std::string>> out;
        for (auto it = lines.rbegin(); it != lines.rend() && out.size() < n; ++it) {
            std::vector<std::string> f;
            std::stringstream ss(*it);
            for (std::string x; std::getline(ss, x, '\t');) f.push_back(x);
            if (f.size() >= 6) { f.resize(7); out.push_back(std::move(f)); }
        }
        return out;
    }
private:
    std::string path_;
};

// ---- brute force: growing delay per key (IP or account name)
class LoginLimiter {
public:
    using Clock = std::chrono::steady_clock;
    // remaining seconds (>0) while blocked, else 0
    int blocked(const std::string& key) const {
        auto it = m_.find(key);
        if (it == m_.end()) return 0;
        const auto now = Clock::now();
        if (it->second.until > now) return int(std::chrono::duration_cast<std::chrono::seconds>(it->second.until - now).count()) + 1;
        return 0;
    }
    void fail(const std::string& key) {
        prune();
        auto& e = m_[key];
        e.last = Clock::now();
        if (++e.fails >= 5) {
            const int exp = std::min(e.fails - 5, 5);               // 30 s, 60, 120, ... at most 15 min
            e.until = e.last + std::chrono::seconds(std::min(30 << exp, 900));
        }
    }
    void ok(const std::string& key) { m_.erase(key); }
private:
    struct E { int fails = 0; Clock::time_point until{}, last{}; };
    void prune() {
        if (m_.size() < 4096) return;
        const auto now = Clock::now();
        for (auto it = m_.begin(); it != m_.end();) it = now - it->second.last > std::chrono::hours(1) ? m_.erase(it) : std::next(it);
        if (m_.size() > 8192) m_.clear();   // memory bound
    }
    std::map<std::string, E> m_;
};

// ---- update the configuration file atomically: unknown lines/comments/TLS settings are not touched
// Target: server.conf if writable (directory + file), else panel.conf in the data directory (/etc is read-only under
// systemd ProtectSystem=strict). panel.conf is read AFTER server.conf at start and overrides the same keys.
inline std::string configWriteTarget(const std::string& mainPath, const std::string& overlayPath) {
    const auto slash = mainPath.find_last_of('/');
    const std::string dir = slash == std::string::npos ? "." : mainPath.substr(0, slash);
    if (!mainPath.empty() && ::access(dir.c_str(), W_OK) == 0 && ::access(mainPath.c_str(), W_OK) == 0) return mainPath;
    return overlayPath;
}
// The new content is first checked with Config::load in a temporary file; if invalid NOTHING is written.
inline bool updateConfigFile(const std::string& path, const std::map<std::string, std::string>& kv, std::string& err) {
    if (path.empty()) { err = "yapılandırma dosyası yolu bilinmiyor"; return false; }
    for (const auto& [k, v] : kv)
        if (v.find('\n') != std::string::npos || v.find('\r') != std::string::npos || v.find('#') != std::string::npos) {
            err = "değer '" + k + "' satır sonu ya da # içeremez"; return false;
        }
    std::vector<std::string> lines;
    {
        std::ifstream in(path);
        if (!in && ::access(path.c_str(), F_OK) == 0) { err = "yapılandırma okunamadı"; return false; }
        for (std::string l; in && std::getline(in, l);) lines.push_back(l);   // starts empty if the file does not exist (first write of panel.conf)
    }
    std::map<std::string, bool> done;
    for (auto& l : lines) {
        std::string t = Config::trim(l);
        if (t.empty() || t[0] == '#') continue;
        const auto eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = Config::trim(t.substr(0, eq));
        auto it = kv.find(k);
        if (it == kv.end()) continue;
        l = k + " = " + it->second;
        done[k] = true;
    }
    for (const auto& [k, v] : kv)
        if (!done.count(k)) lines.push_back(k + " = " + v);
    std::string body;
    for (const auto& l : lines) body += l + "\n";
    const std::string tmp = path + ".tmp." + std::to_string(::getpid());
    struct stat st {};
    const mode_t mode = ::stat(path.c_str(), &st) == 0 ? (st.st_mode & 0777) : 0600;
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) { err = "geçici dosya yazılamadı (izin?)"; return false; }
    bool ok = true;
    for (size_t off = 0; off < body.size() && ok;) {
        const ssize_t n = ::write(fd, body.data() + off, body.size() - off);
        if (n <= 0) ok = false; else off += size_t(n);
    }
    ok = ok && ::fsync(fd) == 0;
    ::close(fd);
    if (!ok) { ::unlink(tmp.c_str()); err = "geçici dosya yazılamadı (disk?)"; return false; }
    Config check;
    std::string cerr;
    if (!check.load(tmp, cerr)) { ::unlink(tmp.c_str()); err = "geçersiz ayar: " + cerr; return false; }
    if (::rename(tmp.c_str(), path.c_str()) != 0) { ::unlink(tmp.c_str()); err = "yapılandırma değiştirilemedi (izin?)"; return false; }
    return true;
}

// Result of an administration request: a generic table (column names + rows). The client turns it into a QVariantList.
struct Reply {
    bool ok = true;
    std::string msg;
    std::vector<std::string> cols;
    std::vector<std::vector<std::string>> rows;
    static Reply fail(const std::string& m) { Reply r; r.ok = false; r.msg = m; return r; }
    static Reply done(const std::string& m = {}) { Reply r; r.msg = m; return r; }
};
using Args = std::map<std::string, std::string>;

}  // namespace admin
