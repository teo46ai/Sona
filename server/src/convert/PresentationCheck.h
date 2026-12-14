#pragma once
// Pre-check of a presentation file. PURE logic: no Qt/asio, does NOT decompress.
// Reads the ZIP central directory and rejects harmful/broken packages before LibreOffice sees them:
//   real format (extension ≠ content), password protected (OLE/CFB container or encrypted entry), broken ZIP, ZIP bomb (ratio + total),
//   too many entries, path traversal (..), absolute/backslash path, symbolic link, ZIP64 (unsupported).
// Macros (vbaProject.bin), embedded objects and ActiveX are only FLAGGED (note to the user); LibreOffice does not run macros
// and the process has no network. External links (TargetMode=External) cannot be seen without opening content: a documented limit.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace convert {

enum class Verdict { Ok, Encrypted, Corrupt, TooBig, Unsafe, WrongType };

struct CheckResult {
    Verdict verdict = Verdict::Ok;
    std::string detail;        // detail for the administrator log (the user gets the CATEGORY text)
    bool macros = false;       // vbaProject.bin var
    bool embedded = false;     // embedded object / ActiveX / OLE
    uint64_t entries = 0;
    uint64_t unpackedBytes = 0;
};

struct Limits {
    uint64_t maxEntries = 5000;
    uint64_t maxUnpacked = 512ull << 20;     // total unpacked size
    uint64_t maxEntryUnpacked = 256ull << 20;
    uint64_t maxFileBytes = 200ull << 20;    // same as the client limit
    uint32_t maxRatio = 100;                 // total unpacked / file size
};

inline const char* verdictText(Verdict v) {
    switch (v) {
    case Verdict::Ok: return "tamam";
    case Verdict::Encrypted: return "password protected";
    case Verdict::Corrupt: return "corrupt file";
    case Verdict::TooBig: return "too big";
    case Verdict::Unsafe: return "unsafe package";
    case Verdict::WrongType: return "content does not match the extension";
    }
    return "bilinmiyor";
}

namespace detail {
inline uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
inline uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

inline bool readAt(std::FILE* f, uint64_t off, void* dst, size_t n) {
    if (std::fseek(f, long(off), SEEK_SET) != 0) return false;
    return std::fread(dst, 1, n, f) == n;
}

inline bool unsafeName(const std::string& n) {
    if (n.empty() || n.size() > 1024) return true;
    if (n[0] == '/' || n.find('\\') != std::string::npos || n.find('\0') != std::string::npos) return true;
    if (n.size() >= 2 && n[1] == ':') return true;   // drive letter
    size_t i = 0;
    while (i <= n.size()) {
        size_t j = n.find('/', i);
        if (j == std::string::npos) j = n.size();
        if (n.compare(i, j - i, "..") == 0) return true;
        i = j + 1;
    }
    return false;
}
}  // namespace detail

// ext: lower case, no dot ("pptx", "ppt", "odp", "pdf", "key" ...)
inline CheckResult checkPresentation(const std::string& path, const std::string& ext, const Limits& lim = {}) {
    CheckResult r;
    auto fail = [&](Verdict v, std::string d) { r.verdict = v; r.detail = std::move(d); return r; };
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return fail(Verdict::Corrupt, "cannot open the file");
    struct Closer { std::FILE* f; ~Closer() { std::fclose(f); } } closer{f};
    std::fseek(f, 0, SEEK_END);
    const long long sz = std::ftell(f);
    if (sz <= 0) return fail(Verdict::Corrupt, "empty file");
    if (uint64_t(sz) > lim.maxFileBytes) return fail(Verdict::TooBig, "file size limit exceeded");
    uint8_t head[8] = {0};
    if (!detail::readAt(f, 0, head, sizeof head < size_t(sz) ? sizeof head : size_t(sz))) return fail(Verdict::Corrupt, "read failed");

    const bool isCfb = std::memcmp(head, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) == 0;
    const bool isPdf = std::memcmp(head, "%PDF-", 5) == 0;
    const bool isZip = head[0] == 'P' && head[1] == 'K';

    if (ext == "pdf") {
        if (!isPdf) return fail(Verdict::WrongType, "no PDF signature");
        return r;   // page/size validation comes after conversion (pdftoppm output)
    }
    if (ext == "ppt" || ext == "pps") {   // old binary format = OLE/CFB; LibreOffice cannot convert it if password protected (error category comes later)
        if (!isCfb) return fail(Verdict::WrongType, "no OLE/CFB signature");
        return r;
    }
    // OOXML / ODF / iWork = ZIP
    if (isCfb) return fail(Verdict::Encrypted, "OLE/CFB container: password protected OOXML");
    if (!isZip) return fail(Verdict::WrongType, "no ZIP signature");

    // EOCD ara (son 64 KB + 22)
    const uint64_t tailLen = uint64_t(sz) < 65557 ? uint64_t(sz) : 65557;
    std::vector<uint8_t> tail(static_cast<size_t>(tailLen));   // (size_t(x) alone would be taken as a function declaration)
    if (!detail::readAt(f, uint64_t(sz) - tailLen, tail.data(), tail.size())) return fail(Verdict::Corrupt, "cannot read the tail");
    long eocd = -1;
    for (long i = long(tail.size()) - 22; i >= 0; --i)
        if (tail[size_t(i)] == 'P' && tail[size_t(i) + 1] == 'K' && tail[size_t(i) + 2] == 5 && tail[size_t(i) + 3] == 6) { eocd = i; break; }
    if (eocd < 0) return fail(Verdict::Corrupt, "ZIP central directory not found");
    const uint8_t* e = tail.data() + eocd;
    const uint32_t cdSize = detail::u32(e + 12), cdOff = detail::u32(e + 16);
    const uint16_t nEntries = detail::u16(e + 10);
    if (nEntries == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOff == 0xFFFFFFFFu) return fail(Verdict::Unsafe, "ZIP64 desteklenmiyor");
    if (nEntries > lim.maxEntries) return fail(Verdict::TooBig, "too many entries: " + std::to_string(nEntries));
    if (uint64_t(cdOff) + cdSize > uint64_t(sz) || cdSize > (8u << 20)) return fail(Verdict::Corrupt, "central directory out of bounds");
    std::vector<uint8_t> cd(cdSize);
    if (cdSize && !detail::readAt(f, cdOff, cd.data(), cd.size())) return fail(Verdict::Corrupt, "cannot read the central directory");

    bool hasContentTypes = false, hasPresentation = false, hasMimetype = false;
    size_t p = 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < nEntries; ++i) {
        if (p + 46 > cd.size() || detail::u32(&cd[p]) != 0x02014b50u) return fail(Verdict::Corrupt, "corrupt central directory entry");
        const uint16_t flags = detail::u16(&cd[p + 8]);
        const uint32_t comp = detail::u32(&cd[p + 20]), unc = detail::u32(&cd[p + 24]);
        const uint16_t nameLen = detail::u16(&cd[p + 28]), extraLen = detail::u16(&cd[p + 30]), comLen = detail::u16(&cd[p + 32]);
        const uint32_t ext32 = detail::u32(&cd[p + 38]);
        const uint8_t host = cd[p + 5];
        const uint32_t lho = detail::u32(&cd[p + 42]);
        if (p + 46 + size_t(nameLen) + extraLen + comLen > cd.size()) return fail(Verdict::Corrupt, "entry out of bounds");
        const std::string name(reinterpret_cast<const char*>(&cd[p + 46]), nameLen);
        if (detail::unsafeName(name)) return fail(Verdict::Unsafe, "unsafe path: " + name.substr(0, 80));
        if (host == 3 && ((ext32 >> 16) & 0170000u) == 0120000u) return fail(Verdict::Unsafe, "symbolic link entry: " + name.substr(0, 80));
        if (flags & 1u) return fail(Verdict::Encrypted, "encrypted ZIP entry");
        if (lho >= uint64_t(sz) || comp == 0xFFFFFFFFu || unc == 0xFFFFFFFFu) return fail(Verdict::Unsafe, "ZIP64 or invalid offset");
        if (unc > lim.maxEntryUnpacked) return fail(Verdict::TooBig, "entry too big: " + name.substr(0, 80));
        total += unc;
        if (total > lim.maxUnpacked) return fail(Verdict::TooBig, "total unpacked size limit exceeded");
        if (name == "[Content_Types].xml") hasContentTypes = true;
        if (name == "ppt/presentation.xml") hasPresentation = true;
        if (name == "mimetype") hasMimetype = true;
        if (name.find("vbaProject.bin") != std::string::npos) r.macros = true;
        if (name.find("/embeddings/") != std::string::npos || name.find("/activeX/") != std::string::npos ||
            name.find("oleObject") != std::string::npos) r.embedded = true;
        p += 46 + size_t(nameLen) + extraLen + comLen;
    }
    r.entries = nEntries;
    r.unpackedBytes = total;
    if (total / uint64_t(sz) > lim.maxRatio) return fail(Verdict::TooBig, "suspicious compression ratio (ZIP bomb?)");
    if (ext == "pptx" || ext == "pptm" || ext == "ppsx") {
        if (!hasContentTypes || !hasPresentation) return fail(Verdict::WrongType, "no OOXML presentation structure (ppt/presentation.xml)");
    } else if (ext == "odp") {
        if (!hasMimetype) return fail(Verdict::WrongType, "no ODF mimetype entry");
    }
    return r;
}

}  // namespace convert
