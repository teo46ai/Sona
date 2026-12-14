#pragma once
// =============================================================================
//  Activity packages (hosted on the server)
//
//  <data>/activities/<id>/activity.conf   — name, description, icon, entry file, player limits
//  <data>/activities/<id>/main.qml        — interface that runs in the client (QML/JS), other files (image, sound, json)
//
//  Id = folder name ([a-z0-9-_], at most 32). The package version is derived from the SHA-256 digests of the files:
//  when a file changes, clients re-download only the changed files. The server rescans the folder at most every 5 s
//  (no restart needed to add a package); digests are cached by size + modification time.
//  
// =============================================================================

#include "../../common/Sha256.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

struct ActivityFile {
    std::string path;     // path relative to the package ("/" separated)
    uint64_t size = 0;
    std::string sha256;   // hex
    int64_t mtime = 0;
    // Digest cache check (Linux): ctime and inode cannot be restored by a user;
    // a content change with the same size and a restored mtime (cp -p, rsync -t, tar -x) is caught.
    int64_t ctimeNs = 0;
    uint64_t inode = 0;
};

struct ActivityPackage {
    std::string id, name, description, icon, entry = "main.qml", version;
    int minPlayers = 1, maxPlayers = 16;
    // SDK manifest fields (sdk/README.md; display/compatibility only): versionLabel = the "version" key
    // (the package author's version; the content digest that clients trust is the "version" field)
    std::string author, versionLabel, minHost, capabilities;
    int api = 0;
    std::vector<ActivityFile> files;
    const ActivityFile* file(const std::string& p) const {
        for (const auto& f : files)
            if (f.path == p) return &f;
        return nullptr;
    }
};

class ActivityRegistry {
public:
    static constexpr size_t kMaxFiles = 256;
    static constexpr uint64_t kMaxFileSize = 8ull << 20;    // 8 MB
    static constexpr uint64_t kMaxTotal = 32ull << 20;      // 32 MB per package

    explicit ActivityRegistry(std::string dir) : dir_(std::move(dir)) {}

    const std::string& dir() const { return dir_; }
    // Test/diagnostic counters: how many full scans and file hashes were done
    size_t scanCount() const { return scans_; }
    size_t hashCount() const { return hashes_; }

    // due: scan at most every 5 s. allowEarly: also scan on request, but only if
    // the directory signature (package folders + activity.conf mtime) changed. The signature check
    // is limited to once per 500 ms: concurrent clients do not cause repeated disk scans.
    const std::map<std::string, ActivityPackage>& packages(bool allowEarly = false) {
        const auto now = std::chrono::steady_clock::now();
        const bool due = !scanned_ || now - lastScan_ > std::chrono::seconds(5);
        if (due || allowEarly) {
            const std::string sig = signature();
            const bool changed = !scanned_ || sig != lastSig_;
            if (due || changed) {
                scan();
                lastScan_ = now;
                lastSig_ = sig;   // state before the scan: the base for the next comparison
                scanned_ = true;
            }
        }
        return pkgs_;
    }
    const ActivityPackage* find(const std::string& id) {
        const auto& p = packages(true);
        auto it = p.find(id);
        return it == p.end() ? nullptr : &it->second;
    }
    std::string filePath(const ActivityPackage& p, const std::string& rel) const { return dir_ + "/" + p.id + "/" + rel; }

    // Removed packages: <dir>/.removed, one id per line. These ids are not scanned and install.sh does not copy
    // them again. Reinstalling the same id from the panel takes it off the list.
    std::set<std::string> removedIds() const {
        std::set<std::string> out;
        std::ifstream in(dir_ + "/.removed");
        for (std::string line; std::getline(in, line);) {
            line = trim(line);
            if (validId(line)) out.insert(line);
        }
        return out;
    }
    // After an install/removal from the panel: reset the signature cache and scan time (the next request rescans at once)
    void invalidate() { scanned_ = false; sigChecked_ = false; }
    static bool parseConf(const std::filesystem::path& path, ActivityPackage& p) { return readConf(path, p); }

    static bool validId(const std::string& id) {
        if (id.empty() || id.size() > 32) return false;
        for (unsigned char c : id)
            if (!(std::islower(c) || std::isdigit(c) || c == '-' || c == '_')) return false;
        return true;
    }

private:
    static std::string trim(std::string s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
        size_t i = 0;
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        return s.substr(i);
    }
    static bool safeRel(const std::string& rel) {
        if (rel.empty() || rel.size() > 200 || rel[0] == '/' || rel.find("..") != std::string::npos) return false;
        for (unsigned char c : rel)
            if (c < 0x20 || c == '\\' || c == ':') return false;
        return true;
    }

    // Cheap change signature: root + package folders + activity.conf timestamps.
    // New/removed packages and conf changes are caught at once; file content changes are caught by the
    // 5 s full scan. Cost ≈2×number of packages in stat calls, no hashing.
    std::string signature() {
        namespace fs = std::filesystem;
        const auto now = std::chrono::steady_clock::now();
        // a repeat within 500 ms returns the computed signature (shared by concurrent clients)
        if (sigChecked_ && now - lastSigCheck_ < std::chrono::milliseconds(500)) return sigCache_;
        lastSigCheck_ = now;
        sigChecked_ = true;
        std::error_code ec;
        std::string sig;
        auto add = [&](const fs::path& p) {
            const auto t = fs::last_write_time(p, ec);
            sig += p.filename().string();
            sig += ':';
            sig += std::to_string(int64_t(t.time_since_epoch().count()));
            sig += '|';
        };
        add(dir_);
        add(fs::path(dir_) / ".removed");
        for (const auto& ent : fs::directory_iterator(dir_, ec)) {
            if (!ent.is_directory(ec)) continue;
            add(ent.path());
            add(ent.path() / "activity.conf");
        }
        sigCache_ = sig;
        return sig;
    }

    void scan() {
        namespace fs = std::filesystem;
        ++scans_;
        std::map<std::string, ActivityPackage> next;
        std::set<std::string> seenKeys;
        std::error_code ec;
        fs::create_directories(dir_, ec);
        const std::set<std::string> removed = removedIds();
        for (const auto& ent : fs::directory_iterator(dir_, ec)) {
            if (!ent.is_directory(ec)) continue;
            const std::string id = ent.path().filename().string();
            if (!validId(id) || removed.count(id)) continue;
            ActivityPackage p;
            p.id = id;
            p.name = id;
            if (!readConf(ent.path() / "activity.conf", p)) continue;   // not a package without activity.conf
            uint64_t total = 0;
            bool ok = true;
            // A traversal error (such as an unreadable subfolder) leaves the package incomplete: a partial package is not published
            std::error_code walk;
            for (auto it = fs::recursive_directory_iterator(ent.path(), walk);
                 it != fs::recursive_directory_iterator(); it.increment(walk)) {
                if (!it->is_regular_file(ec)) continue;
                std::string rel = fs::relative(it->path(), ent.path(), ec).generic_string();
                if (ec || !safeRel(rel)) continue;
                if (rel[0] == '.' || rel.find("/.") != std::string::npos) continue;   // gizli dosyalar
                const uint64_t size = it->file_size(ec);
                if (ec || size > kMaxFileSize) { ok = false; break; }
                total += size;
                if (total > kMaxTotal || p.files.size() >= kMaxFiles) { ok = false; break; }
                const int64_t mt = int64_t(fs::last_write_time(it->path(), ec).time_since_epoch().count());
                ActivityFile f{rel, size, {}, mt};
#ifndef _WIN32
                struct stat st {};
                if (::stat(it->path().c_str(), &st) == 0) {
                    f.ctimeNs = int64_t(st.st_ctim.tv_sec) * 1000000000 + st.st_ctim.tv_nsec;
                    f.inode = uint64_t(st.st_ino);
                }
#endif
                // digest cache: do not re-read if size, mtime, ctime and inode are unchanged
                const std::string key = id + "/" + rel;
                auto c = hashCache_.find(key);
                if (c != hashCache_.end() && c->second.size == size && c->second.mtime == mt &&
                    c->second.ctimeNs == f.ctimeNs && c->second.inode == f.inode) {
                    f.sha256 = c->second.sha256;
                } else {
                    ++hashes_;
                    f.sha256 = hashFile(it->path().string());
                    if (f.sha256.empty()) { ok = false; break; }
                    hashCache_[key] = f;
                }
                seenKeys.insert(key);
                p.files.push_back(std::move(f));
            }
            if (walk) ok = false;
            if (!ok || !p.file(p.entry)) continue;   // limit exceeded or the entry file is missing
            std::sort(p.files.begin(), p.files.end(), [](const ActivityFile& a, const ActivityFile& b) { return a.path < b.path; });
            proto::Sha256 h;
            for (const auto& f : p.files) {
                h.update(f.path.data(), f.path.size());
                h.update(f.sha256.data(), f.sha256.size());
            }
            p.version = hex(h.finish()).substr(0, 16);
            next.emplace(id, std::move(p));
        }
        pkgs_.swap(next);
        // The digest cache keeps only existing files (deleted packages/revisions do not accumulate)
        for (auto it = hashCache_.begin(); it != hashCache_.end();)
            it = seenKeys.count(it->first) ? std::next(it) : hashCache_.erase(it);
    }

    static bool readConf(const std::filesystem::path& path, ActivityPackage& p) {
        std::ifstream in(path);
        if (!in) return false;
        std::string line;
        while (std::getline(in, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            if (const auto c = line.find(" #"); c != std::string::npos) line = trim(line.substr(0, c));   // trailing comment
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
            if (k == "name") p.name = v.substr(0, 64);
            else if (k == "description") p.description = v.substr(0, 400);
            else if (k == "icon") p.icon = v.substr(0, 48);
            else if (k == "entry" && safeRel(v)) p.entry = v;
            else if (k == "min_players") p.minPlayers = std::clamp(std::atoi(v.c_str()), 1, 64);
            else if (k == "max_players") p.maxPlayers = std::clamp(std::atoi(v.c_str()), 1, 64);
            else if (k == "api" || k == "sdk") p.api = std::clamp(std::atoi(v.c_str()), 0, 1000);
            else if (k == "version") p.versionLabel = v.substr(0, 32);
            else if (k == "author") p.author = v.substr(0, 64);
            else if (k == "min_host") p.minHost = v.substr(0, 16);
            else if (k == "capabilities") p.capabilities = v.substr(0, 200);
        }
        p.maxPlayers = std::max(p.maxPlayers, p.minPlayers);
        return true;
    }

    static std::string hex(const proto::Sha256::Digest& d) {
        static const char* x = "0123456789abcdef";
        std::string s;
        for (uint8_t b : d) { s += x[b >> 4]; s += x[b & 15]; }
        return s;
    }
    static std::string hashFile(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return {};
        proto::Sha256 h;
        std::vector<char> buf(64 * 1024);
        while (in) {
            in.read(buf.data(), std::streamsize(buf.size()));
            if (in.gcount() > 0) h.update(buf.data(), size_t(in.gcount()));
        }
        return hex(h.finish());
    }

    std::string dir_;
    std::map<std::string, ActivityPackage> pkgs_;
    std::map<std::string, ActivityFile> hashCache_;
    size_t scans_ = 0, hashes_ = 0;
    std::chrono::steady_clock::time_point lastScan_;
    std::string lastSig_;     // base signature of the last scan (for change comparison)
    std::string sigCache_;    // 500 ms cache of the signature check
    std::chrono::steady_clock::time_point lastSigCheck_{};
    bool sigChecked_ = false;
    bool scanned_ = false;
};
