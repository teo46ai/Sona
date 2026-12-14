#pragma once
// Shared data types and small helpers of the storage back ends (flat files: Storage.h, SQLite: SqliteStore.h).
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace fs = std::filesystem;

struct StoredFile {
    uint64_t id = 0;
    uint64_t size = 0;
    std::string name;
    std::string uploader;
    uint64_t ts = 0;
    uint32_t channelId = 0;
    std::string dmA, dmB;   // for a DM file, the lower-case names of both sides
};

// Persistent account: the user name is bound to the first device (SHA-256 of the device identity is stored)
struct Account {
    uint32_t id = 0;            // persistent user id (messages refer to it)
    std::string name;           // shown name
    std::string deviceHash;     // hex(SHA256(deviceId)) — if empty the first device to connect claims it
    uint64_t createdMs = 0;
    uint64_t lastSeenMs = 0;
};

struct Profile {
    std::string avatar;
    std::string banner;
};

// read marks: conversation key ("c:<room>" | "d:<a>|<b>") -> lower name -> message number
using ReadMap = std::map<std::string, std::map<std::string, uint64_t>>;

// Tab/line break separate fields: turned into spaces in one-line fields (same meaning as the flat file format)
inline std::string cleanField(const std::string& s) {
    std::string o = s;
    for (auto& c : o)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return o;
}

inline std::string hexEncode(const std::string& s) {
    static const char* d = "0123456789abcdef";
    std::string o;
    for (unsigned char c : s) { o += d[c >> 4]; o += d[c & 15]; }
    return o;
}

inline std::string hexDecode(const std::string& h) {
    std::string o;
    for (size_t i = 0; i + 1 < h.size(); i += 2) o += char(std::stoi(h.substr(i, 2), nullptr, 16));
    return o;
}
