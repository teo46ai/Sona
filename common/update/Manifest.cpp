#include "Manifest.h"

#include "../Sha256.h"
#include "Json.h"
#include "SemVer.h"

#include <algorithm>
#include <set>

namespace sona::update {

const char* errorName(ManifestError e) {
    switch (e) {
    case ManifestError::None: return "none";
    case ManifestError::TooLarge: return "too-large";
    case ManifestError::BadSignatureFormat: return "bad-signature-format";
    case ManifestError::NoTrustedKey: return "no-trusted-key";
    case ManifestError::BadSignature: return "bad-signature";
    case ManifestError::BadJson: return "bad-json";
    case ManifestError::BadSchema: return "bad-schema";
    case ManifestError::MissingField: return "missing-field";
    case ManifestError::BadField: return "bad-field";
    case ManifestError::UnknownCritical: return "unknown-critical";
    case ManifestError::KeyIdMismatch: return "key-id-mismatch";
    }
    return "unknown";
}

std::string toHex(const uint8_t* p, size_t n) {
    static const char* hex = "0123456789abcdef";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) { s += hex[p[i] >> 4]; s += hex[p[i] & 15]; }
    return s;
}

bool validSha256Hex(std::string_view s) {
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string pathKey(std::string_view p) {
    std::string k(p);
    for (char& c : k)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return k;
}

bool safeRelativePath(std::string_view p) {
    if (p.empty() || p.size() > 200 || !json::validUtf8(p)) return false;
    size_t start = 0;
    int depth = 0;
    for (;;) {
        const size_t slash = p.find('/', start);
        const std::string_view part = p.substr(start, slash == std::string_view::npos ? slash : slash - start);
        if (part.empty() || part == "." || part == ".." || ++depth > 16) return false;
        if (part.back() == '.' || part.back() == ' ' || part.front() == ' ') return false;
        for (const char c : part) {
            const auto u = static_cast<unsigned char>(c);
            // ':' drive letter and alternate data stream (ADS); '~' alias through an 8.3 short name
            if (u < 0x20 || u == 0x7F || std::string_view("\\:*?\"<>|~").find(c) != std::string_view::npos) return false;
        }
        std::string base = pathKey(part.substr(0, part.find('.')));
        while (!base.empty() && base.back() == ' ') base.pop_back();
        if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" || base == "conout$")
            return false;
        if (base.size() >= 4 && (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0)) {
            const std::string tail = base.substr(3);
            if ((tail.size() == 1 && tail[0] >= '0' && tail[0] <= '9') || tail == "\xC2\xB9" || tail == "\xC2\xB2" ||
                tail == "\xC2\xB3")
                return false;
        }
        if (slash == std::string_view::npos) return true;
        start = slash + 1;
    }
}

bool parseUtcTime(std::string_view s, int64_t& out) {
    if (s.size() != 20 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z')
        return false;
    auto num = [&](size_t at, size_t n) {
        int v = 0;
        for (size_t i = at; i < at + n; ++i) {
            if (s[i] < '0' || s[i] > '9') return -1;
            v = v * 10 + (s[i] - '0');
        }
        return v;
    };
    const int y = num(0, 4), mo = num(5, 2), d = num(8, 2), h = num(11, 2), mi = num(14, 2), se = num(17, 2);
    if (y < 2000 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 59)
        return false;
    // day count (proleptic Gregorian, Hinnant's algorithm)
    const int yy = y - (mo <= 2);
    const int era = yy / 400;
    const unsigned yoe = unsigned(yy - era * 400);
    const unsigned doy = unsigned((153 * (mo > 2 ? mo - 3 : mo + 9) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = int64_t(era) * 146097 + int64_t(doe) - 719468;
    out = days * 86400 + h * 3600 + mi * 60 + se;
    return true;
}

namespace {

bool decodeSignature(std::string_view text, Signature& out) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.remove_suffix(1);
    if (text.size() != 88 || text.substr(86) != "==") return false;   // 64 bayt
    uint32_t acc = 0;
    int bits = 0;
    size_t n = 0;
    for (size_t i = 0; i < 86; ++i) {
        const char c = text[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else return false;
        acc = (acc << 6 | uint32_t(v)) & 0xFFFFFF;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[n++] = uint8_t(acc >> bits);
        }
    }
    return n == 64;
}

using json::Value;

struct Reader {
    const Value& obj;
    ManifestError err = ManifestError::None;
    const Value* need(const char* key, Value::Type type) {
        const Value* v = obj.find(key);
        if (!v) { fail(ManifestError::MissingField); return nullptr; }
        if (v->type != type) { fail(ManifestError::BadField); return nullptr; }
        return v;
    }
    std::string str(const char* key, size_t max) {
        const Value* v = need(key, Value::Type::String);
        if (!v) return {};
        if (v->string.size() > max) { fail(ManifestError::BadField); return {}; }
        return v->string;
    }
    uint64_t num(const char* key) {
        const Value* v = need(key, Value::Type::Number);
        return v ? v->number : 0;
    }
    void fail(ManifestError e) {
        if (err == ManifestError::None) err = e;
    }
};

bool safeAssetName(const std::string& n) {
    if (n.size() < 5 || n.size() > 100 || n.front() == '.' || n.compare(n.size() - 4, 4, ".zip") != 0) return false;
    return n.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-+") ==
           std::string::npos;
}

}  // namespace

ManifestError verifyManifest(std::string_view raw, std::string_view sigText, const std::vector<TrustedKey>& trust,
                             Manifest& out) {
    if (raw.size() > kMaxManifestBytes || sigText.size() > kMaxSignatureBytes) return ManifestError::TooLarge;
    if (trust.empty()) return ManifestError::NoTrustedKey;
    Signature sig{};
    if (!decodeSignature(sigText, sig)) return ManifestError::BadSignatureFormat;

    proto::Sha256 sha;
    sha.update(kSignatureContext, sizeof(kSignatureContext));
    sha.update(raw.data(), raw.size());
    const auto digest = sha.finish();
    const TrustedKey* signer = nullptr;
    for (const auto& k : trust)
        if (verifyP256(k.key, digest.data(), sig)) { signer = &k; break; }
    if (!signer) return ManifestError::BadSignature;

    // signed data from here on
    Value root;
    if (!json::parse(raw, root) || root.type != Value::Type::Object) return ManifestError::BadJson;
    Reader r{root};
    if (r.num("schema") != kSchema) return r.err != ManifestError::None ? r.err : ManifestError::BadSchema;
    if (const Value* c = root.find("critical")) {
        if (c->type != Value::Type::Array) return ManifestError::BadField;
        if (!c->items.empty()) return ManifestError::UnknownCritical;   // schema 1 defines no critical extension
    }
    Manifest m;
    m.product = r.str("product", 64);
    m.version = r.str("version", 64);
    m.sequence = r.num("sequence");
    m.channel = r.str("channel", 16);
    m.platform = r.str("platform", 16);
    m.arch = r.str("arch", 16);
    m.minUpdater = r.num("min_updater");
    m.protocol = r.num("protocol");
    m.released = r.str("released", 20);
    m.expires = r.str("expires", 20);
    m.keyId = r.str("key_id", 64);
    if (const Value* n = r.need("notes", Value::Type::Object)) {
        Reader nr{*n};
        m.notesTr = nr.str("tr", 8192);
        m.notesEn = nr.str("en", 8192);
        if (nr.err != ManifestError::None) r.fail(nr.err);
    }
    if (const Value* p = r.need("package", Value::Type::Object)) {
        Reader pr{*p};
        m.packageName = pr.str("name", 100);
        m.packageSize = pr.num("size");
        m.packageSha256 = pr.str("sha256", 64);
        m.installedSize = pr.num("installed_size");
        m.fileCount = pr.num("file_count");
        if (pr.str("root", 16) != kPackageRoot) pr.fail(ManifestError::BadField);
        if (pr.err != ManifestError::None) r.fail(pr.err);
    }
    if (r.err != ManifestError::None) return r.err;
    if (m.keyId != signer->id) return ManifestError::KeyIdMismatch;
    if (!SemVer::parse(m.version) || (m.channel != "stable" && m.channel != "beta") || m.sequence == 0 ||
        !safeAssetName(m.packageName) || !validSha256Hex(m.packageSha256) || m.packageSize == 0 ||
        m.packageSize > kMaxPackageBytes || m.installedSize == 0 || m.installedSize > kMaxInstalledBytes ||
        m.fileCount == 0 || m.fileCount > kMaxFiles || !parseUtcTime(m.released, m.releasedAt) ||
        !parseUtcTime(m.expires, m.expiresAt))
        return ManifestError::BadField;
    out = std::move(m);
    return ManifestError::None;
}

bool parseFileList(std::string_view raw, FileList& out) {
    if (raw.size() > kMaxFilesListBytes) return false;
    Value root;
    if (!json::parse(raw, root) || root.type != Value::Type::Object) return false;
    Reader r{root};
    if (r.num("schema") != kSchema || r.str("product", 64) != kProduct) return false;
    FileList l;
    l.version = r.str("version", 64);
    l.sequence = r.num("sequence");
    const Value* files = r.need("files", Value::Type::Array);
    if (r.err != ManifestError::None || !files || files->items.empty() || files->items.size() > kMaxFiles ||
        !SemVer::parse(l.version) || l.sequence == 0)
        return false;
    std::set<std::string> seen;
    for (const Value& f : files->items) {
        if (f.type != Value::Type::Object) return false;
        Reader fr{f};
        FileEntry e{fr.str("path", 200), fr.num("size"), fr.str("sha256", 64)};
        if (fr.err != ManifestError::None || !safeRelativePath(e.path) || !validSha256Hex(e.sha256) ||
            e.size > kMaxInstalledBytes || pathKey(e.path) == kFilesName || !seen.insert(pathKey(e.path)).second)
            return false;
        l.files.push_back(std::move(e));
    }
    out = std::move(l);
    return true;
}

}  // namespace sona::update
