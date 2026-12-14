#pragma once

#include <cstdint>

namespace platform {

enum class ThreadPriority { Normal, AboveNormal, High, Realtime };

// Once at application start: Winsock, process priority etc.
void initialize();
void shutdown();

// Active media lifecycle (P-01): callers are counted while in a voice channel, streaming or watching.
// First begin: 1 ms timer resolution + leaving Windows 11 power throttling (ignoring timer resolution,
// EcoQoS). Last end: back to the system default (no high resolution timer left while idle).
// Callable from any thread; begin/end must be paired. On other platforms it only counts.
void beginMediaActivity();
void endMediaActivity();
int mediaActivityCount();

// RAII helper (not copyable)
class MediaActivity {
public:
    MediaActivity() { beginMediaActivity(); }
    ~MediaActivity() { endMediaActivity(); }
    MediaActivity(const MediaActivity&) = delete;
    MediaActivity& operator=(const MediaActivity&) = delete;
};

void setCurrentThreadPriority(ThreadPriority p);
void setCurrentThreadName(const char* name);

// Windows 10/11: dark title bar
void applyDarkTitleBar(uintptr_t nativeWindowHandle);

// Global key state for push-to-talk (global only on Windows)
bool isNativeKeyDown(uint32_t nativeVirtualKey);
bool supportsGlobalKeyPolling();

uint64_t nowMs();      // unix epoch ms
uint64_t monotonicUs(); // monoton mikrosaniye

// Windows: index of the DXGI adapter driving the monitor at the given desktop point (-1: not found / other platforms)
int adapterIndexForPoint(int x, int y);

} // namespace platform
