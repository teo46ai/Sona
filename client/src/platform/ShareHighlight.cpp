#include "ShareHighlight.h"

#include <QGuiApplication>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {

#ifdef _WIN32
class WinSurface final : public ShareHighlight::Surface {
public:
    ~WinSurface() override { destroy(); }

    int dpi(const QRect& b) override {
        const HWND probe = window(QRect(b.topLeft(), QSize(1, 1)));
        if (!probe) return 96;
        const UINT d = GetDpiForWindow(probe);
        DestroyWindow(probe);
        return d ? int(d) : 96;
    }
    bool create(const std::array<QRect, 4>& strips) override {
        destroy();
        for (int i = 0; i < 4; ++i) {
            w_[i] = window(strips[i]);
            if (!w_[i]) {
                destroy();
                return false;
            }
        }
        return true;
    }
    bool excludeFromCapture() override {
        // Before Windows 10 2004 the same flag paints the window black in captures, so it is not enough.
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        const auto getVersion = reinterpret_cast<RtlGetVersionFn>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
        OSVERSIONINFOW v{sizeof(v)};
        if (!getVersion || getVersion(&v) != 0 || v.dwBuildNumber < 19041) return false;
        for (const HWND h : w_) {
            DWORD got = 0;
            if (!h || !SetWindowDisplayAffinity(h, 0x11 /* WDA_EXCLUDEFROMCAPTURE */) ||
                !GetWindowDisplayAffinity(h, &got) || got != 0x11)
                return false;
        }
        return true;
    }
    void show(double opacity) override {
        const BYTE alpha = BYTE(std::clamp(opacity, 0.0, 1.0) * 255.0);
        for (const HWND h : w_) {
            if (!h) continue;
            SetLayeredWindowAttributes(h, 0, alpha, LWA_ALPHA);
            if (!IsWindowVisible(h)) ShowWindow(h, SW_SHOWNOACTIVATE);
        }
    }
    void destroy() override {
        for (HWND& h : w_) {
            if (h) DestroyWindow(h);
            h = nullptr;
        }
    }

private:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
        if (m == WM_NCHITTEST) return HTTRANSPARENT;
        if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        return DefWindowProcW(h, m, wp, lp);
    }
    static HWND window(const QRect& r) {
        static const ATOM cls = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = &proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"SonaShareHighlight";
            wc.hbrBackground = CreateSolidBrush(RGB(235, 40, 40));
            return RegisterClassW(&wc);
        }();
        if (!cls) return nullptr;
        return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                               L"SonaShareHighlight", L"", WS_POPUP, r.x(), r.y(), r.width(), r.height(), nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    }
    HWND w_[4] = {};
};
#endif

std::unique_ptr<ShareHighlight::Surface> platformSurface() {
#ifdef _WIN32
    // no real windows under the offscreen/minimal test platforms
    if (QGuiApplication::platformName() == QLatin1String("windows")) return std::make_unique<WinSurface>();
#endif
    return nullptr;
}

}  // namespace

ShareHighlight::ShareHighlight(QObject* parent, std::unique_ptr<Surface> surface)
    : QObject(parent), surface_(surface ? std::move(surface) : platformSurface()) {
    connect(&timer_, &QTimer::timeout, this, [this] { step(elapsed_ < kHoldMs ? kHoldMs : elapsed_ + kStepMs); });
}

ShareHighlight::~ShareHighlight() { cancel(); }

bool ShareHighlight::start(const Target& target) {
    cancel();
    if (!surface_ || target.bounds.width() < 8 || target.bounds.height() < 8) return false;
    if (!surface_->create(strips(target.bounds, thickness(surface_->dpi(target.bounds))))) return false;
    // never risk the frame appearing in what viewers see
    if (target.capturedByDesktop && !surface_->excludeFromCapture()) {
        surface_->destroy();
        return false;
    }
    active_ = true;
    elapsed_ = 0;
    surface_->show(1.0);
    timer_.start(kHoldMs);
    return true;
}

void ShareHighlight::cancel() {
    timer_.stop();
    if (!active_) return;
    active_ = false;
    surface_->destroy();
}

void ShareHighlight::step(int elapsedMs) {
    if (!active_) return;
    elapsed_ = elapsedMs;
    if (elapsed_ >= kHoldMs + kFadeMs) {
        cancel();
        return;
    }
    surface_->show(opacityAt(elapsed_));
    if (elapsed_ >= kHoldMs) timer_.start(kStepMs);
}

int ShareHighlight::thickness(int dpi) { return std::max(2, int(std::lround(2.5 * std::max(dpi, 96) / 96.0))); }

std::array<QRect, 4> ShareHighlight::strips(const QRect& b, int t) {
    return {QRect(b.x(), b.y(), b.width(), t),                                 // top
            QRect(b.x(), b.y() + b.height() - t, b.width(), t),                // bottom
            QRect(b.x(), b.y() + t, t, b.height() - 2 * t),                    // left
            QRect(b.x() + b.width() - t, b.y() + t, t, b.height() - 2 * t)};   // right
}

double ShareHighlight::opacityAt(int ms) {
    if (ms <= kHoldMs) return 1.0;
    return std::max(0.0, 1.0 - double(ms - kHoldMs) / kFadeMs);
}

bool ShareHighlight::targetFor(const std::string& sourceId, const QRect& monitorBounds, Target& out) {
    if (sourceId.rfind("win:", 0) != 0) {
        out = {monitorBounds, true};
        return !monitorBounds.isEmpty();
    }
#ifdef _WIN32
    const auto hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(std::strtoull(sourceId.c_str() + 4, nullptr, 16)));
    if (!IsWindow(hwnd) || IsIconic(hwnd)) return false;
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) && !GetWindowRect(hwnd, &r)) return false;
    // window capture reads the window itself, so a separate frame window can never show up in it
    out = {QRect(r.left, r.top, r.right - r.left, r.bottom - r.top), false};
    return !out.bounds.isEmpty();
#else
    return false;
#endif
}
