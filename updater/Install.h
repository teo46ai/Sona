#pragma once
// Transactional install: journal, backup, activation, rollback. Touches only files listed in sona-files.json.

#include "update/Package.h"

#include <string>
#include <vector>

namespace sona::updater {

namespace fs = std::filesystem;

struct Paths {
    fs::path install, staging;
    fs::path newDir() const { return staging / L"new"; }
    fs::path backupDir() const { return staging / L"backup"; }
    fs::path journal() const { return staging / L"journal.json"; }
    fs::path log() const { return staging / L"updater.log"; }
};

enum class State { None, Prepared, Backup, Install, AwaitHealth, Committed, RollingBack, RolledBack, Failed };

struct Journal {
    State state = State::None;
    std::string version;
    uint64_t sequence = 0;
    uint64_t attempts = 0;           // rollback attempts (loop guard)
    std::vector<std::string> oldFiles, newFiles;
};

void logLine(const Paths& p, const std::string& text);
bool loadJournal(const Paths& p, Journal& j);
bool saveJournal(const Paths& p, const Journal& j);   // temporary file + atomic replace + flush

// Conflict/link/lock check in the install folder before writing. Empty string: no problem.
std::string preflight(const Paths& p, const Journal& j);
// PREPARED → BACKUP → INSTALL → AWAIT_HEALTH. false on error (the caller rolls back).
bool applyFiles(const Paths& p, Journal& j);
// Can be called safely (and repeatedly) from every phase.
bool rollback(const Paths& p, Journal& j);
void commit(const Paths& p, Journal& j);

extern int g_crashAfter;   // test: kill the process after this many file operations (<0 off)

}  // namespace sona::updater
