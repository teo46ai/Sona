#pragma once
// Verifying a downloaded package and extracting it safely into staging (client + SonaUpdater). Nothing runs from staging.

#include "Manifest.h"

#include <filesystem>
#include <functional>
#include <string>

namespace sona::update {

namespace fs = std::filesystem;

enum class PackageError {
    None,
    Cancelled,
    Io,
    SizeMismatch,
    HashMismatch,
    BadArchive,
    UnsafeEntry,       // path traversal, ADS, symlink, reserved name, collision
    TooBig,            // above the declared limits (zip bomb)
    ReparsePoint,
    NoSpace,
    ListMismatch,      // sona-files.json does not match the extracted files
};
const char* errorName(PackageError e);

using CancelFn = std::function<bool()>;

PackageError checkPackageHash(const fs::path& zip, const Manifest& m, const CancelFn& cancelled = {});
// dest must be empty or absent. On success dest holds the package's "Sona/" content, matching sona-files.json exactly.
PackageError extractPackage(const fs::path& zip, const Manifest& m, const fs::path& dest, FileList& list,
                            const CancelFn& cancelled = {});
// whether the files under dir match list exactly (full set + size + digest + no reparse point)
PackageError verifyTree(const fs::path& dir, const FileList& list, const CancelFn& cancelled = {});

bool hashFile(const fs::path& p, std::string& hex, const CancelFn& cancelled = {});
bool readSmallFile(const fs::path& p, std::string& out, size_t max);
// whether p itself or any parent up to the root is a link/junction
bool hasReparseComponent(const fs::path& p);
bool isReparsePoint(const fs::path& p);
fs::path utf8Path(const std::string& s);

}  // namespace sona::update
