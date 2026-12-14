#pragma once
// =============================================================================
//  Screen capture interface (independent of Qt and FFmpeg)
//    Windows : DXGI Desktop Duplication (BGRA->NV12 + scaling on the GPU) - monitor
//              PrintWindow (PW_RENDERFULLCONTENT)                         - window
//    Linux   : X11 MIT-SHM (+ XFixes cursor)
// =============================================================================

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

enum class RawPixelFormat { BGRA, NV12 };

struct RawFrame {
    RawPixelFormat format = RawPixelFormat::BGRA;
    int width = 0;
    int height = 0;
    const uint8_t* data[2] = {nullptr, nullptr};
    int stride[2] = {0, 0};
    // Measurement (if the backend supports it, else 0): when the frame image was taken and the staging Map wait
    uint64_t acquiredUs = 0;
    uint32_t mapWaitUs = 0;
};

struct CaptureSource {
    enum class Kind { Monitor, Window };
    std::string id;     // "dxgi:0:1", "win:0x1234", "x11:0" ...
    std::string name;   // name shown to the user
    Kind kind = Kind::Monitor;
    int x = 0, y = 0;
    int width = 0, height = 0;
    bool primary = false;
};

class ScreenCapturer {
public:
    virtual ~ScreenCapturer() = default;

    // targetW/targetH: preferred output size (backends with GPU scaling
    // produce NV12 directly at this size; others give BGRA at native size).
    virtual bool start(const CaptureSource& src, int targetW, int targetH, bool drawCursor, std::string* err) = 0;

    // Waits at most timeoutMs.  1 = new frame (out valid until the next call)
    //                             0 = no change / timeout
    //                            -1 = permanent error (the source disappeared)
    virtual int capture(RawFrame& out, int timeoutMs) = 0;

    virtual void stop() = 0;
    virtual const char* backendName() const = 0;

    // ---- Optional GPU path (Windows D3D11; interface free of Qt/FFmpeg). Default: not supported.
    // The encoder builds a D3D11 NV12 frame pool on the same device; capture writes the converted frame straight into the
    // array slice of a pool texture (no staging/CPU read).
    // gpuDevice: ID3D11Device* (reference count not increased; valid until the capturer stops). The call puts the device into
    // multithread protection (the encoder thread uses it too). nullptr without GPU conversion.
    virtual void* gpuDevice() { return nullptr; }
    // texture: ID3D11Texture2D* (NV12, array), slice: array slice.
    // 1 = frame written (GPU work submitted; completed if gpuSync is on), 0 = no change, -1 = permanent error,
    // -2 = the GPU path could not be used for this frame.
    virtual int captureGpu(void* texture, int slice, uint64_t& acquiredUs, uint32_t& syncWaitUs, int timeoutMs) {
        (void)texture; (void)slice; (void)acquiredUs; (void)syncWaitUs; (void)timeoutMs;
        return -2;
    }
};

std::vector<CaptureSource> enumerateCaptureSources();

// Small preview for the source picker (BGRA, top to bottom, aspect kept, at most maxW x maxH).
// For minimized windows the application icon is drawn. false on failure.
struct CaptureThumbnail {
    int width = 0, height = 0;
    std::vector<uint8_t> bgra;
};
bool captureThumbnail(const CaptureSource& src, int maxW, int maxH, CaptureThumbnail& out);

// BGRA downscale with a simple box filter (good enough and fast for previews)
inline void downscaleBgra(const uint8_t* src, int sw, int sh, int sstride, int tw, int th, std::vector<uint8_t>& dst) {
    dst.assign(size_t(tw) * th * 4, 0);
    for (int y = 0; y < th; ++y) {
        const int y0 = int(int64_t(y) * sh / th), y1 = std::max(y0 + 1, int(int64_t(y + 1) * sh / th));
        for (int x = 0; x < tw; ++x) {
            const int x0 = int(int64_t(x) * sw / tw), x1 = std::max(x0 + 1, int(int64_t(x + 1) * sw / tw));
            // sampling step at large ratios: at most 4x4 samples
            const int sy = std::max(1, (y1 - y0) / 4), sx = std::max(1, (x1 - x0) / 4);
            uint32_t b = 0, g = 0, r = 0, n = 0;
            for (int yy = y0; yy < y1; yy += sy) {
                const uint8_t* row = src + size_t(yy) * sstride;
                for (int xx = x0; xx < x1; xx += sx) {
                    b += row[xx * 4]; g += row[xx * 4 + 1]; r += row[xx * 4 + 2]; ++n;
                }
            }
            uint8_t* o = dst.data() + (size_t(y) * tw + x) * 4;
            o[0] = uint8_t(b / n); o[1] = uint8_t(g / n); o[2] = uint8_t(r / n); o[3] = 255;
        }
    }
}
std::unique_ptr<ScreenCapturer> createCapturer(const CaptureSource& src);

// Produces an even target size from the height target + source aspect ratio.
// targetHeight <= 0 uses the native resolution. A source smaller than the target is not enlarged.
inline void computeTargetSize(int srcW, int srcH, int targetHeight, int& outW, int& outH) {
    if (targetHeight <= 0 || srcH <= targetHeight) {
        outW = srcW & ~1;
        outH = srcH & ~1;
        return;
    }
    outH = targetHeight & ~1;
    outW = int((int64_t(srcW) * outH + srcH / 2) / srcH) & ~1;
}
