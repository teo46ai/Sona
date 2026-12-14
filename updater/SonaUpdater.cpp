// =============================================================================
//  SonaUpdater — small standalone updater that runs only during an update.
//  NOT a general purpose tool: the target folder is the parent of staging (Sona.exe + sona-files.json required), it installs only
//  the signed package and starts only <install>\Sona.exe with a fixed argument.
//
//    --install --staging <install\.sona-update> --parent-pid N --token <32 hex> [--lang tr|en] [--quiet]
//    --recover [--staging <...>] [--relaunch]         roll back a half done install
//    --verify <manifest> <signature> <package.zip>    release readiness check (installs nothing)
// =============================================================================
#include "Install.h"

#include "update/TrustRoot.h"
#include "update/UpdatePolicy.h"

#include <windows.h>

#include <shellapi.h>
#include <tlhelp32.h>

#include <cstdio>
#include <ctime>
#include <string>
#include <system_error>
#include <vector>

using namespace sona::updater;
namespace up = sona::update;

namespace {

bool g_english = false, g_quiet = false, g_noRunOnce = false;
DWORD g_healthTimeoutMs = 90000;

enum class Msg { Rejected, StillRunning, Blocked, InstallFailed, RolledBack, Broken };

void show(Msg m, const std::string& detail = {}) {
    if (g_quiet) return;
    static const wchar_t* const tr[] = {
        L"Güncelleme paketi doğrulanamadı; kurulum yapılmadı.",
        L"Sona kapanmadığı için güncelleme yapılmadı.",
        L"Güncelleme kurulamadı; kurulum klasörü değiştirilmedi.",
        L"Güncelleme kurulamadı; önceki sürüm geri yüklendi.",
        L"Yeni sürüm başlatılamadı; önceki sürüm geri yüklendi.",
        L"Güncelleme geri alınamadı. Kurulum klasöründeki .sona-update\\backup klasörüne bakın ya da Sona'yı yeniden indirin.",
    };
    static const wchar_t* const en[] = {
        L"The update package could not be verified; nothing was installed.",
        L"Sona did not exit, so the update was not installed.",
        L"The update could not be installed; the installation folder was not changed.",
        L"The update could not be installed; the previous version was restored.",
        L"The new version failed to start; the previous version was restored.",
        L"The update could not be rolled back. See .sona-update\\backup in the installation folder or download Sona again.",
    };
    std::wstring text = (g_english ? en : tr)[int(m)];
    if (!detail.empty()) text += L"\n\n" + up::utf8Path(detail).wstring();
    MessageBoxW(nullptr, text.c_str(), L"Sona", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}

std::wstring quoted(const fs::path& p) { return L"\"" + p.wstring() + L"\""; }

bool launch(const fs::path& exe, const std::wstring& args, HANDLE* process = nullptr) {
    std::wstring cmd = quoted(exe) + L" " + args;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        exe.parent_path().c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    if (process) *process = pi.hProcess;
    else CloseHandle(pi.hProcess);
    return true;
}

// Is there a process running from the install folder (staging excluded)
bool runningFromInstall(const Paths& p) {
    const std::wstring root = p.install.wstring() + L"\\", skip = p.staging.wstring() + L"\\";
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{sizeof(e)};
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &e); ok && !found; ok = Process32NextW(snap, &e)) {
        if (e.th32ProcessID == GetCurrentProcessId()) continue;
        const HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (!h) continue;
        wchar_t path[1024];
        DWORD len = 1024;
        if (QueryFullProcessImageNameW(h, 0, path, &len)) {
            auto under = [&](const std::wstring& dir) {
                return len > dir.size() &&
                       CompareStringOrdinal(path, int(dir.size()), dir.c_str(), int(dir.size()), TRUE) == CSTR_EQUAL;
            };
            found = under(root) && !under(skip);
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return found;
}

void runOnce(const Paths& p, bool add) {
    if (g_noRunOnce) return;
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce", 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    if (add) {
        const std::wstring cmd = quoted(p.staging / L"run" / L"SonaUpdater.exe") + L" --recover";
        RegSetValueExW(key, L"SonaUpdateRecover", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                       DWORD((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"SonaUpdateRecover");
    }
    RegCloseKey(key);
}

// One updater per installation (the client also probes this name for "is an update running")
HANDLE lockInstall(const Paths& p) {
    std::wstring key = p.install.wstring();
    CharLowerBuffW(key.data(), DWORD(key.size()));
    const std::string utf(reinterpret_cast<const char*>(key.data()), key.size() * sizeof(wchar_t));
    uint64_t h = 1469598103934665603ull;   // FNV-1a: name generation only
    for (const char c : utf) h = (h ^ uint8_t(c)) * 1099511628211ull;
    const std::wstring name = L"Local\\SonaUpdater-" + std::to_wstring(h);
    const HANDLE m = CreateMutexW(nullptr, FALSE, name.c_str());
    if (!m) return nullptr;
    const DWORD w = WaitForSingleObject(m, 0);
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) { CloseHandle(m); return nullptr; }
    return m;
}

bool resolvePaths(const fs::path& staging, Paths& p) {
    std::error_code ec;
    fs::path s = fs::absolute(staging, ec).lexically_normal();
    if (ec) return false;
    if (s.filename().empty()) s = s.parent_path();
    if (s.filename() != L".sona-update") return false;
    p.staging = s;
    p.install = s.parent_path();
    return fs::is_directory(s, ec) && !up::hasReparseComponent(s);
}

void cleanStaging(const Paths& p) {
    std::error_code ec;
    fs::remove_all(p.newDir(), ec);
    fs::remove_all(p.backupDir(), ec);
    for (const wchar_t* f : {L"package.zip", L"manifest.json", L"manifest.sig", L"journal.tmp"})
        fs::remove(p.staging / f, ec);
    for (const auto& e : fs::directory_iterator(p.staging, ec))
        if (e.path().filename().wstring().rfind(L"health-", 0) == 0) fs::remove(e.path(), ec);
}

int doRollback(const Paths& p, Journal& j, Msg message, bool relaunch) {
    logLine(p, "rolling back");
    if (!rollback(p, j)) {
        logLine(p, "rollback failed");
        show(Msg::Broken);
        return 4;
    }
    runOnce(p, false);
    std::error_code ec;
    fs::remove_all(p.newDir(), ec);
    logLine(p, "previous version restored");
    show(message);
    if (relaunch) launch(p.install / L"Sona.exe", L"--update-rolledback=" + std::to_wstring(j.sequence));
    return 3;
}

int recover(const Paths& p, bool relaunch) {
    auto restart = [&] { if (relaunch) launch(p.install / L"Sona.exe", L""); };
    Journal j;
    if (!loadJournal(p, j)) return 0;
    if (j.state == State::Committed || j.state == State::RolledBack) { runOnce(p, false); return 0; }
    if (j.state == State::Prepared) {   // no file moved yet
        j.state = State::RolledBack;
        saveJournal(p, j);
        runOnce(p, false);
        cleanStaging(p);
        restart();
        return 0;
    }
    if (j.state == State::Failed) { show(Msg::Broken); return 4; }
    for (int i = 0; i < 40 && runningFromInstall(p); ++i) Sleep(250);
    if (runningFromInstall(p)) return 2;   // Sona is open: do not touch, try again at the next start
    const int rc = doRollback(p, j, Msg::RolledBack, false);
    if (rc == 3) restart();
    return rc;
}

int install(const Paths& p, DWORD parentPid, const std::wstring& token) {
    // Take the parent handle at once (against PID reuse)
    const HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);

    Journal previous;
    if (loadJournal(p, previous) && previous.state != State::Committed && previous.state != State::RolledBack &&
        previous.state != State::Prepared) {
        logLine(p, "an unfinished install exists; --recover is needed first");
        show(Msg::Blocked);
        return 2;
    }

    std::string raw, sig, installedRaw;
    up::Manifest m;
    up::FileList installed, fresh;
    if (!up::readSmallFile(p.staging / L"manifest.json", raw, up::kMaxManifestBytes) ||
        !up::readSmallFile(p.staging / L"manifest.sig", sig, up::kMaxSignatureBytes) ||
        !up::readSmallFile(p.install / up::kFilesName, installedRaw, up::kMaxFilesListBytes) ||
        !up::parseFileList(installedRaw, installed) || !fs::exists(p.install / L"Sona.exe")) {
        logLine(p, "manifest or install list could not be read");
        show(Msg::Rejected);
        return 2;
    }
    const auto err = up::verifyManifest(raw, sig, up::trustedKeys(), m);
    if (err != up::ManifestError::None) {
        logLine(p, std::string("manifest reddedildi: ") + up::errorName(err));
        show(Msg::Rejected, up::errorName(err));
        return 2;
    }
    up::Context ctx;
    ctx.platform = "windows";
    ctx.arch = "x64";
    ctx.currentVersion = installed.version;
    ctx.currentSequence = installed.sequence;
    ctx.betaChannel = true;   // the channel was chosen in the client
    ctx.manual = true;
    ctx.now = int64_t(std::time(nullptr));
    const auto verdict = up::evaluate(m, ctx);
    if (verdict != up::Verdict::Available) {
        logLine(p, std::string("not installed: ") + up::verdictName(verdict));
        show(Msg::Rejected, up::verdictName(verdict));
        return 2;
    }

    std::error_code ec;
    fs::remove_all(p.newDir(), ec);
    fs::remove_all(p.backupDir(), ec);
    auto pe = up::checkPackageHash(p.staging / L"package.zip", m);
    if (pe == up::PackageError::None) pe = up::extractPackage(p.staging / L"package.zip", m, p.newDir(), fresh);
    if (pe != up::PackageError::None) {
        logLine(p, std::string("paket reddedildi: ") + up::errorName(pe));
        cleanStaging(p);
        show(Msg::Rejected, up::errorName(pe));
        return 2;
    }

    // wait for Sona to close the normal way; NO force close
    const bool exited = !parent || WaitForSingleObject(parent, 120000) == WAIT_OBJECT_0;
    if (parent) CloseHandle(parent);
    for (int i = 0; exited && i < 40 && runningFromInstall(p); ++i) Sleep(250);
    if (!exited || runningFromInstall(p)) {
        logLine(p, "Sona is still running; nothing installed");
        show(Msg::StillRunning);
        return 2;
    }

    Journal j;
    j.state = State::Prepared;
    j.version = m.version;
    j.sequence = m.sequence;
    for (const auto& f : installed.files) j.oldFiles.push_back(f.path);
    for (const auto& f : fresh.files) j.newFiles.push_back(f.path);
    j.oldFiles.push_back(up::kFilesName);
    j.newFiles.push_back(up::kFilesName);

    std::string problem = preflight(p, j);
    // staging is verified again right before installing
    if (problem.empty() && up::verifyTree(p.newDir(), fresh) != up::PackageError::None) problem = "staging has changed";
    if (!problem.empty() || !saveJournal(p, j)) {
        logLine(p, "not installed: " + (problem.empty() ? std::string("journal could not be written") : problem));
        cleanStaging(p);
        show(Msg::Blocked, problem);
        launch(p.install / L"Sona.exe", L"--update-rolledback=" + std::to_wstring(m.sequence));
        return 2;
    }

    runOnce(p, true);
    if (!applyFiles(p, j)) return doRollback(p, j, Msg::RolledBack, true);
    logLine(p, "dosyalar kuruldu: " + m.version);

    const fs::path health = p.staging / (L"health-" + token + L".ok");
    fs::remove(health, ec);
    HANDLE child = nullptr;
    if (!launch(p.install / L"Sona.exe", L"--update-health=" + token, &child))
        return doRollback(p, j, Msg::InstallFailed, true);
    bool healthy = false;
    for (const ULONGLONG start = GetTickCount64(); GetTickCount64() - start < g_healthTimeoutMs;) {
        const bool dead = WaitForSingleObject(child, 200) == WAIT_OBJECT_0;
        healthy = fs::exists(health, ec);
        if (healthy || dead) break;
    }
    if (!healthy) {
        // Only a process this updater just started that never reported healthy is terminated
        if (WaitForSingleObject(child, 0) != WAIT_OBJECT_0) {
            TerminateProcess(child, 1);
            WaitForSingleObject(child, 5000);
        }
        CloseHandle(child);
        logLine(p, "the new version did not report healthy");
        return doRollback(p, j, Msg::InstallFailed, true);
    }
    CloseHandle(child);
    commit(p, j);
    runOnce(p, false);
    cleanStaging(p);
    logLine(p, "update finished: " + m.version);
    return 0;
}

int verifyOnly(const fs::path& manifest, const fs::path& signature, const fs::path& zip) {
    std::string raw, sig;
    up::Manifest m;
    if (!up::readSmallFile(manifest, raw, up::kMaxManifestBytes) ||
        !up::readSmallFile(signature, sig, up::kMaxSignatureBytes))
        return 2;
    const auto err = up::verifyManifest(raw, sig, up::trustedKeys(), m);
    if (err != up::ManifestError::None) { std::printf("manifest: %s\n", up::errorName(err)); return 2; }
    up::FileList list;
    std::error_code ec;
    const fs::path tmp = fs::temp_directory_path(ec) / (L"sona-verify-" + std::to_wstring(GetCurrentProcessId()));
    auto pe = up::checkPackageHash(zip, m);
    if (pe == up::PackageError::None) pe = up::extractPackage(zip, m, tmp, list);
    fs::remove_all(tmp, ec);
    std::printf("package: %s\n", up::errorName(pe));
    return pe == up::PackageError::None ? 0 : 2;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    const std::vector<std::wstring> args(argv + 1, argv + argc);
    LocalFree(argv);
    g_english = PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_TURKISH;

    std::wstring mode, staging, token;
    std::vector<std::wstring> files;
    DWORD parentPid = 0;
    bool relaunch = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        const bool more = i + 1 < args.size();
        if (a == L"--install" || a == L"--recover" || a == L"--verify") mode = a;
        else if (a == L"--staging" && more) staging = args[++i];
        else if (a == L"--parent-pid" && more) parentPid = wcstoul(args[++i].c_str(), nullptr, 10);
        else if (a == L"--token" && more) token = args[++i];
        else if (a == L"--lang" && more) g_english = args[++i] != L"tr";
        else if (a == L"--quiet") g_quiet = true;
        else if (a == L"--relaunch") relaunch = true;
#ifdef TELSIZ_UPDATE_TEST_KEYS
        else if (a == L"--test-no-runonce") g_noRunOnce = true;
        else if (a.rfind(L"--test-crash-after=", 0) == 0) g_crashAfter = _wtoi(a.c_str() + 19);
        else if (a.rfind(L"--test-health-timeout=", 0) == 0) g_healthTimeoutMs = DWORD(_wtoi(a.c_str() + 22)) * 1000;
#endif
        else if (mode == L"--verify") files.push_back(a);
        else return 1;
    }

    if (mode == L"--verify") return files.size() == 3 ? verifyOnly(files[0], files[1], files[2]) : 1;

    if (mode == L"--recover" && staging.empty()) {
        wchar_t self[1024];
        const DWORD n = GetModuleFileNameW(nullptr, self, 1024);
        const fs::path dir = fs::path(std::wstring(self, n)).parent_path();
        staging = dir.filename() == L"run" ? dir.parent_path().wstring() : (dir / L".sona-update").wstring();
    }
    Paths p;
    if (staging.empty() || !resolvePaths(staging, p)) return 1;
    // the working directory is kept outside the install; no open handle in folders to be moved
    SetCurrentDirectoryW(p.staging.c_str());
    const HANDLE lock = lockInstall(p);
    if (!lock) return 1;
    int rc = 1;
    if (mode == L"--recover") rc = recover(p, relaunch);
    else if (mode == L"--install" && parentPid && token.size() == 32 &&
             token.find_first_not_of(L"0123456789abcdef") == std::wstring::npos)
        rc = install(p, parentPid, token);
    ReleaseMutex(lock);
    CloseHandle(lock);
    return rc;
}
