#include "AppIdentity.h"

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <objbase.h>
#  include <shobjidl.h>
#  include <shlobj.h>
#  include <propvarutil.h>
#  include <string>
#  include <iterator>
#  include <thread>

namespace {

constexpr const wchar_t* kAppId = L"Sona.Desktop";
// kPkeyAppUserModelId ({9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, 5) — our own definition without linking the library
const PROPERTYKEY kPkeyAppUserModelId = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
constexpr const wchar_t* kLinkName = L"Sona.lnk";
std::wstring gDescription = L"Sona";

std::wstring exePath() {
    std::wstring p(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, p.data(), DWORD(p.size()));
        if (n == 0) return {};
        if (n < p.size()) { p.resize(n); return p; }
        p.resize(p.size() * 2);
    }
}

std::wstring knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &raw)) && raw) out = raw;
    if (raw) CoTaskMemFree(raw);
    return out;
}

// Does the existing shortcut point to the same exe and the same application id?
bool linkIsCurrent(const std::wstring& linkPath, const std::wstring& target) {
    if (GetFileAttributesW(linkPath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    bool ok = false;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
        if (SUCCEEDED(file->Load(linkPath.c_str(), STGM_READ))) {
            wchar_t cur[MAX_PATH * 2] = {};
            if (SUCCEEDED(link->GetPath(cur, int(std::size(cur)), nullptr, SLGP_RAWPATH)) &&
                CompareStringOrdinal(cur, -1, target.c_str(), -1, TRUE) == CSTR_EQUAL) {
                IPropertyStore* store = nullptr;
                if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
                    PROPVARIANT pv;
                    PropVariantInit(&pv);
                    if (SUCCEEDED(store->GetValue(kPkeyAppUserModelId, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal)
                        ok = wcscmp(pv.pwszVal, kAppId) == 0;
                    PropVariantClear(&pv);
                    store->Release();
                }
            }
        }
        file->Release();
    }
    link->Release();
    return ok;
}

bool writeLink(const std::wstring& linkPath, const std::wstring& target) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    std::wstring dir = target;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(dir.c_str());
    link->SetIconLocation(target.c_str(), 0);
    link->SetDescription(gDescription.c_str());

    bool ok = false;
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
        PROPVARIANT pv;
        if (SUCCEEDED(InitPropVariantFromString(kAppId, &pv))) {
            if (SUCCEEDED(store->SetValue(kPkeyAppUserModelId, pv))) store->Commit();
            PropVariantClear(&pv);
        }
        store->Release();
    }
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
        ok = SUCCEEDED(file->Save(linkPath.c_str(), TRUE));
        file->Release();
    }
    link->Release();
    if (ok) SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, linkPath.c_str(), nullptr);
    return ok;
}

struct ComScope {
    bool owns = false;
    ComScope() { owns = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)); }
    ~ComScope() { if (owns) CoUninitialize(); }
};

} // namespace

namespace platform {

void setAppUserModelId() { SetCurrentProcessExplicitAppUserModelID(kAppId); }

void setShortcutDescription(const std::wstring& text) { gDescription = text; }

void syncStartMenuShortcut(bool enable) {
    std::thread([enable] {
        ComScope com;
        const std::wstring programs = knownFolder(FOLDERID_Programs);
        const std::wstring target = exePath();
        if (programs.empty() || target.empty()) return;
        const std::wstring linkPath = programs + L"\\" + kLinkName;
        if (!enable) {
            if (DeleteFileW(linkPath.c_str())) SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, linkPath.c_str(), nullptr);
            return;
        }
        if (!linkIsCurrent(linkPath, target)) writeLink(linkPath, target);
    }).detach();
}

bool createDesktopShortcut() {
    ComScope com;
    const std::wstring desktop = knownFolder(FOLDERID_Desktop);
    const std::wstring target = exePath();
    if (desktop.empty() || target.empty()) return false;
    return writeLink(desktop + L"\\" + kLinkName, target);
}

bool shortcutsSupported() { return true; }

bool setAutostart(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0,
                        KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    bool ok;
    if (enable) {
        const std::wstring cmd = L"\"" + exePath() + L"\" --autostart";
        ok = RegSetValueExW(key, L"Sona", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                            DWORD((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    } else {
        const LSTATUS st = RegDeleteValueW(key, L"Sona");
        ok = st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND;
    }
    RegCloseKey(key);
    return ok;
}

namespace {
constexpr const wchar_t* kExtKey = L"Software\\Classes\\.sona";
constexpr const wchar_t* kProgId = L"Sona.Connection";
constexpr const wchar_t* kProgKey = L"Software\\Classes\\Sona.Connection";

std::wstring defaultValue(HKEY root, const wchar_t* key) {
    wchar_t buf[256] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    return RegGetValueW(root, key, nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS ? std::wstring(buf) : std::wstring();
}
bool setDefault(const std::wstring& key, const std::wstring& value) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, REG_SZ, value.c_str(),
                           DWORD((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
}  // namespace

bool fileAssociated() { return defaultValue(HKEY_CURRENT_USER, kExtKey) == kProgId; }

bool setFileAssociation(bool enable) {
    const std::wstring owner = defaultValue(HKEY_CLASSES_ROOT, L".sona");
    bool ok = true;
    if (enable) {
        if (!owner.empty() && owner != kProgId) return false;
        const std::wstring exe = exePath();
        ok = !exe.empty() && setDefault(std::wstring(kProgKey) + L"\\shell\\open\\command", L"\"" + exe + L"\" \"%1\"") &&
             setDefault(std::wstring(kProgKey) + L"\\DefaultIcon", L"\"" + exe + L"\",0") &&
             setDefault(kProgKey, L"Sona") && setDefault(kExtKey, kProgId);
    } else {
        if (fileAssociated()) RegDeleteKeyValueW(HKEY_CURRENT_USER, kExtKey, nullptr);
        RegDeleteTreeW(HKEY_CURRENT_USER, kProgKey);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return ok;
}

} // namespace platform

#else

namespace platform {
void setAppUserModelId() {}
void syncStartMenuShortcut(bool) {}
void setShortcutDescription(const std::wstring&) {}
bool createDesktopShortcut() { return false; }
bool shortcutsSupported() { return false; }
bool setAutostart(bool) { return false; }
bool fileAssociated() { return false; }
bool setFileAssociation(bool) { return false; }
} // namespace platform

#endif

#include <cstring>
namespace platform {
bool launchedByAutostart(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (argv[i] && std::strcmp(argv[i], "--autostart") == 0) return true;
    return false;
}
} // namespace platform
