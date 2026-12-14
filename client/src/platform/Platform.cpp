#include "Platform.h"

#include <chrono>
#include <mutex>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <windows.h>
#  include <dwmapi.h>
#  include <timeapi.h>
#  include <dxgi.h>
#else
#  include <pthread.h>
#  include <sched.h>
#endif

namespace platform {

namespace {
std::mutex g_mediaMutex;
int g_mediaCount = 0;

void applyMediaTiming(bool on) {
#ifdef _WIN32
    if (on) timeBeginPeriod(1);   // 1 ms resolution for sleeps/timers (packet pacing, capture)
    else timeEndPeriod(1);
#  if defined(PROCESS_POWER_THROTTLING_CURRENT_VERSION) && defined(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)
    // Windows 11: in a minimized/occluded/invisible process timeBeginPeriod is ignored after a few
    // seconds (measured sleep 1.5 ms -> 15.5 ms, bench_video sleep). While streaming full screen games the pacer
    // was squeezed to ~15 Mbps and 60 fps capture timing broke. While media runs, timer resolution
    // and execution speed throttling (EcoQoS) are opted out; control returns to the system afterwards (ControlMask 0).
    // On old Windows the call fails and has no effect.
    PROCESS_POWER_THROTTLING_STATE pt{};
    pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pt.ControlMask = on ? PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION | PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    pt.StateMask = 0;   // when on: the controlled behaviours are OFF (resolution honoured, speed not throttled)
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof(pt));
#  endif
#else
    (void)on;
#endif
}
} // namespace

void beginMediaActivity() {
    std::lock_guard lk(g_mediaMutex);
    if (g_mediaCount++ == 0) applyMediaTiming(true);
}

void endMediaActivity() {
    std::lock_guard lk(g_mediaMutex);
    if (g_mediaCount > 0 && --g_mediaCount == 0) applyMediaTiming(false);
}

int mediaActivityCount() {
    std::lock_guard lk(g_mediaMutex);
    return g_mediaCount;
}

void initialize() {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
#endif
}

void shutdown() {
    {
        std::lock_guard lk(g_mediaMutex);
        if (g_mediaCount > 0) applyMediaTiming(false);   // if unmatched begins remain
        g_mediaCount = 0;
    }
#ifdef _WIN32
    WSACleanup();
#endif
}

void setCurrentThreadPriority(ThreadPriority p) {
#ifdef _WIN32
    int prio = THREAD_PRIORITY_NORMAL;
    switch (p) {
    case ThreadPriority::Normal: prio = THREAD_PRIORITY_NORMAL; break;
    case ThreadPriority::AboveNormal: prio = THREAD_PRIORITY_ABOVE_NORMAL; break;
    case ThreadPriority::High: prio = THREAD_PRIORITY_HIGHEST; break;
    case ThreadPriority::Realtime: prio = THREAD_PRIORITY_TIME_CRITICAL; break;
    }
    SetThreadPriority(GetCurrentThread(), prio);
#else
    // On Linux real time priority needs root/rtkit; settle for nice.
    if (p == ThreadPriority::Realtime || p == ThreadPriority::High) {
        sched_param sp{};
        sp.sched_priority = p == ThreadPriority::Realtime ? 10 : 5;
        if (pthread_setschedparam(pthread_self(), SCHED_RR, &sp) != 0) {
            // without permission continue silently at normal priority
        }
    }
#endif
}

void setCurrentThreadName(const char* name) {
#ifdef _WIN32
    using SetDesc = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static auto fn = reinterpret_cast<SetDesc>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (fn) {
        wchar_t wname[64];
        int i = 0;
        for (; name[i] && i < 63; ++i) wname[i] = wchar_t(name[i]);
        wname[i] = 0;
        fn(GetCurrentThread(), wname);
    }
#elif defined(__linux__)
    char buf[16];
    int i = 0;
    for (; name[i] && i < 15; ++i) buf[i] = name[i];
    buf[i] = 0;
    pthread_setname_np(pthread_self(), buf);
#else
    (void)name;
#endif
}

void applyDarkTitleBar(uintptr_t hwnd) {
#ifdef _WIN32
    // Windows 11: rounded corners on the frameless window too (DWMWA_WINDOW_CORNER_PREFERENCE=33, ROUND=2)
    const int round = 2;
    DwmSetWindowAttribute(reinterpret_cast<HWND>(hwnd), 33, &round, sizeof(round));
    BOOL dark = TRUE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 (Win10 20H1+), 19 on older versions
    if (FAILED(DwmSetWindowAttribute(reinterpret_cast<HWND>(hwnd), 20, &dark, sizeof(dark))))
        DwmSetWindowAttribute(reinterpret_cast<HWND>(hwnd), 19, &dark, sizeof(dark));
#else
    (void)hwnd;
#endif
}

bool isNativeKeyDown(uint32_t vk) {
#ifdef _WIN32
    if (vk == 0) return false;
    return (GetAsyncKeyState(int(vk)) & 0x8000) != 0;
#else
    (void)vk;
    return false;
#endif
}

bool supportsGlobalKeyPolling() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

uint64_t nowMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

uint64_t monotonicUs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

} // namespace platform

namespace platform {
int adapterIndexForPoint(int x, int y) {
#ifdef _WIN32
    POINT pt{x, y};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f))) || !f) return -1;
    int found = -1;
    for (UINT a = 0; found < 0; ++a) {
        IDXGIAdapter1* ad = nullptr;
        if (f->EnumAdapters1(a, &ad) == DXGI_ERROR_NOT_FOUND) break;
        for (UINT o = 0;; ++o) {
            IDXGIOutput* out = nullptr;
            if (ad->EnumOutputs(o, &out) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC d{};
            out->GetDesc(&d);
            out->Release();
            if (d.Monitor == mon) { found = int(a); break; }
        }
        ad->Release();
    }
    f->Release();
    return found;
#else
    (void)x;
    (void)y;
    return -1;
#endif
}
} // namespace platform
