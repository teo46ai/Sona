// =============================================================================
//  Linux / X11 screen capture: MIT-SHM (zero copy server->client), XRandR
//  monitor list, cursor overlay with XFixes. On Wayland sessions XWayland
//  sees only X applications (PipeWire portal support later).
// =============================================================================
#if defined(__linux__) && defined(TELSIZ_HAVE_X11)

#include <QCoreApplication>
#include "app/TrNoop.h"
#include "ScreenCapture.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <sys/ipc.h>
#include <sys/shm.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {

class X11Capturer final : public ScreenCapturer {
public:
    ~X11Capturer() override { stop(); }
    const char* backendName() const override { return "X11 MIT-SHM"; }

    bool start(const CaptureSource& src, int, int, bool drawCursor, std::string* err) override {
        stop();
        dpy_ = XOpenDisplay(nullptr);
        if (!dpy_) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "X11 ekranına bağlanılamadı (Wayland oturumu olabilir)");
            return false;
        }
        if (!XShmQueryExtension(dpy_)) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "MIT-SHM uzantısı yok");
            stop();
            return false;
        }
        int evBase = 0, errBase = 0;
        xfixes_ = XFixesQueryExtension(dpy_, &evBase, &errBase);
        root_ = DefaultRootWindow(dpy_);
        cursor_ = drawCursor;
        if (src.kind == CaptureSource::Kind::Window) {
            unsigned long w = 0;
            if (std::sscanf(src.id.c_str(), "x11win:%lx", &w) != 1) {
                if (err) *err = QT_TRANSLATE_NOOP("Engine", "Geçersiz pencere");
                stop();
                return false;
            }
            window_ = Window(w);
        } else {
            x_ = src.x;
            y_ = src.y;
        }
        return ensureImage(src.width & ~1, src.height & ~1, err);
    }

    void stop() override {
        destroyImage();
        if (dpy_) { XCloseDisplay(dpy_); dpy_ = nullptr; }
        window_ = 0;
    }

    int capture(RawFrame& out, int) override {
        if (!dpy_ || !img_) return -1;
        if (window_) {
            XWindowAttributes wa{};
            if (!XGetWindowAttributes(dpy_, window_, &wa)) return -1;
            if (wa.map_state != IsViewable) return 0;
            Window child;
            int rx = 0, ry = 0;
            XTranslateCoordinates(dpy_, window_, root_, 0, 0, &rx, &ry, &child);
            const int sw = DisplayWidth(dpy_, DefaultScreen(dpy_));
            const int sh = DisplayHeight(dpy_, DefaultScreen(dpy_));
            // clip the parts outside the screen
            x_ = std::clamp(rx, 0, std::max(0, sw - 2));
            y_ = std::clamp(ry, 0, std::max(0, sh - 2));
            const int w = std::min(wa.width, sw - x_) & ~1;
            const int h = std::min(wa.height, sh - y_) & ~1;
            if (w < 2 || h < 2) return 0;
            if (!ensureImage(w, h, nullptr)) return -1;
        }
        if (!XShmGetImage(dpy_, root_, img_, x_, y_, AllPlanes)) return 0;
        if (cursor_ && xfixes_) overlayCursor();

        out.format = RawPixelFormat::BGRA;
        out.width = w_;
        out.height = h_;
        out.data[0] = reinterpret_cast<const uint8_t*>(img_->data);
        out.stride[0] = img_->bytes_per_line;
        return 1;
    }

private:
    bool ensureImage(int w, int h, std::string* err) {
        if (img_ && w == w_ && h == h_) return true;
        destroyImage();
        const int scr = DefaultScreen(dpy_);
        img_ = XShmCreateImage(dpy_, DefaultVisual(dpy_, scr), unsigned(DefaultDepth(dpy_, scr)), ZPixmap, nullptr,
                               &shm_, unsigned(w), unsigned(h));
        if (!img_ || img_->bits_per_pixel != 32) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Desteklenmeyen ekran renk derinliği");
            destroyImage();
            return false;
        }
        shm_.shmid = shmget(IPC_PRIVATE, size_t(img_->bytes_per_line) * img_->height, IPC_CREAT | 0600);
        if (shm_.shmid < 0) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Paylaşımlı bellek ayrılamadı");
            destroyImage();
            return false;
        }
        shm_.shmaddr = img_->data = static_cast<char*>(shmat(shm_.shmid, nullptr, 0));
        shm_.readOnly = False;
        XShmAttach(dpy_, &shm_);
        XSync(dpy_, False);
        shmctl(shm_.shmid, IPC_RMID, nullptr); // cleaned up automatically when the process exits
        attached_ = true;
        w_ = w;
        h_ = h;
        return true;
    }

    void destroyImage() {
        if (img_) {
            if (attached_) {
                XShmDetach(dpy_, &shm_);
                attached_ = false;
            }
            if (shm_.shmaddr && shm_.shmaddr != reinterpret_cast<char*>(-1)) shmdt(shm_.shmaddr);
            shm_.shmaddr = nullptr;
            img_->data = nullptr;
            XDestroyImage(img_);
            img_ = nullptr;
        }
        w_ = h_ = 0;
    }

    void overlayCursor() {
        XFixesCursorImage* ci = XFixesGetCursorImage(dpy_);
        if (!ci) return;
        const int cx = ci->x - ci->xhot - x_;
        const int cy = ci->y - ci->yhot - y_;
        auto* base = reinterpret_cast<uint8_t*>(img_->data);
        for (int j = 0; j < ci->height; ++j) {
            const int py = cy + j;
            if (py < 0 || py >= h_) continue;
            uint8_t* row = base + size_t(py) * img_->bytes_per_line;
            for (int i = 0; i < ci->width; ++i) {
                const int px = cx + i;
                if (px < 0 || px >= w_) continue;
                // XFixes pixels are ARGB inside "unsigned long" (8 bytes on 64 bit), premultiplied alpha
                const uint32_t argb = uint32_t(ci->pixels[size_t(j) * ci->width + i]);
                const uint32_t a = argb >> 24;
                if (!a) continue;
                uint8_t* p = row + px * 4;
                const uint32_t inv = 255 - a;
                p[0] = uint8_t((argb & 0xFF) + (p[0] * inv) / 255);
                p[1] = uint8_t(((argb >> 8) & 0xFF) + (p[1] * inv) / 255);
                p[2] = uint8_t(((argb >> 16) & 0xFF) + (p[2] * inv) / 255);
            }
        }
        XFree(ci);
    }

    Display* dpy_ = nullptr;
    Window root_ = 0;
    Window window_ = 0;
    XImage* img_ = nullptr;
    XShmSegmentInfo shm_{};
    bool attached_ = false;
    bool xfixes_ = false;
    bool cursor_ = true;
    int x_ = 0, y_ = 0, w_ = 0, h_ = 0;
};

std::string windowTitle(Display* dpy, Window w) {
    Atom netWmName = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    Atom type;
    int format;
    unsigned long n, after;
    unsigned char* data = nullptr;
    std::string title;
    if (XGetWindowProperty(dpy, w, netWmName, 0, 1024, False, utf8, &type, &format, &n, &after, &data) == Success &&
        data) {
        title.assign(reinterpret_cast<char*>(data), n);
        XFree(data);
    }
    if (title.empty()) {
        char* name = nullptr;
        if (XFetchName(dpy, w, &name) && name) {
            title = name;
            XFree(name);
        }
    }
    return title;
}

} // namespace

std::vector<CaptureSource> enumerateCaptureSources() {
    std::vector<CaptureSource> list;
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return list;
    Window root = DefaultRootWindow(dpy);

    int n = 0;
    XRRMonitorInfo* mons = XRRGetMonitors(dpy, root, True, &n);
    for (int i = 0; i < n; ++i) {
        CaptureSource s;
        s.id = "x11:" + std::to_string(i);
        s.kind = CaptureSource::Kind::Monitor;
        s.x = mons[i].x;
        s.y = mons[i].y;
        s.width = mons[i].width;
        s.height = mons[i].height;
        s.primary = mons[i].primary;
        char* an = mons[i].name ? XGetAtomName(dpy, mons[i].name) : nullptr;
        s.name = QCoreApplication::translate("Engine", "Ekran %1").arg(i + 1).toStdString() + (an ? std::string(" - ") + an : std::string());
        if (an) XFree(an);
        list.push_back(std::move(s));
    }
    if (mons) XRRFreeMonitors(mons);
    if (list.empty() || n > 1) {
        CaptureSource s;
        s.id = "x11:all";
        s.name = QCoreApplication::translate("Engine", "Tüm masaüstü").toStdString();
        s.width = DisplayWidth(dpy, DefaultScreen(dpy));
        s.height = DisplayHeight(dpy, DefaultScreen(dpy));
        list.push_back(std::move(s));
    }

    // Pencereler (_NET_CLIENT_LIST)
    Atom clientList = XInternAtom(dpy, "_NET_CLIENT_LIST", True);
    if (clientList != None) {
        Atom type;
        int format;
        unsigned long count, after;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(dpy, root, clientList, 0, 4096, False, XA_WINDOW, &type, &format, &count, &after,
                               &data) == Success && data) {
            auto* wins = reinterpret_cast<Window*>(data);
            for (unsigned long i = 0; i < count; ++i) {
                XWindowAttributes wa{};
                if (!XGetWindowAttributes(dpy, wins[i], &wa) || wa.map_state != IsViewable) continue;
                if (wa.width < 64 || wa.height < 64) continue;
                const std::string title = windowTitle(dpy, wins[i]);
                if (title.empty()) continue;
                CaptureSource s;
                char id[48];
                std::snprintf(id, sizeof(id), "x11win:%lx", static_cast<unsigned long>(wins[i]));
                s.id = id;
                s.name = title;
                s.kind = CaptureSource::Kind::Window;
                s.width = wa.width;
                s.height = wa.height;
                list.push_back(std::move(s));
            }
            XFree(data);
        }
    }
    XCloseDisplay(dpy);
    return list;
}

std::unique_ptr<ScreenCapturer> createCapturer(const CaptureSource&) { return std::make_unique<X11Capturer>(); }

namespace {
int ignoreXError(Display*, XErrorEvent*) { return 0; }
}

bool captureThumbnail(const CaptureSource& src, int maxW, int maxH, CaptureThumbnail& out) {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    auto prevHandler = XSetErrorHandler(ignoreXError);
    Window target = DefaultRootWindow(dpy);
    int x = src.x, y = src.y, w = src.width, h = src.height;
    if (src.kind == CaptureSource::Kind::Window) {
        unsigned long wid = 0;
        if (std::sscanf(src.id.c_str(), "x11win:%lx", &wid) != 1) { XSetErrorHandler(prevHandler); XCloseDisplay(dpy); return false; }
        XWindowAttributes wa{};
        if (!XGetWindowAttributes(dpy, Window(wid), &wa) || wa.map_state != IsViewable) {
            XSetErrorHandler(prevHandler);
            XCloseDisplay(dpy);
            return false;
        }
        target = Window(wid);
        x = y = 0;
        w = wa.width;
        h = wa.height;
    }
    bool ok = false;
    if (w > 1 && h > 1) {
        XImage* img = XGetImage(dpy, target, x, y, unsigned(w), unsigned(h), AllPlanes, ZPixmap);
        if (img && img->bits_per_pixel == 32) {
            const double sc = std::min({1.0, double(maxW) / w, double(maxH) / h});
            const int tw = std::max(2, int(w * sc)), th = std::max(2, int(h * sc));
            downscaleBgra(reinterpret_cast<const uint8_t*>(img->data), w, h, img->bytes_per_line, tw, th, out.bgra);
            out.width = tw;
            out.height = th;
            ok = true;
        }
        if (img) XDestroyImage(img);
    }
    XSync(dpy, False);
    XSetErrorHandler(prevHandler);
    XCloseDisplay(dpy);
    return ok;
}

#elif !defined(_WIN32)

#include "ScreenCapture.h"

// Unsupported platform: no sources
std::vector<CaptureSource> enumerateCaptureSources() { return {}; }
std::unique_ptr<ScreenCapturer> createCapturer(const CaptureSource&) { return nullptr; }
bool captureThumbnail(const CaptureSource&, int, int, CaptureThumbnail&) { return false; }

#endif
