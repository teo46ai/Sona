#include "WindowFrame.h"

#include <QCoreApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QVariantMap>

#include <algorithm>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#endif

WindowFrame::WindowFrame(QObject* parent) : QObject(parent) {}

WindowFrame::~WindowFrame() {
#ifdef _WIN32
    if (hwnd_) QCoreApplication::instance()->removeNativeEventFilter(this);
#endif
}

bool WindowFrame::isNative() const {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

void WindowFrame::attach(QWindow* w) {
    if (!w) return;
    window_ = w;
    connect(w, &QWindow::windowStateChanged, this, &WindowFrame::stateChanged);
    connect(w, &QWindow::visibilityChanged, this, &WindowFrame::stateChanged);
    // Non-Windows: track the last non-maximized geometry (so the normal size is not lost if closed maximized)
    auto track = [this] {
        if (window_ && window_->isVisible() && window_->windowStates() == Qt::WindowNoState) lastNormal_ = window_->geometry();
    };
    connect(w, &QWindow::xChanged, this, track);
    connect(w, &QWindow::yChanged, this, track);
    connect(w, &QWindow::widthChanged, this, track);
    connect(w, &QWindow::heightChanged, this, track);
#ifdef _WIN32
    HWND hwnd = reinterpret_cast<HWND>(w->winId());
    hwnd_ = hwnd;
    // Qt opens a frameless window as WS_POPUP; add the frame styles back for Windows' native
    // move/resize/snap behaviour. The visible frame is removed in WM_NCCALCSIZE.
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style &= ~LONG_PTR(WS_POPUP);
    style |= WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    // extend the frame 1 pixel into the client area for the DWM shadow (invisible since the content is opaque)
    const MARGINS m{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(hwnd, &m);
    QCoreApplication::instance()->installNativeEventFilter(this);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
#endif
}

bool WindowFrame::maximized() const {
    if (!window_) return false;
#ifdef _WIN32
    if (hwnd_) return IsZoomed(reinterpret_cast<HWND>(hwnd_)) != 0;
#endif
    return window_->windowStates() & Qt::WindowMaximized;
}

void WindowFrame::setCaptionHeight(int h) {
    if (h == captionHeight_) return;
    captionHeight_ = h;
    emit captionChanged();
}

void WindowFrame::setButtonsWidth(int w) {
    if (w == buttonsWidth_) return;
    buttonsWidth_ = w;
    emit captionChanged();
}

void WindowFrame::setResizable(bool r) {
    if (r == resizable_) return;
    resizable_ = r;
    emit captionChanged();
}

void WindowFrame::minimize() {
    if (!window_) return;
#ifdef _WIN32
    if (hwnd_) { ShowWindow(reinterpret_cast<HWND>(hwnd_), SW_MINIMIZE); return; }
#endif
    window_->showMinimized();
}

void WindowFrame::toggleMaximize() {
    if (!window_) return;
#ifdef _WIN32
    if (hwnd_) {
        HWND h = reinterpret_cast<HWND>(hwnd_);
        ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    }
#endif
    if (maximized()) window_->showNormal();
    else window_->showMaximized();
}

void WindowFrame::setDarkFrame(bool dark) {
#ifdef _WIN32
    if (!hwnd_) return;
    BOOL v = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(reinterpret_cast<HWND>(hwnd_), 20, &v, sizeof(v))))
        DwmSetWindowAttribute(reinterpret_cast<HWND>(hwnd_), 19, &v, sizeof(v));
#else
    Q_UNUSED(dark)
#endif
}

void WindowFrame::startMove() {
    if (!window_ || isNative()) return;   // On Windows the title bar is already native (HTCAPTION)
    window_->startSystemMove();
}

void WindowFrame::startResize(int edges) {
    if (!window_ || isNative()) return;
    window_->startSystemResize(Qt::Edges(edges));
}

bool WindowFrame::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) {
#ifdef _WIN32
    if (eventType != "windows_generic_MSG" || !hwnd_ || !window_) return false;
    MSG* msg = static_cast<MSG*>(message);
    HWND hwnd = reinterpret_cast<HWND>(hwnd_);
    if (msg->hwnd != hwnd) return false;

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (msg->wParam == TRUE) {
            auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam);
            if (IsZoomed(hwnd)) {
                // A maximized window is placed with the frame margin off screen: fit the client area to the work area
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                    p->rgrc[0] = mi.rcWork;
                    // Leave 1 pixel if there is an auto-hidden taskbar so the mouse can open it
                    APPBARDATA abd{};
                    abd.cbSize = sizeof(abd);
                    if (SHAppBarMessage(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) p->rgrc[0].bottom -= 1;
                }
            }
        }
        *result = 0;   // no visible system frame: the whole window is client area
        return true;
    }
    case WM_NCHITTEST: {
        if (window_->visibility() == QWindow::FullScreen) { *result = HTCLIENT; return true; }
        POINT pt{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        ScreenToClient(hwnd, &pt);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const double dpr = window_->devicePixelRatio();
        const int w = rc.right - rc.left, h = rc.bottom - rc.top;
        const bool zoomed = IsZoomed(hwnd) != 0;

        if (resizable_ && !zoomed) {
            const int b = std::max(4, int(6 * dpr));
            const bool l = pt.x < b, r = pt.x >= w - b, t = pt.y < b, bo = pt.y >= h - b;
            if (t && l) { *result = HTTOPLEFT; return true; }
            if (t && r) { *result = HTTOPRIGHT; return true; }
            if (bo && l) { *result = HTBOTTOMLEFT; return true; }
            if (bo && r) { *result = HTBOTTOMRIGHT; return true; }
            if (l) { *result = HTLEFT; return true; }
            if (r) { *result = HTRIGHT; return true; }
            if (bo) { *result = HTBOTTOM; return true; }
            // top edge: except above the window buttons
            if (t && pt.x < w - int(buttonsWidth_ * dpr)) { *result = HTTOP; return true; }
        }
        if (captionHeight_ > 0 && pt.y >= 0 && pt.y < int(captionHeight_ * dpr) && pt.x < w - int(buttonsWidth_ * dpr)) {
            *result = HTCAPTION;
            return true;
        }
        *result = HTCLIENT;
        return true;
    }
    case WM_ENTERSIZEMOVE:
        sizing_ = false;
        moving_ = true;
        emit movingChanged();
        return false;
    case WM_SIZING:
        sizing_ = true;
        return false;
    case WM_EXITSIZEMOVE:
        moving_ = false;
        sizing_ = false;
        emit movingChanged();
        return false;
    case WM_PAINT:
        // During a move only: DWM already holds the window content; the synchronous redraw Qt would do on
        // WM_PAINT (and the vsync wait) must not slow the move loop.
        if (moving_ && !sizing_) {
            ValidateRect(hwnd, nullptr);
            *result = 0;
            return true;
        }
        return false;
    default:
        return false;
    }
#else
    Q_UNUSED(eventType)
    Q_UNUSED(message)
    Q_UNUSED(result)
    return false;
#endif
}

// =============================================================================
//  Window placement
// =============================================================================
namespace {
QSettings placementStore() { return QSettings(QSettings::IniFormat, QSettings::UserScope, "Telsiz", "Telsiz"); }
constexpr const char* kPlacementKey = "ui/placement";
}

WindowFrame::Mode WindowFrame::currentMode() const {
    if (!window_) return Mode::Normal;
    if (window_->visibility() == QWindow::FullScreen) return Mode::FullScreen;
#ifdef _WIN32
    if (hwnd_) {
        HWND h = reinterpret_cast<HWND>(hwnd_);
        if (IsIconic(h)) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            GetWindowPlacement(h, &wp);
            return (wp.flags & WPF_RESTORETOMAXIMIZED) ? Mode::Maximized : Mode::Normal;
        }
        return IsZoomed(h) ? Mode::Maximized : Mode::Normal;
    }
#endif
    if (window_->windowStates() & Qt::WindowMaximized) return Mode::Maximized;
    return Mode::Normal;
}

void WindowFrame::savePlacement() {
    if (!window_ || !window_->isVisible()) return;
    const Mode mode = currentMode();
    QSettings st = placementStore();
    QVariantMap old = st.value(kPlacementKey).toMap();
    QVariantMap m;
    m["maximized"] = mode != Mode::Normal;   // full screen: maximized on the same monitor on reopen
    m["fullscreen"] = mode == Mode::FullScreen;
    if (QScreen* sc = window_->screen()) m["screen"] = sc->name();
#ifdef _WIN32
    if (hwnd_) {
        HWND h = reinterpret_cast<HWND>(hwnd_);
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        if (!GetWindowPlacement(h, &wp)) return;
        RECT r = wp.rcNormalPosition;
        if (mode == Mode::FullScreen) {
            // In full screen the "normal" rectangle is the screen itself: on the same monitor keep the old normal size,
            // otherwise place a reasonable size in the middle of that monitor
            HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
            RECT oldR{old.value("x").toInt(), old.value("y").toInt(), old.value("x").toInt() + old.value("w").toInt(),
                      old.value("y").toInt() + old.value("h").toInt()};
            if (old.value("native").toBool() && old.value("w").toInt() > 0 &&
                MonitorFromRect(&oldR, MONITOR_DEFAULTTONULL) == mon) {
                r = oldR;
            } else {
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                GetMonitorInfoW(mon, &mi);
                const double dpr = window_->devicePixelRatio();
                const int w = std::min(int(1320 * dpr), int(mi.rcWork.right - mi.rcWork.left));
                const int hh = std::min(int(820 * dpr), int(mi.rcWork.bottom - mi.rcWork.top));
                const int x = (mi.rcWork.left + mi.rcWork.right - w) / 2, y = (mi.rcWork.top + mi.rcWork.bottom - hh) / 2;
                r = RECT{x, y, x + w, y + hh};
            }
        }
        m["native"] = true;
        m["x"] = int(r.left);
        m["y"] = int(r.top);
        m["w"] = int(r.right - r.left);
        m["h"] = int(r.bottom - r.top);
        st.setValue(kPlacementKey, m);
        return;
    }
#endif
    QRect g = mode == Mode::Normal ? window_->geometry() : lastNormal_;
    if (!g.isValid()) g = QRect(old.value("x").toInt(), old.value("y").toInt(), old.value("w").toInt(), old.value("h").toInt());
    if (!g.isValid()) g = QRect(window_->x(), window_->y(), 1320, 820);
    m["native"] = false;
    m["x"] = g.x();
    m["y"] = g.y();
    m["w"] = g.width();
    m["h"] = g.height();
    st.setValue(kPlacementKey, m);
}

bool WindowFrame::savedCenter(int& x, int& y) {
    const QVariantMap m = placementStore().value(kPlacementKey).toMap();
    if (m.value("w").toInt() <= 0) return false;
    x = m.value("x").toInt() + m.value("w").toInt() / 2;
    y = m.value("y").toInt() + m.value("h").toInt() / 2;
    return true;
}

void WindowFrame::restorePlacement() {
    if (!window_) return;
    QVariantMap m = placementStore().value(kPlacementKey).toMap();
    if (m.isEmpty()) {
        // 2.5 and earlier: ui/geometry (logical coordinates)
        const QVariantMap g = placementStore().value("ui/geometry").toMap();
        if (g.value("width").toInt() > 0) {
            m["native"] = false;
            m["x"] = g.value("x");
            m["y"] = g.value("y");
            m["w"] = g.value("width");
            m["h"] = g.value("height");
            m["maximized"] = g.value("maximized");
        }
    }
    restoreMode_ = m.value("maximized").toBool() ? Mode::Maximized : Mode::Normal;
    const int w = m.value("w").toInt(), h = m.value("h").toInt();
    if (w <= 0 || h <= 0) return;
#ifdef _WIN32
    if (hwnd_ && m.value("native").toBool()) {
        HWND hw = reinterpret_cast<HWND>(hwnd_);
        RECT r{m.value("x").toInt(), m.value("y").toInt(), m.value("x").toInt() + w, m.value("y").toInt() + h};
        // If the monitor was removed ignore the record (the window opens on the primary monitor)
        if (!MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) return;
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        GetWindowPlacement(hw, &wp);
        wp.flags = 0;
        wp.showCmd = SW_HIDE;
        wp.rcNormalPosition = r;
        // Twice: moving to a monitor with a different DPI the first call changes the scale, the second sets the full size
        SetWindowPlacement(hw, &wp);
        SetWindowPlacement(hw, &wp);
        return;
    }
#endif
    QRect g(m.value("x").toInt(), m.value("y").toInt(), w, h);
    // Is the saved screen still connected and does the window fall into a visible area?
    bool onScreen = false;
    for (QScreen* sc : QGuiApplication::screens())
        if (sc->availableGeometry().intersects(g)) { onScreen = true; break; }
    if (!onScreen) {
        if (QScreen* sc = QGuiApplication::primaryScreen()) g.moveCenter(sc->availableGeometry().center());
    }
    window_->setGeometry(g);
    lastNormal_ = g;
}

void WindowFrame::showRestored() {
    if (!window_) return;
    switch (restoreMode_) {
    case Mode::FullScreen: window_->showFullScreen(); break;
    case Mode::Maximized: window_->showMaximized(); break;
    case Mode::Normal: window_->showNormal(); break;
    }
}

void WindowFrame::restoreFromMinimized() {
    if (!window_) return;
#ifdef _WIN32
    if (hwnd_ && IsIconic(reinterpret_cast<HWND>(hwnd_))) {
        ShowWindow(reinterpret_cast<HWND>(hwnd_), SW_RESTORE);   // if it was maximized it returns maximized
        return;
    }
#endif
    if (window_->windowStates() & Qt::WindowMinimized) window_->setWindowStates(window_->windowStates() & ~Qt::WindowMinimized);
}

void WindowFrame::hideToTray() {
    if (!window_) return;
    restoreMode_ = currentMode();
    savePlacement();
    window_->hide();
}
