#include "Install.h"

#include "update/Json.h"

#include <windows.h>

#include <cstdio>
#include <ctime>
#include <set>
#include <system_error>

namespace sona::updater {

namespace json = sona::update::json;
using sona::update::utf8Path;

int g_crashAfter = -1;

namespace {

const char* const kStates[] = {"NONE",      "PREPARED",     "BACKUP",      "INSTALL", "AWAIT_HEALTH",
                               "COMMITTED", "ROLLING_BACK", "ROLLED_BACK", "FAILED"};

bool present(const fs::path& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Move on the same volume (atomic rename). Bounded retry against short locks (antivirus).
bool move(const Paths& paths, const fs::path& from, const fs::path& to, bool replace) {
    if (g_crashAfter >= 0 && g_crashAfter-- == 0) TerminateProcess(GetCurrentProcess(), 99);
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), flags)) return true;
        const DWORD e = GetLastError();
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION) break;
        Sleep(250);
    }
    const auto name = to.filename().u8string();
    logLine(paths, "move failed (" + std::to_string(GetLastError()) + "): " + std::string(name.begin(), name.end()));
    return false;
}

// Sona.exe last in every phase: an interrupted install must not leave the old/new exe with an inconsistent DLL set
std::vector<std::string> exeLast(const std::vector<std::string>& files) {
    std::vector<std::string> out, exe;
    for (const auto& f : files) (sona::update::pathKey(f) == "sona.exe" ? exe : out).push_back(f);
    out.insert(out.end(), exe.begin(), exe.end());
    return out;
}

void appendList(std::string& s, const char* key, const std::vector<std::string>& v) {
    s += std::string(",\n\"") + key + "\":[";
    for (size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + json::quote(v[i]);
    s += "]";
}

}  // namespace

void logLine(const Paths& p, const std::string& text) {
    FILE* f = _wfopen(p.log().c_str(), L"ab");
    if (!f) return;
    const std::time_t now = std::time(nullptr);
    char ts[32] = {};
    std::strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
    std::fprintf(f, "%s %s\n", ts, text.c_str());
    std::fclose(f);
}

bool loadJournal(const Paths& p, Journal& j) {
    std::string raw;
    json::Value root;
    if (!sona::update::readSmallFile(p.journal(), raw, sona::update::kMaxFilesListBytes) || !json::parse(raw, root))
        return false;
    const auto* state = root.find("state");
    const auto* version = root.find("version");
    const auto* sequence = root.find("sequence");
    const auto* attempts = root.find("attempts");
    const auto* old = root.find("old");
    const auto* fresh = root.find("new");
    if (!state || !version || !sequence || !attempts || !old || !fresh) return false;
    Journal out;
    for (int i = 0; i < int(std::size(kStates)); ++i)
        if (state->string == kStates[i]) out.state = State(i);
    out.version = version->string;
    out.sequence = sequence->number;
    out.attempts = attempts->number;
    for (auto [src, dst] : {std::pair{old, &out.oldFiles}, std::pair{fresh, &out.newFiles}})
        for (const auto& v : src->items) {
            if (!sona::update::safeRelativePath(v.string)) return false;
            dst->push_back(v.string);
        }
    if (out.state == State::None) return false;
    j = std::move(out);
    return true;
}

bool saveJournal(const Paths& p, const Journal& j) {
    std::string s = "{\"state\":\"" + std::string(kStates[int(j.state)]) + "\",\"version\":" + json::quote(j.version) +
                    ",\"sequence\":" + std::to_string(j.sequence) + ",\"attempts\":" + std::to_string(j.attempts);
    appendList(s, "old", j.oldFiles);
    appendList(s, "new", j.newFiles);
    s += "}\n";
    const fs::path tmp = p.staging / L"journal.tmp";
    const HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const bool ok = WriteFile(h, s.data(), DWORD(s.size()), &w, nullptr) && w == s.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) return false;
    // Same bounded retry as move(): a reader without delete sharing (antivirus, indexer) blocks the replace briefly
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (MoveFileExW(tmp.c_str(), p.journal().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD e = GetLastError();
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION) break;
        Sleep(250);
    }
    logLine(p, "journal could not be written (" + std::to_string(GetLastError()) + ")");
    return false;
}

std::string preflight(const Paths& p, const Journal& j) {
    std::set<std::string> owned;
    for (const auto& f : j.oldFiles) owned.insert(sona::update::pathKey(f));
    auto linkOnPath = [&](const std::string& rel) {
        fs::path cur = p.install;
        for (const auto& part : utf8Path(rel)) {
            cur /= part;
            if (sona::update::isReparsePoint(cur)) return true;
        }
        return false;
    };
    for (const auto& f : j.newFiles) {
        if (linkOnPath(f)) return "link: " + f;
        const fs::path target = p.install / utf8Path(f);
        // Never overwrite a file not in the list (the user's own)
        if (present(target) && !owned.count(sona::update::pathKey(f))) return "conflicts with a user file: " + f;
        std::error_code ec;
        if (fs::is_directory(target, ec)) return "folder conflict: " + f;
        for (fs::path d = target.parent_path(); d != p.install && !d.empty(); d = d.parent_path())
            if (present(d) && !fs::is_directory(d, ec)) return "file/folder conflict: " + f;
    }
    for (const auto& f : j.oldFiles) {
        if (linkOnPath(f)) return "link: " + f;
        const fs::path path = p.install / utf8Path(f);
        if (!present(path)) continue;
        // is it movable (write permission + lock): open with DELETE access
        const HANDLE h = CreateFileW(path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return "file in use or no write permission: " + f;
        CloseHandle(h);
        if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_READONLY) return "salt okunur dosya: " + f;
    }
    return {};
}

bool applyFiles(const Paths& p, Journal& j) {
    j.state = State::Backup;
    if (!saveJournal(p, j)) return false;
    for (const auto& f : exeLast(j.oldFiles)) {
        const fs::path from = p.install / utf8Path(f);
        if (present(from) && !move(p, from, p.backupDir() / utf8Path(f), false)) return false;
    }
    j.state = State::Install;
    if (!saveJournal(p, j)) return false;
    for (const auto& f : exeLast(j.newFiles))
        if (!move(p, p.newDir() / utf8Path(f), p.install / utf8Path(f), false)) return false;
    j.state = State::AwaitHealth;
    return saveJournal(p, j);
}

bool rollback(const Paths& p, Journal& j) {
    if (j.attempts >= 3) {
        j.state = State::Failed;
        saveJournal(p, j);
        return false;
    }
    ++j.attempts;
    j.state = State::RollingBack;
    saveJournal(p, j);
    bool ok = true;
    // A: move the new files already put in place back to staging (if not under new\ it was moved)
    for (const auto& f : j.newFiles) {
        const fs::path staged = p.newDir() / utf8Path(f), live = p.install / utf8Path(f);
        if (!present(staged) && present(live)) ok = move(p, live, staged, false) && ok;
    }
    // B: put the backup back
    for (const auto& f : j.oldFiles) {
        const fs::path saved = p.backupDir() / utf8Path(f);
        if (present(saved)) ok = move(p, saved, p.install / utf8Path(f), true) && ok;
    }
    if (ok) {
        // empty folders created by the new version
        for (const auto& f : j.newFiles)
            for (fs::path d = (p.install / utf8Path(f)).parent_path(); d != p.install && !d.empty(); d = d.parent_path())
                if (!RemoveDirectoryW(d.c_str())) break;
        j.state = State::RolledBack;
    }
    return saveJournal(p, j) && ok;
}

void commit(const Paths& p, Journal& j) {
    j.state = State::Committed;
    saveJournal(p, j);
    // folders left empty by old files not in the new version
    for (const auto& f : j.oldFiles)
        for (fs::path d = (p.install / utf8Path(f)).parent_path(); d != p.install && !d.empty(); d = d.parent_path())
            if (!RemoveDirectoryW(d.c_str())) break;
}

}  // namespace sona::updater
