#pragma once
// =============================================================================
//  Validator for uploaded activity (plugin) packages
//
//  A package uploaded from the administration panel: a ZIP of an SDK package folder (sdk/README.md; same format as
//  "sona-admin install-activity"). If the client picks a folder it packs it as an uncompressed ZIP. Only "stored" (0)
//  and "deflate" (8); ZIP64, encrypted entries and multi-disk archives are rejected.
//
//  SECURITY: this file runs NO code and starts no process. The archive is read into memory (at most kMaxArchive),
//  the central directory is checked, each entry is inflated with a bounded output, CRC checked and written to a temporary folder. Checks:
//  path traversal (Zip Slip: "..", absolute path, backslash, drive letter, control character), symbolic links and special file
//  types (unix mode), duplicate paths (case-insensitive), file count, file/total size, compression ratio
//  (zip bomb), declared size/CRC mismatch, local header/central directory inconsistency, allowed extensions
//  (QML/JS, images, sound, fonts and data only; no DLL/EXE/SO/script/binary), activity.conf, entry file,
//  id and SDK (api) version. NOT called on the network loop: the server runs it on a separate worker thread.
// =============================================================================

#include "Activities.h"

#include "../../common/Sha256.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace plugin {

// Highest activity API version the server knows. Must stay EQUAL to kActivityApiVersion in the client
// (ActivityManager.h); tests/server_plugins.py checks it. A package asking for a higher "api" is rejected.
inline constexpr int kKnownActivityApi = 4;

struct Limits {
    uint64_t maxArchive = 40ull << 20;                         // uploaded archive
    size_t maxEntries = 1024;                                  // total entries in the central directory (folders included)
    size_t maxFiles = ActivityRegistry::kMaxFiles;             // 256
    uint64_t maxFile = ActivityRegistry::kMaxFileSize;         // 8 MB
    uint64_t maxTotal = ActivityRegistry::kMaxTotal;           // 32 MB
    uint64_t maxRatio = 1100;                                  // theoretical maximum of deflate is ~1032
};

struct Summary {
    std::string id, name, description, author, versionLabel, minHost, capabilities, entry;
    int api = 0, minPlayers = 1, maxPlayers = 16;
    size_t files = 0;
    uint64_t totalBytes = 0, archiveBytes = 0;
    std::string version;        // content digest (the version clients see and trust; same formula as ActivityRegistry)
    std::string archiveSha256;
};

struct Result {
    bool ok = false;
    std::string error;          // Turkish reason shown to the user
    Summary sum;
};

// ----------------------------------------------------------------------------- CRC-32 (ZIP)
inline uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc = 0) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// ----------------------------------------------------------------------------- bounded DEFLATE decoder (RFC 1951)
// Follows the structure of Mark Adler's "puff": not table based, canonical Huffman decoded bit by bit.
// Output at most outMax bytes; error if exceeded or the input ends or is corrupt. Memory: the output vector only.
class Inflater {
public:
    Inflater(const uint8_t* in, size_t n, size_t outMax) : in_(in), inLen_(n), outMax_(outMax) { out_.reserve(outMax); }
    bool run() {
        int last = 0;
        do {
            last = bits(1);
            const int type = bits(2);
            if (err_) return false;
            if (type == 0) stored();
            else if (type == 1) fixed();
            else if (type == 2) dynamic();
            else return false;
            if (err_) return false;
        } while (!last);
        return !err_;
    }
    std::vector<uint8_t>& out() { return out_; }

private:
    struct Huffman {
        std::array<short, 16> count{};
        std::array<short, 288> symbol{};
    };
    int bits(int need) {
        uint32_t val = bitBuf_;
        while (bitCnt_ < need) {
            if (inPos_ >= inLen_) { err_ = true; return 0; }
            val |= uint32_t(in_[inPos_++]) << bitCnt_;
            bitCnt_ += 8;
        }
        bitBuf_ = val >> need;
        bitCnt_ -= need;
        return int(val & ((1u << need) - 1));
    }
    bool put(uint8_t b) {
        if (out_.size() >= outMax_) { err_ = true; return false; }
        out_.push_back(b);
        return true;
    }
    void stored() {
        bitBuf_ = 0;
        bitCnt_ = 0;
        if (inPos_ + 4 > inLen_) { err_ = true; return; }
        const unsigned len = in_[inPos_] | (in_[inPos_ + 1] << 8);
        const unsigned nlen = in_[inPos_ + 2] | (in_[inPos_ + 3] << 8);
        inPos_ += 4;
        if (len != (~nlen & 0xFFFF) || inPos_ + len > inLen_ || out_.size() + len > outMax_) { err_ = true; return; }
        out_.insert(out_.end(), in_ + inPos_, in_ + inPos_ + len);
        inPos_ += len;
    }
    // 0: complete code, >0: incomplete code, <0: oversubscribed (invalid)
    static int construct(Huffman& h, const short* length, int n) {
        h.count.fill(0);
        for (int s = 0; s < n; ++s) h.count[length[s]]++;
        if (h.count[0] == n) return 0;
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) return left;
        }
        std::array<short, 16> offs{};
        for (int len = 1; len < 15; ++len) offs[len + 1] = short(offs[len] + h.count[len]);
        for (int s = 0; s < n; ++s)
            if (length[s] != 0) h.symbol[offs[length[s]]++] = short(s);
        return left;
    }
    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= bits(1);
            if (err_) return -1;
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
    void codes(const Huffman& lencode, const Huffman& distcode) {
        static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
                                        4097, 6145, 8193, 12289, 16385, 24577};
        static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0 || err_) { err_ = true; return; }
            if (sym < 256) {
                if (!put(uint8_t(sym))) return;
            } else if (sym == 256) {
                return;
            } else {
                sym -= 257;
                if (sym >= 29) { err_ = true; return; }
                const int len = lbase[sym] + bits(lext[sym]);
                const int ds = decode(distcode);
                if (ds < 0 || ds >= 30 || err_) { err_ = true; return; }
                const size_t dist = size_t(dbase[ds] + bits(dext[ds]));
                if (err_ || dist > out_.size()) { err_ = true; return; }
                for (int i = 0; i < len; ++i)
                    if (!put(out_[out_.size() - dist])) return;
            }
        }
    }
    void fixed() {
        static const auto tables = [] {
            std::pair<Huffman, Huffman> t;
            short len[288];
            int s = 0;
            for (; s < 144; ++s) len[s] = 8;
            for (; s < 256; ++s) len[s] = 9;
            for (; s < 280; ++s) len[s] = 7;
            for (; s < 288; ++s) len[s] = 8;
            construct(t.first, len, 288);
            for (s = 0; s < 30; ++s) len[s] = 5;
            construct(t.second, len, 30);
            return t;
        }();
        codes(tables.first, tables.second);
    }
    void dynamic() {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        short lengths[320] = {};
        const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (err_ || nlen > 286 || ndist > 30) { err_ = true; return; }
        int index = 0;
        for (; index < ncode; ++index) lengths[order[index]] = short(bits(3));
        for (; index < 19; ++index) lengths[order[index]] = 0;
        Huffman lencode, distcode;
        if (err_ || construct(lencode, lengths, 19) != 0) { err_ = true; return; }
        index = 0;
        while (index < nlen + ndist) {
            int sym = decode(lencode);
            if (sym < 0 || err_) { err_ = true; return; }
            if (sym < 16) {
                lengths[index++] = short(sym);
            } else {
                short len = 0;
                if (sym == 16) {
                    if (index == 0) { err_ = true; return; }
                    len = lengths[index - 1];
                    sym = 3 + bits(2);
                } else if (sym == 17) {
                    sym = 3 + bits(3);
                } else {
                    sym = 11 + bits(7);
                }
                if (err_ || index + sym > nlen + ndist) { err_ = true; return; }
                while (sym--) lengths[index++] = len;
            }
        }
        if (lengths[256] == 0) { err_ = true; return; }
        int e = construct(lencode, lengths, nlen);
        if (e < 0 || (e > 0 && nlen - lencode.count[0] != 1)) { err_ = true; return; }
        e = construct(distcode, lengths + nlen, ndist);
        if (e < 0 || (e > 0 && ndist - distcode.count[0] != 1)) { err_ = true; return; }
        codes(lencode, distcode);
    }

    const uint8_t* in_;
    size_t inLen_, inPos_ = 0;
    uint32_t bitBuf_ = 0;
    int bitCnt_ = 0;
    size_t outMax_;
    bool err_ = false;
    std::vector<uint8_t> out_;
};

// ----------------------------------------------------------------------------- helpers
inline uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
inline uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

inline std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Allowed content: interface/script and data/media that the client's QML engine loads. No native code, shell
// script, executable or archive inside the archive.
inline bool allowedExtension(const std::string& rel) {
    static const std::set<std::string> ok = {"qml", "js", "mjs", "json", "conf", "txt", "md", "csv", "png", "jpg", "jpeg",
                                             "gif", "webp", "svg", "wav", "mp3", "ogg", "ttf", "otf"};
    static const std::set<std::string> bareOk = {"LICENSE", "README", "NOTICE", "COPYING"};
    const auto slash = rel.rfind('/');
    const std::string base = slash == std::string::npos ? rel : rel.substr(slash + 1);
    const auto dot = base.rfind('.');
    if (dot == std::string::npos || dot == 0) return bareOk.count(base) > 0;
    return ok.count(lower(base.substr(dot + 1))) > 0;
}

// Path inside the archive: "/" separated, relative, no "." / ".." / empty segment, printable ASCII only and safe on Windows.
inline bool safeArchivePath(const std::string& n) {
    if (n.empty() || n.size() > 200 || n[0] == '/') return false;
    size_t start = 0;
    while (start <= n.size()) {
        const size_t e = n.find('/', start);
        const std::string seg = n.substr(start, e == std::string::npos ? std::string::npos : e - start);
        if (e == std::string::npos && seg.empty()) break;   // trailing "/" of a folder entry
        if (seg.empty() || seg == "." || seg == ".." || seg.back() == '.' || seg.back() == ' ') return false;
        if (e == std::string::npos) break;
        start = e + 1;
    }
    for (unsigned char c : n)
        if (c < 0x20 || c > 0x7E || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return false;
    return true;
}

inline std::string hexOf(const proto::Sha256::Digest& d) {
    static const char* x = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) { s += x[b >> 4]; s += x[b & 15]; }
    return s;
}

// ----------------------------------------------------------------------------- validate + extract
// archivePath: uploaded ZIP; outDir: PATH of a temporary folder (created; removed first if it exists).
// idHint: the id when the archive has no single root folder (stem of the file name sent by the client). On success outDir is the package folder.
inline Result validateAndExtract(const std::string& archivePath, const std::string& outDir, const std::string& idHint,
                                 const Limits& lim = {}) {
    namespace fs = std::filesystem;
    Result r;
    auto fail = [&](const std::string& why) { r.ok = false; r.error = why; std::error_code ec; fs::remove_all(outDir, ec); return r; };

    std::error_code ec;
    const uint64_t asz = fs::file_size(archivePath, ec);
    if (ec || asz < 22) return fail("Arşiv okunamadı ya da boş");
    if (asz > lim.maxArchive) return fail("Arşiv çok büyük (en çok " + std::to_string(lim.maxArchive >> 20) + " MB)");
    std::vector<uint8_t> buf(static_cast<size_t>(asz));
    {
        std::ifstream in(archivePath, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(asz))) return fail("Arşiv okunamadı");
    }
    r.sum.archiveBytes = asz;
    {
        proto::Sha256 h;
        h.update(buf.data(), buf.size());
        r.sum.archiveSha256 = hexOf(h.finish());
    }
    const uint8_t* b = buf.data();
    const size_t n = buf.size();
    if (rd32(b) != 0x04034b50) return fail("Geçerli bir ZIP arşivi değil (paket klasörünün .zip'i beklenir)");

    // End of central directory (EOCD): within the last 64 KB + 22 bytes, searched backwards
    size_t eocd = std::string::npos;
    for (size_t i = n - 22 + 1; i-- > (n > 65557 ? n - 65557 : 0);)
        if (rd32(b + i) == 0x06054b50) { eocd = i; break; }
    if (eocd == std::string::npos) return fail("ZIP merkez dizini bulunamadı (bozuk arşiv)");
    const uint16_t disk = rd16(b + eocd + 4), cdDisk = rd16(b + eocd + 6), onDisk = rd16(b + eocd + 8), total = rd16(b + eocd + 10);
    const uint32_t cdSize = rd32(b + eocd + 12), cdOff = rd32(b + eocd + 16);
    if (disk != 0 || cdDisk != 0 || onDisk != total) return fail("Çok parçalı ZIP desteklenmez");
    if (total == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOff == 0xFFFFFFFFu) return fail("ZIP64 arşivi desteklenmez");
    if (total > lim.maxEntries) return fail("Arşivde çok fazla giriş var (" + std::to_string(total) + ")");
    if (uint64_t(cdOff) + cdSize > eocd) return fail("ZIP merkez dizini bozuk");

    struct Entry { std::string name, rel; uint16_t method; uint32_t crc; uint64_t csize, usize, local; };
    std::vector<Entry> files;
    std::set<std::string> seenLower;
    uint64_t declaredTotal = 0;
    size_t p = cdOff;
    for (unsigned i = 0; i < total; ++i) {
        if (p + 46 > uint64_t(cdOff) + cdSize || rd32(b + p) != 0x02014b50) return fail("ZIP merkez dizini bozuk");
        const uint16_t madeBy = rd16(b + p + 4), flags = rd16(b + p + 8), method = rd16(b + p + 10);
        const uint32_t crc = rd32(b + p + 16), csize = rd32(b + p + 20), usize = rd32(b + p + 24);
        const uint16_t nlen = rd16(b + p + 28), xlen = rd16(b + p + 30), clen = rd16(b + p + 32);
        const uint32_t ext = rd32(b + p + 38), local = rd32(b + p + 42);
        if (p + 46 + uint64_t(nlen) + xlen + clen > uint64_t(cdOff) + cdSize) return fail("ZIP merkez dizini bozuk");
        const std::string name(reinterpret_cast<const char*>(b + p + 46), nlen);
        p += 46 + size_t(nlen) + xlen + clen;
        if (csize == 0xFFFFFFFFu || usize == 0xFFFFFFFFu || local == 0xFFFFFFFFu) return fail("ZIP64 girişi desteklenmez");
        if (!safeArchivePath(name)) return fail("Güvensiz dosya yolu arşivde: " + name.substr(0, 80));
        if (flags & 0x0001) return fail("Şifreli ZIP girişi desteklenmez: " + name);
        if ((madeBy >> 8) == 3) {   // unix: upper 16 bits are the file mode
            const uint32_t type = (ext >> 16) & 0170000;
            if (type == 0120000) return fail("Sembolik bağ kabul edilmez: " + name);
            if (type != 0 && type != 0100000 && type != 0040000) return fail("Özel dosya türü kabul edilmez: " + name);
        }
        const bool isDir = name.back() == '/';
        if (isDir) { if (usize != 0) return fail("Bozuk klasör girişi: " + name); continue; }
        // macOS resource forks and hidden files (.DS_Store, .git/...) are ignored (the registry does not publish them anyway)
        if (name.rfind("__MACOSX/", 0) == 0 || name[0] == '.' || name.find("/.") != std::string::npos) continue;
        if (method != 0 && method != 8) return fail("Desteklenmeyen sıkıştırma yöntemi (" + std::to_string(method) + "): " + name);
        if (method == 0 && csize != usize) return fail("Bozuk giriş (boyut uyuşmazlığı): " + name);
        if (usize > lim.maxFile) return fail("Dosya 8 MB sınırını aşıyor: " + name);
        if (csize > 0 && usize / csize > lim.maxRatio) return fail("Olağan dışı sıkıştırma oranı (zip bombası şüphesi): " + name);
        if (csize == 0 && usize > 0) return fail("Bozuk giriş: " + name);
        declaredTotal += usize;
        if (declaredTotal > lim.maxTotal) return fail("Paket 32 MB sınırını aşıyor");
        if (!seenLower.insert(lower(name)).second) return fail("Yinelenen dosya yolu: " + name);
        files.push_back({name, {}, method, crc, csize, usize, local});
        if (files.size() > lim.maxFiles) return fail("Pakette en çok " + std::to_string(lim.maxFiles) + " dosya olabilir");
    }
    if (files.empty()) return fail("Arşivde dosya yok");

    // If there is a single root folder (my-activity/...) it is the id and is stripped
    std::string root;
    {
        bool common = true;
        const auto s0 = files[0].name.find('/');
        const std::string first = s0 == std::string::npos ? std::string() : files[0].name.substr(0, s0);
        for (const auto& f : files) {
            const auto s = f.name.find('/');
            if (first.empty() || s == std::string::npos || f.name.substr(0, s) != first) { common = false; break; }
        }
        if (common) root = first;
    }
    for (auto& f : files) {
        f.rel = root.empty() ? f.name : f.name.substr(root.size() + 1);
        if (!allowedExtension(f.rel))
            return fail("İzin verilmeyen dosya türü: " + f.rel + " (yalnız QML/JS, görsel, ses, yazı tipi ve veri dosyaları; "
                        "DLL/EXE/SO/betik kabul edilmez)");
    }
    const std::string id = root.empty() ? idHint : root;
    if (!ActivityRegistry::validId(id))
        return fail("Geçersiz etkinlik kimliği '" + id.substr(0, 40) + "' (küçük harf, rakam, - ve _; en çok 32). "
                    "Paket klasörünün adı kimliktir.");

    // Extract: each entry with bounded output and CRC check
    fs::remove_all(outDir, ec);
    ec.clear();
    fs::create_directories(outDir, ec);
    if (ec) return fail("Geçici klasör oluşturulamadı");
    std::vector<std::pair<std::string, std::string>> hashes;   // rel, sha256 hex
    uint64_t written = 0;
    for (const auto& f : files) {
        if (uint64_t(f.local) + 30 > cdOff || rd32(b + f.local) != 0x04034b50) return fail("Bozuk yerel başlık: " + f.name);
        const uint16_t lnlen = rd16(b + f.local + 26), lxlen = rd16(b + f.local + 28);
        if (lnlen != f.name.size() || std::memcmp(b + f.local + 30, f.name.data(), lnlen) != 0)
            return fail("Yerel başlık ile merkez dizin uyuşmuyor: " + f.name);
        const uint64_t data = uint64_t(f.local) + 30 + lnlen + lxlen;
        if (data + f.csize > cdOff) return fail("Bozuk giriş verisi: " + f.name);
        std::vector<uint8_t> content;
        if (f.method == 0) {
            content.assign(b + data, b + data + f.csize);
        } else {
            Inflater inf(b + data, size_t(f.csize), size_t(f.usize));
            if (!inf.run()) return fail("Sıkıştırılmış veri bozuk ya da bildirilen boyutu aşıyor: " + f.name);
            content.swap(inf.out());
        }
        if (content.size() != f.usize) return fail("Boyut uyuşmazlığı: " + f.name);
        if (crc32(content.data(), content.size()) != f.crc) return fail("CRC uyuşmazlığı (bozuk arşiv): " + f.name);
        written += content.size();
        if (written > lim.maxTotal) return fail("Paket 32 MB sınırını aşıyor");
        const fs::path dst = fs::path(outDir) / fs::path(f.rel);
        fs::create_directories(dst.parent_path(), ec);
        if (ec) return fail("Dosya yazılamadı: " + f.rel);
        {
            std::ofstream o(dst, std::ios::binary | std::ios::trunc);
            if (!o.write(reinterpret_cast<const char*>(content.data()), std::streamsize(content.size()))) return fail("Dosya yazılamadı: " + f.rel);
        }
        proto::Sha256 h;
        h.update(content.data(), content.size());
        hashes.emplace_back(f.rel, hexOf(h.finish()));
    }

    // Manifest file and entry file
    ActivityPackage pkg;
    pkg.id = id;
    pkg.name = id;
    if (!ActivityRegistry::parseConf(fs::path(outDir) / "activity.conf", pkg))
        return fail("activity.conf paketin kökünde yok (SDK: my-activity/activity.conf)");
    bool hasEntry = false;
    for (const auto& [rel, hx] : hashes) hasEntry = hasEntry || rel == pkg.entry;
    if (!hasEntry) return fail("Giriş dosyası '" + pkg.entry + "' pakette yok");
    if (pkg.api > kKnownActivityApi)
        return fail("SDK uyumsuz: paket api " + std::to_string(pkg.api) + " istiyor, bu sunucu en çok " +
                    std::to_string(kKnownActivityApi) + " biliyor");

    // Version digest: same formula as ActivityRegistry::scan (the clients' trust approval depends on it)
    std::sort(hashes.begin(), hashes.end());
    proto::Sha256 vh;
    for (const auto& [rel, hx] : hashes) {
        vh.update(rel.data(), rel.size());
        vh.update(hx.data(), hx.size());
    }
    r.sum.version = hexOf(vh.finish()).substr(0, 16);
    r.sum.id = id;
    r.sum.name = pkg.name;
    r.sum.description = pkg.description;
    r.sum.author = pkg.author;
    r.sum.versionLabel = pkg.versionLabel;
    r.sum.minHost = pkg.minHost;
    r.sum.capabilities = pkg.capabilities;
    r.sum.entry = pkg.entry;
    r.sum.api = pkg.api;
    r.sum.minPlayers = pkg.minPlayers;
    r.sum.maxPlayers = pkg.maxPlayers;
    r.sum.files = hashes.size();
    r.sum.totalBytes = written;
    r.ok = true;
    return r;
}

}  // namespace plugin
