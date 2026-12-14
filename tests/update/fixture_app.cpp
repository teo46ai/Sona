// Fake "Sona.exe" for the update_updater test. behavior.txt beside it sets the behaviour: healthy | crash | hang.
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int) {
    wchar_t self[1024];
    const DWORD n = GetModuleFileNameW(nullptr, self, 1024);
    const fs::path dir = fs::path(std::wstring(self, n)).parent_path();
    const std::wstring args = cmd ? cmd : L"";
    if (FILE* f = _wfopen((dir / L".sona-update" / L"launched.log").c_str(), L"ab")) {
        std::fprintf(f, "%ls\n", args.c_str());
        std::fclose(f);
    }
    char behavior[16] = "healthy";
    if (FILE* f = _wfopen((dir / L"behavior.txt").c_str(), L"rb")) {
        const size_t r = std::fread(behavior, 1, sizeof(behavior) - 1, f);
        behavior[r] = 0;
        std::fclose(f);
    }
    if (std::string(behavior) == "hang") {
        Sleep(60000);   // ends by itself (no test leftover)
        return 0;
    }
    const size_t at = args.find(L"--update-health=");
    if (at == std::wstring::npos) return 0;
    if (std::string(behavior) == "crash") return 3;
    const std::wstring token = args.substr(at + 16, 32);
    if (FILE* f = _wfopen((dir / L".sona-update" / (L"health-" + token + L".ok")).c_str(), L"wb")) std::fclose(f);
    return 0;
}
