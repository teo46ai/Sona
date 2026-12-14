#include "Package.h"

#include "../Sha256.h"

#include <miniz.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <set>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace sona::update {

const char* errorName(PackageError e) {
    switch (e) {
    case PackageError::None: return "none";
    case PackageError::Cancelled: return "cancelled";
    case PackageError::Io: return "io";
    case PackageError::SizeMismatch: return "size-mismatch";
    case PackageError::HashMismatch: return "hash-mismatch";
    case PackageError::BadArchive: return "bad-archive";
    case PackageError::UnsafeEntry: return "unsafe-entry";
    case PackageError::TooBig: return "too-big";
    case PackageError::ReparsePoint: return "reparse-point";
    case PackageError::NoSpace: return "no-space";
    case PackageError::ListMismatch: return "list-mismatch";
    }
    return "unknown";
}

fs::path utf8Path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

bool isReparsePoint(const fs::path& p) {
#ifdef _WIN32
    // Only links that redirect to another path (symlink/junction). Cloud placeholders such as OneDrive are reparse
    // points too but do not redirect: not rejected.
    const DWORD a = GetFileAttributesW(p.c_str());
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileW(p.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    FindClose(h);
    return IsReparseTagNameSurrogate(fd.dwReserved0);
#else
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(p, ec));
#endif
}

bool hasReparseComponent(const fs::path& p) {
    for (fs::path cur = p; !cur.empty(); cur = cur.parent_path()) {
        if (cur == cur.root_path()) break;
        if (isReparsePoint(cur)) return true;
        if (cur.parent_path() == cur) break;
    }
    return false;
}

namespace {

struct FileCloser {
    void operator()(FILE* f) const { if (f) std::fclose(f); }
};
using File = std::unique_ptr<FILE, FileCloser>;

File openRead(const fs::path& p) {
#ifdef _WIN32
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"rb");
    return File(f);
#else
    return File(std::fopen(p.c_str(), "rb"));
#endif
}

// Never overwrites an existing file (CREATE_NEW / O_EXCL); does not follow links.
class NewFile {
public:
    bool create(const fs::path& p) {
#ifdef _WIN32
        h_ = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        return h_ != INVALID_HANDLE_VALUE;
#else
        fd_ = ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
        return fd_ >= 0;
#endif
    }
    bool write(const void* d, size_t n) {
#ifdef _WIN32
        DWORD w = 0;
        return WriteFile(h_, d, DWORD(n), &w, nullptr) && w == n;
#else
        return ::write(fd_, d, n) == ssize_t(n);
#endif
    }
    bool flush() {
#ifdef _WIN32
        return FlushFileBuffers(h_) != 0;
#else
        return ::fsync(fd_) == 0;
#endif
    }
    ~NewFile() {
#ifdef _WIN32
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
#else
        if (fd_ >= 0) ::close(fd_);
#endif
    }

private:
#ifdef _WIN32
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

struct Sink {
    NewFile* out;
    proto::Sha256 sha;
    uint64_t written = 0, limit = 0;
    bool failed = false;
    const CancelFn* cancelled;
    bool cancel = false;
};

size_t sinkWrite(void* opaque, mz_uint64 /*ofs*/, const void* buf, size_t n) {
    auto* s = static_cast<Sink*>(opaque);
    if (*s->cancelled && (*s->cancelled)()) { s->cancel = true; return 0; }
    if (n > s->limit - s->written || !s->out->write(buf, n)) { s->failed = true; return 0; }
    s->sha.update(buf, n);
    s->written += n;
    return n;
}

struct Zip {
    mz_zip_archive a{};
    bool open = false;
    ~Zip() { if (open) mz_zip_reader_end(&a); }
};

}  // namespace

bool hashFile(const fs::path& p, std::string& hex, const CancelFn& cancelled) {
    File f = openRead(p);
    if (!f) return false;
    proto::Sha256 sha;
    std::vector<uint8_t> buf(1 << 16);
    size_t n;
    while ((n = std::fread(buf.data(), 1, buf.size(), f.get())) > 0) {
        if (cancelled && cancelled()) return false;
        sha.update(buf.data(), n);
    }
    if (std::ferror(f.get())) return false;
    const auto d = sha.finish();
    hex = toHex(d.data(), d.size());
    return true;
}

bool readSmallFile(const fs::path& p, std::string& out, size_t max) {
    File f = openRead(p);
    if (!f) return false;
    out.clear();
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f.get())) > 0) {
        if (out.size() + n > max) return false;
        out.append(buf, n);
    }
    return !std::ferror(f.get());
}

PackageError checkPackageHash(const fs::path& zip, const Manifest& m, const CancelFn& cancelled) {
    std::error_code ec;
    const auto size = fs::file_size(zip, ec);
    if (ec) return PackageError::Io;
    if (size != m.packageSize) return PackageError::SizeMismatch;
    std::string hex;
    if (!hashFile(zip, hex, cancelled)) return cancelled && cancelled() ? PackageError::Cancelled : PackageError::Io;
    return hex == m.packageSha256 ? PackageError::None : PackageError::HashMismatch;
}

PackageError extractPackage(const fs::path& zip, const Manifest& m, const fs::path& dest, FileList& list,
                            const CancelFn& cancelled) {
    std::error_code ec;
    if (fs::exists(dest, ec) && !fs::is_empty(dest, ec)) return PackageError::Io;
    fs::create_directories(dest, ec);
    if (ec) return PackageError::Io;
    if (hasReparseComponent(dest)) return PackageError::ReparsePoint;
    const auto space = fs::space(dest, ec);
    if (!ec && space.available < m.installedSize + 64ull * 1024 * 1024) return PackageError::NoSpace;

    File file = openRead(zip);
    if (!file) return PackageError::Io;
    Zip z;
    if (!mz_zip_reader_init_cfile(&z.a, file.get(), 0, 0)) return PackageError::BadArchive;
    z.open = true;
    const mz_uint count = mz_zip_reader_get_num_files(&z.a);
    if (count == 0 || count > kMaxFiles + 1000) return PackageError::TooBig;

    // pass 1: check every entry without writing anything
    struct Entry { mz_uint index; std::string rel; uint64_t size; bool dir; };
    std::vector<Entry> entries;
    std::set<std::string> fileKeys, dirKeys;
    uint64_t total = 0, files = 0;
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z.a, i, &st)) return PackageError::BadArchive;
        const mz_uint nameLen = mz_zip_reader_get_filename(&z.a, i, nullptr, 0);
        if (nameLen < 2 || nameLen > 260) return PackageError::UnsafeEntry;
        std::string name(nameLen, '\0');
        mz_zip_reader_get_filename(&z.a, i, name.data(), nameLen);
        name.resize(nameLen - 1);
        if (name.find('\0') != std::string::npos) return PackageError::UnsafeEntry;
        std::replace(name.begin(), name.end(), '\\', '/');   // Compress-Archive (PS 5.1) writes '\'
        // Unix symlink / special file attributes (upper 16 bits: st_mode) and the DOS reparse bit
        const uint32_t mode = (st.m_external_attr >> 16) & 0170000;
        if ((mode != 0 && mode != 0100000 && mode != 0040000) || (st.m_external_attr & 0x400))
            return PackageError::UnsafeEntry;
        if (st.m_is_encrypted || !st.m_is_supported) return PackageError::BadArchive;
        const bool dir = !name.empty() && name.back() == '/';
        if (dir) name.pop_back();
        if (name == "Sona" && dir) continue;
        if (name.compare(0, 5, kPackageRoot) != 0) return PackageError::UnsafeEntry;
        const std::string rel = name.substr(5);
        if (!safeRelativePath(rel)) return PackageError::UnsafeEntry;
        const std::string key = pathKey(rel);
        for (size_t s = key.find('/'); s != std::string::npos; s = key.find('/', s + 1)) {
            const std::string parent = key.substr(0, s);
            if (fileKeys.count(parent)) return PackageError::UnsafeEntry;
            dirKeys.insert(parent);
        }
        if (dir) {
            if (fileKeys.count(key)) return PackageError::UnsafeEntry;
            dirKeys.insert(key);
        } else {
            if (dirKeys.count(key) || !fileKeys.insert(key).second) return PackageError::UnsafeEntry;
            if (st.m_uncomp_size > m.installedSize || total > m.installedSize - st.m_uncomp_size)
                return PackageError::TooBig;
            if (st.m_uncomp_size > 1024 * 1024 && st.m_uncomp_size / 200 > st.m_comp_size) return PackageError::TooBig;
            total += st.m_uncomp_size;
            if (++files > m.fileCount + 1) return PackageError::TooBig;   // +1: sona-files.json
        }
        entries.push_back({i, rel, dir ? 0 : uint64_t(st.m_uncomp_size), dir});
    }

    // pass 2: extract
    for (const Entry& e : entries) {
        if (cancelled && cancelled()) return PackageError::Cancelled;
        const fs::path out = dest / utf8Path(e.rel);
        fs::create_directories(e.dir ? out : out.parent_path(), ec);
        if (ec) return PackageError::Io;
        if (e.dir) continue;
        NewFile nf;
        if (!nf.create(out)) return PackageError::Io;
        Sink sink{&nf, {}, 0, e.size, false, &cancelled, false};
        const bool ok = mz_zip_reader_extract_to_callback(&z.a, e.index, sinkWrite, &sink, 0) != 0;
        if (sink.cancel) return PackageError::Cancelled;
        if (!ok || sink.failed || sink.written != e.size) return sink.failed ? PackageError::Io : PackageError::BadArchive;
        if (!nf.flush()) return PackageError::Io;
    }

    std::string raw;
    if (!readSmallFile(dest / kFilesName, raw, kMaxFilesListBytes) || !parseFileList(raw, list) ||
        list.version != m.version || list.sequence != m.sequence || list.files.size() != m.fileCount)
        return PackageError::ListMismatch;
    return verifyTree(dest, list, cancelled);
}

PackageError verifyTree(const fs::path& dir, const FileList& list, const CancelFn& cancelled) {
    std::set<std::string> expected;
    for (const FileEntry& f : list.files) expected.insert(pathKey(f.path));
    std::error_code ec;
    size_t seen = 0;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (isReparsePoint(it->path())) return PackageError::ReparsePoint;
        if (it->is_directory(ec)) continue;
        const auto rel = fs::relative(it->path(), dir, ec).generic_u8string();
        const std::string key = pathKey(std::string(rel.begin(), rel.end()));
        if (key == kFilesName) continue;
        if (!expected.count(key)) return PackageError::ListMismatch;
        ++seen;
    }
    if (ec) return PackageError::Io;
    if (seen != list.files.size()) return PackageError::ListMismatch;
    for (const FileEntry& f : list.files) {
        const fs::path p = dir / utf8Path(f.path);
        const auto size = fs::file_size(p, ec);
        std::string hex;
        if (ec || size != f.size || !hashFile(p, hex, cancelled))
            return cancelled && cancelled() ? PackageError::Cancelled : PackageError::ListMismatch;
        if (hex != f.sha256) return PackageError::HashMismatch;
    }
    return PackageError::None;
}

}  // namespace sona::update
