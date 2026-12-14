#pragma once
// Update manifest (release) and sona-files.json (installed file list). Shared by the client and SonaUpdater (no Qt).
// Trust order: the signature of the RAW bytes is verified first, only then is the JSON parsed. No re-serialization.

#include "Sig.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sona::update {

inline constexpr const char* kProduct = "sona-desktop";
inline constexpr const char* kFilesName = "sona-files.json";
inline constexpr const char* kPackageRoot = "Sona/";
inline constexpr char kSignatureContext[] = "SONA-UPDATE-MANIFEST-V1";   // sondaki NUL imzaya dahildir
inline constexpr int kUpdaterVersion = 1;
inline constexpr int kSchema = 1;

inline constexpr size_t kMaxManifestBytes = 64 * 1024;
inline constexpr size_t kMaxSignatureBytes = 1024;
inline constexpr size_t kMaxFilesListBytes = 2 * 1024 * 1024;
inline constexpr uint64_t kMaxPackageBytes = 512ull * 1024 * 1024;
inline constexpr uint64_t kMaxInstalledBytes = 1536ull * 1024 * 1024;
inline constexpr uint64_t kMaxFiles = 5000;

struct TrustedKey {
    std::string id;
    PublicKey key{};
};

struct Manifest {
    std::string version, channel, platform, arch, product, keyId, released, expires;
    std::string notesTr, notesEn;
    std::string packageName, packageSha256;   // sha256: 64 lower-case hex digits
    uint64_t sequence = 0, minUpdater = 0, protocol = 0;
    uint64_t packageSize = 0, installedSize = 0, fileCount = 0;
    int64_t releasedAt = 0, expiresAt = 0;    // Unix saniyesi (UTC)
};

struct FileEntry {
    std::string path;     // relative to the install root, '/' separated
    uint64_t size = 0;
    std::string sha256;
};

struct FileList {
    std::string version;
    uint64_t sequence = 0;
    std::vector<FileEntry> files;
};

enum class ManifestError {
    None,
    TooLarge,
    BadSignatureFormat,
    NoTrustedKey,        // this build has no trust key
    BadSignature,
    BadJson,
    BadSchema,
    MissingField,
    BadField,
    UnknownCritical,
    KeyIdMismatch,
};
const char* errorName(ManifestError e);

// sigText: base64 (64 bytes r||s), trailing whitespace/newline allowed.
ManifestError verifyManifest(std::string_view raw, std::string_view sigText, const std::vector<TrustedKey>& trust,
                             Manifest& out);
bool parseFileList(std::string_view raw, FileList& out);

// Safe path relative to the install root: '/' separated; absolute, '..', ADS, reserved names etc. are rejected.
bool safeRelativePath(std::string_view p);
// Case-insensitive collision key (ASCII lower-casing; non-ASCII unchanged)
std::string pathKey(std::string_view p);
bool validSha256Hex(std::string_view s);
std::string toHex(const uint8_t* p, size_t n);
bool parseUtcTime(std::string_view s, int64_t& out);   // "YYYY-MM-DDTHH:MM:SSZ"

}  // namespace sona::update
