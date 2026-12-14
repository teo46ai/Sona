#pragma once
// Simple "key = value" configuration file (# starts a comment)

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <map>
#include <string>
#include <vector>

struct Config {
    std::string serverName = "Sunucum";   // can be changed in the client under Settings > Servers
    uint16_t port = 7777;
    std::string bindAddress;                  // empty = all interfaces (IPv4 + IPv6)
    std::string password;                     // empty = no password
    std::vector<std::string> defaultChannels = {"genel", "oyun", "müzik"};
    int maxUsers = 64;
    int historySize = 200;
    std::string dataDir = "/var/lib/telsiz";
    bool allowChannelEdit = true;
    int maxChannels = 50;
    uint64_t fileQuotaMb = 1024;              // total file space on the server
    uint64_t maxFileMb = 1024;                // single file limit
    int rekeySeconds = 12 * 3600;             // UDP key renewal interval
    int statsIntervalSec = 300;               // status line interval (can be shortened for tests/benchmarks)
    // Presentation conversion child process: "auto" = apply Landlock+seccomp if available,
    // otherwise warn and run; "require" = refuse conversion if it cannot be set up; "off" = no isolation (diagnostics only).
    // Activities offered to users. Default: the shared drawing board.
    // "*" = every valid package in the folder (developer/test). A package not listed is not shown, started or
    // downloaded; its folder is not deleted (data is kept).
    #ifdef SONA_PRESENTATION
    std::vector<std::string> activitiesAllow = {"cizim", "sunum"};
#else
    std::vector<std::string> activitiesAllow = {"cizim"};
#endif
    std::string convertSandbox = "auto";
    int convertTimeoutSec = 300;
    // Conversion memory policy. mem = total physical memory (RSS) budget of the process tree; the conversion is
    // stopped above it (0 = automatic: half of the physical RAM, 768..4096 MiB). vm = RLIMIT_AS (virtual address space)
    // cap; it does not limit physical memory, only runaway reservations (LibreOffice virtual size is ~1.5 x its RSS).
    int convertMemMb = 0;
    int convertVmMb = 16384;
    // Lock across processes for conversion (not read from the file). Empty = <data_dir>/convert.lock. Filled from the
    // real data_dir before --convert-test switches to a temporary one: the diagnostic tool and the service share it.
    std::string convertLockPath;
    // Persistent storage back end: "file" (default, flat files) | "sqlite" (EXPERIMENTAL, WAL). A data directory
    // belongs to one back end: migrate only with "telsiz-server --migrate-sqlite" (docs/SQLITE_STORAGE_PLAN.md).
    std::string storageBackend = "file";
    // TLS identity. Empty: tls.crt / tls.key next to the configuration file (filled in by main.cpp).
    std::string tlsCert, tlsKey;
    std::string overlayPath;                  // <data>/panel.conf: settings from the administration panel (if server.conf is not writable); read last at start
    std::string sourcePath;                   // loaded configuration file (the panel writes its settings atomically); set by main

    static std::string trim(const std::string& s) {
        const auto b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return {};
        const auto e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    }

    static bool toBool(const std::string& v) {
        std::string l = v;
        std::transform(l.begin(), l.end(), l.begin(), ::tolower);
        return l == "1" || l == "true" || l == "yes" || l == "evet" || l == "on";
    }

    // Reads the file; writes the error message to err. Returns false if the file does not exist.
    bool load(const std::string& path, std::string& err) {
        std::ifstream in(path);
        if (!in) {
            err = "cannot open the configuration file: " + path;
            return false;
        }
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto hash = line.find('#');
            if (hash != std::string::npos) line = line.substr(0, hash);
            line = trim(line);
            if (line.empty()) continue;
            const auto eq = line.find('=');
            if (eq == std::string::npos) {
                err = path + ":" + std::to_string(lineNo) + ": '=' bekleniyordu";
                return false;
            }
            const std::string k = trim(line.substr(0, eq));
            const std::string v = trim(line.substr(eq + 1));
            try {
                if (k == "server_name") serverName = v;
                else if (k == "port") port = uint16_t(std::stoi(v));
                else if (k == "bind") bindAddress = v;
                else if (k == "password") password = v;
                else if (k == "max_users") maxUsers = std::max(1, std::stoi(v));
                else if (k == "history_size") historySize = std::clamp(std::stoi(v), 0, 1000);
                else if (k == "data_dir") dataDir = v;
                else if (k == "allow_channel_edit") allowChannelEdit = toBool(v);
                else if (k == "max_channels") maxChannels = std::clamp(std::stoi(v), 1, 500);
                else if (k == "file_quota_mb") fileQuotaMb = std::max<uint64_t>(1, std::stoull(v));
                else if (k == "max_file_mb") maxFileMb = std::max<uint64_t>(1, std::stoull(v));
                else if (k == "stats_interval") statsIntervalSec = std::clamp(std::stoi(v), 1, 3600);
                else if (k == "activities_allow") {
                    activitiesAllow.clear();
                    std::stringstream ss(v);
                    for (std::string id; std::getline(ss, id, ',');) {
                        id.erase(0, id.find_first_not_of(" \t"));
                        id.erase(id.find_last_not_of(" \t") + 1);
                        if (!id.empty()) activitiesAllow.push_back(id);
                    }
                }
                else if (k == "convert_sandbox") convertSandbox = (v == "off" || v == "require") ? v : "auto";
                else if (k == "convert_timeout") convertTimeoutSec = std::clamp(std::stoi(v), 30, 900);
                else if (k == "convert_mem_mb") convertMemMb = v == "auto" ? 0 : std::clamp(std::stoi(v), 256, 65536);
                else if (k == "convert_vm_mb") convertVmMb = std::clamp(std::stoi(v), 2048, 262144);
                else if (k == "tls_cert") tlsCert = v;
                else if (k == "tls_key") tlsKey = v;
                else if (k == "rekey_seconds") rekeySeconds = std::clamp(std::stoi(v), 5, 7 * 24 * 3600);
                else if (k == "storage") {
                    if (v != "file" && v != "sqlite") {
                        err = path + ":" + std::to_string(lineNo) + ": storage must be 'file' or 'sqlite'";
                        return false;
                    }
                    storageBackend = v;
                }
                else if (k == "channels") {
                    defaultChannels.clear();
                    std::string cur;
                    for (char c : v + ",") {
                        if (c == ',') {
                            const auto t = trim(cur);
                            if (!t.empty()) defaultChannels.push_back(t);
                            cur.clear();
                        } else {
                            cur += c;
                        }
                    }
                    if (defaultChannels.empty()) defaultChannels.push_back("genel");
                } else {
                    err = path + ":" + std::to_string(lineNo) + ": bilinmeyen ayar '" + k + "'";
                    return false;
                }
            } catch (...) {
                err = path + ":" + std::to_string(lineNo) + ": invalid value '" + v + "'";
                return false;
            }
        }
        return true;
    }
};
