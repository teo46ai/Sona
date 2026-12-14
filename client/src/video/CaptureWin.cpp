// =============================================================================
//  Windows screen capture
//   - Monitor: DXGI Desktop Duplication. The frame stays on the GPU; the cursor is drawn
//     onto a GDI compatible texture; BGRA->NV12 (BT.709) conversion and
//     scaling are done on the GPU with the D3D11 Video Processor. Only the ready NV12 (≈3 MB @1080p) is read to the CPU.
//   - Window: PrintWindow(PW_RENDERFULLCONTENT) into a DIB (DX/GPU windows included)
// =============================================================================
#ifdef _WIN32

#include <QCoreApplication>
#include "app/TrNoop.h"
#include "ScreenCapture.h"
#include "VideoMetrics.h"

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {
// same clock as platform::monotonicUs (steady_clock); for measurement timestamps
inline uint64_t steadyUs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count());
}
}  // namespace

#ifndef PW_RENDERFULLCONTENT
#  define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace {

// Minimal COM smart pointer (without a WRL dependency)
template <typename T>
class Com {
public:
    Com() = default;
    ~Com() { reset(); }
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    Com(Com&& o) noexcept : p_(o.p_) { o.p_ = nullptr; }
    Com& operator=(Com&& o) noexcept { if (this != &o) { reset(); p_ = o.p_; o.p_ = nullptr; } return *this; }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    T** put() { reset(); return &p_; }
    explicit operator bool() const { return p_ != nullptr; }
    void reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    template <typename U>
    HRESULT as(Com<U>& out) const { return p_ ? p_->QueryInterface(__uuidof(U), reinterpret_cast<void**>(out.put())) : E_POINTER; }
private:
    T* p_ = nullptr;
};

std::string toUtf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

void drawCursorOn(HDC hdc, int originX, int originY) {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor) return;
    ICONINFO ii{};
    int hx = 0, hy = 0;
    if (GetIconInfo(ci.hCursor, &ii)) {
        hx = int(ii.xHotspot);
        hy = int(ii.yHotspot);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
    }
    DrawIconEx(hdc, ci.ptScreenPos.x - originX - hx, ci.ptScreenPos.y - originY - hy, ci.hCursor, 0, 0, 0, nullptr,
               DI_NORMAL);
}

// =============================================================================
// TELSIZ_D3D_DEBUG=1: D3D11 debug layer (needs Graphics Tools; live object diagnosis, slow)
UINT debugFlag() {
    static const bool on = [] {
        char v[4] = {};
        return GetEnvironmentVariableA("TELSIZ_D3D_DEBUG", v, sizeof(v)) > 0 && v[0] == '1';
    }();
    return on ? D3D11_CREATE_DEVICE_DEBUG : 0;
}

class DxgiCapturer final : public ScreenCapturer {
public:
    ~DxgiCapturer() override { stop(); }

    const char* backendName() const override {
#ifdef TELSIZ_CAPTURE_SYNTHETIC
        if (synth_.on) return vp_ ? "SENTETİK GPU + D3D11 VideoProcessor" : "SENTETİK GPU";
#endif
        return vp_ ? "DXGI + D3D11 VideoProcessor" : "DXGI";
    }

    bool start(const CaptureSource& src, int targetW, int targetH, bool drawCursor, std::string* err) override {
        stop();
        cursor_ = drawCursor;
#ifdef TELSIZ_CAPTURE_SYNTHETIC
        if (src.id.rfind("synthetic:", 0) == 0) return startSynthetic(src, targetW, targetH, err);
#endif
        unsigned a = 0, o = 0;
        if (std::sscanf(src.id.c_str(), "dxgi:%u:%u", &a, &o) != 2) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Geçersiz monitör kimliği");
            return false;
        }
        adapterIdx_ = a;
        outputIdx_ = o;
        targetW_ = targetW;
        targetH_ = targetH;

        Com<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.put())))) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "DXGI fabrikası oluşturulamadı");
            return false;
        }
        if (FAILED(factory->EnumAdapters1(a, adapter_.put())) || FAILED(adapter_->EnumOutputs(o, output_.put()))) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Monitör bulunamadı");
            return false;
        }
        DXGI_OUTPUT_DESC od{};
        output_->GetDesc(&od);
        originX_ = od.DesktopCoordinates.left;
        originY_ = od.DesktopCoordinates.top;

        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT | debugFlag();
        HRESULT hr = D3D11CreateDevice(adapter_.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 3,
                                       D3D11_SDK_VERSION, dev_.put(), nullptr, ctx_.put());
        if (FAILED(hr)) {
            flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
            hr = D3D11CreateDevice(adapter_.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 3,
                                   D3D11_SDK_VERSION, dev_.put(), nullptr, ctx_.put());
        }
        if (FAILED(hr)) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Direct3D 11 cihazı oluşturulamadı");
            return false;
        }
        videometrics::live().captureDevices.fetch_add(1, std::memory_order_relaxed);
        if (!initDuplication(err)) return false;
        return true;
    }

    void stop() override {
        releaseResources();
#ifdef TELSIZ_CAPTURE_SYNTHETIC
        synth_.reset();
#endif
        dup_.reset();
        ctx_.reset();
        if (dev_) videometrics::live().captureDevices.fetch_sub(1, std::memory_order_relaxed);
        dev_.reset();
        output_.reset();
        adapter_.reset();
    }

    // Common step: take the new desktop frame and compose it with the cursor into composeTex_.
    // 1 = composition ready, 0 = no change / timeout, -1 = permanent error.
    int acquireCompose(uint64_t& acquiredUs, int timeoutMs) {
        bool imageUpdated = false, mouseUpdated = false;
#ifdef TELSIZ_CAPTURE_SYNTHETIC
        if (synth_.on) {
            const int r = synthAcquire(timeoutMs);
            if (r <= 0) return r;
            acquiredUs = steadyUs();
            imageUpdated = true;
            haveImage_ = true;
        } else
#endif
        {
            if (!dup_) {
                // Retry after access loss (UAC, resolution change, full screen game)
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeoutMs, 100)));
                if (!initDuplication(nullptr)) return 0;
            }

            DXGI_OUTDUPL_FRAME_INFO info{};
            Com<IDXGIResource> res;
            HRESULT hr = dup_->AcquireNextFrame(UINT(timeoutMs), &info, res.put());
            if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
            if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
                releaseResources();
                dup_.reset();
                return 0;
            }
            if (FAILED(hr)) {
                if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) return -1;
                return 0;
            }
            acquiredUs = steadyUs();

            imageUpdated = info.LastPresentTime.QuadPart != 0;
            mouseUpdated = info.LastMouseUpdateTime.QuadPart != 0;
            if (imageUpdated || !haveImage_) {
                Com<ID3D11Texture2D> tex;
                if (SUCCEEDED(res.as(tex))) {
                    ctx_->CopyResource(desktopTex_.get(), tex.get());
                    haveImage_ = true;
                }
            }
            dup_->ReleaseFrame();
        }

        if (!haveImage_) return 0;
        if (!imageUpdated && !(cursor_ && mouseUpdated) && !firstFrame_) return 0;
        firstFrame_ = false;

        // Composition: desktop + cursor (on the GDI compatible texture)
        ctx_->CopyResource(composeTex_.get(), desktopTex_.get());
        if (cursor_) {
            Com<IDXGISurface1> surf;
            if (SUCCEEDED(composeTex_.as(surf))) {
                HDC hdc = nullptr;
                if (SUCCEEDED(surf->GetDC(FALSE, &hdc))) {
                    drawCursorOn(hdc, originX_, originY_);
                    surf->ReleaseDC(nullptr);
                }
            }
        }
        return 1;
    }

    int capture(RawFrame& out, int timeoutMs) override {
        unmapStaging();   // mapping of the previous frame (out is valid only until the next call)
        uint64_t acquiredUs = 0;
        const int a = acquireCompose(acquiredUs, timeoutMs);
        if (a <= 0) return a;

        if (vp_) {
            D3D11_VIDEO_PROCESSOR_STREAM stream{};
            stream.Enable = TRUE;
            stream.pInputSurface = inView_.get();
            if (SUCCEEDED(vctx_->VideoProcessorBlt(vp_.get(), outView_.get(), 0, 1, &stream))) {
                ctx_->CopyResource(nv12Staging_.get(), nv12Tex_.get());
                D3D11_MAPPED_SUBRESOURCE m{};
                const uint64_t mapT0 = steadyUs();
                if (SUCCEEDED(ctx_->Map(nv12Staging_.get(), 0, D3D11_MAP_READ, 0, &m))) {
                    out.mapWaitUs = uint32_t(steadyUs() - mapT0);
                    out.acquiredUs = acquiredUs;
                    // No intermediate copy: the mapped staging memory is handed over directly (it used to be copied first to yBuf_/uvBuf_,
                    // then to the encoder frame: 12 MB extra per frame at 4K). The mapping is released on the
                    // next capture()/stop() call; staging is not rewritten until then.
                    const auto* src = static_cast<const uint8_t*>(m.pData);
                    mapped_ = nv12Staging_.get();
                    out.format = RawPixelFormat::NV12;
                    out.width = targetW_;
                    out.height = targetH_;
                    out.data[0] = src;
                    out.data[1] = src + size_t(m.RowPitch) * texH_;
                    out.stride[0] = int(m.RowPitch);
                    out.stride[1] = int(m.RowPitch);
                    return 1;
                }
            }
            return 0;
        }

        // Fallback path: read BGRA to the CPU (the encoder stage converts)
        ctx_->CopyResource(bgraStaging_.get(), composeTex_.get());
        D3D11_MAPPED_SUBRESOURCE m{};
        const uint64_t mapT0 = steadyUs();
        if (FAILED(ctx_->Map(bgraStaging_.get(), 0, D3D11_MAP_READ, 0, &m))) return 0;
        out.mapWaitUs = uint32_t(steadyUs() - mapT0);
        out.acquiredUs = acquiredUs;
        mapped_ = bgraStaging_.get();   // no intermediate copy (see the NV12 path)
        out.format = RawPixelFormat::BGRA;
        out.width = deskW_;
        out.height = deskH_;
        out.data[0] = static_cast<const uint8_t*>(m.pData);
        out.data[1] = nullptr;
        out.stride[0] = int(m.RowPitch);
        return 1;
    }

    void* gpuDevice() override {
        if (!vp_ || !dev_) return nullptr;
        if (!mtProtected_) {
            // The encoder (NVENC) uses the same device on its own thread: serialize immediate context calls
            Com<ID3D10Multithread> mt;
            if (SUCCEEDED(dev_.as(mt))) mt->SetMultithreadProtected(TRUE);
            mtProtected_ = true;
        }
        return dev_.get();
    }

    int captureGpu(void* texture, int slice, uint64_t& acquiredUs, uint32_t& syncWaitUs, int timeoutMs) override {
        syncWaitUs = 0;
        if (!vp_ || !texture) return -2;
        unmapStaging();
        const int a = acquireCompose(acquiredUs, timeoutMs);
        if (a <= 0) return a;
        ID3D11VideoProcessorOutputView* ov = gpuOutView(static_cast<ID3D11Texture2D*>(texture), slice);
        if (!ov) return -2;
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = inView_.get();
        if (FAILED(vctx_->VideoProcessorBlt(vp_.get(), ov, 0, 1, &stream))) return -2;
        if (gpuSyncMode() == 1) {
            // Wait for the GPU conversion to finish (before the encoder reads the texture). Event query: no data is
            // copied to the CPU, only completion is awaited.
            if (!gpuQuery_) {
                D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
                dev_->CreateQuery(&qd, gpuQuery_.put());
            }
            if (gpuQuery_) {
                const uint64_t t0 = steadyUs();
                ctx_->End(gpuQuery_.get());
                BOOL done = FALSE;
                while (ctx_->GetData(gpuQuery_.get(), &done, sizeof(done), 0) == S_FALSE) std::this_thread::yield();
                syncWaitUs = uint32_t(steadyUs() - t0);
            }
        } else {
            ctx_->Flush();   // submit the work to the GPU at once (the encoder reads in order on the same device)
        }
        return 1;
    }

private:
    // TELSIZ_GPU_SYNC: 1 = wait for completion with an event query (default), 0 = Flush only
    static int gpuSyncMode() {
        static const int m = [] {
            char v[4] = {};
            return GetEnvironmentVariableA("TELSIZ_GPU_SYNC", v, sizeof(v)) > 0 && v[0] == '0' ? 0 : 1;
        }();
        return m;
    }

    // VideoProcessor output view for a pool texture (+ array slice); created once per texture.
    // The view holds a reference to the texture: while cached the texture is not freed and the pointer cannot move to another one.
    ID3D11VideoProcessorOutputView* gpuOutView(ID3D11Texture2D* tex, int slice) {
        for (auto& v : gpuViews_)
            if (v.tex == tex && v.slice == slice) return v.view.get();
        if (gpuViews_.size() >= kGpuMaxViews) return nullptr;   // the pool grew larger than expected: the frame is skipped
        D3D11_TEXTURE2D_DESC td{};
        tex->GetDesc(&td);
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
        if (td.ArraySize > 1) {
            ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2DARRAY;
            ovd.Texture2DArray.MipSlice = 0;
            ovd.Texture2DArray.FirstArraySlice = UINT(slice);
            ovd.Texture2DArray.ArraySize = 1;
        } else {
            ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            ovd.Texture2D.MipSlice = 0;
        }
        gpuViews_.emplace_back();
        gpuViews_.back().tex = tex;
        gpuViews_.back().slice = slice;
        if (FAILED(vdev_->CreateVideoProcessorOutputView(tex, vpEnum_.get(), &ovd, gpuViews_.back().view.put()))) {
            gpuViews_.pop_back();
            return nullptr;
        }
        return gpuViews_.back().view.get();
    }

    static constexpr size_t kGpuMaxViews = 16;
    struct GpuView {
        ID3D11Texture2D* tex = nullptr;   // comparison only (the view holds the reference)
        int slice = 0;
        Com<ID3D11VideoProcessorOutputView> view;
    };
    std::vector<GpuView> gpuViews_;
    Com<ID3D11Query> gpuQuery_;
    bool mtProtected_ = false;

    bool initDuplication(std::string* err) {
        Com<IDXGIOutput1> out1;
        if (FAILED(output_.as(out1))) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "IDXGIOutput1 desteklenmiyor");
            return false;
        }
        HRESULT hr = out1->DuplicateOutput(dev_.get(), dup_.put());
        if (FAILED(hr)) {
            if (err) {
                if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) *err = QT_TRANSLATE_NOOP("Engine", "Çok fazla masaüstü çoğaltma oturumu açık");
                else if (hr == DXGI_ERROR_UNSUPPORTED) *err = QT_TRANSLATE_NOOP("Engine", "Bu GPU/monitör için DXGI çoğaltma desteklenmiyor");
                else if (hr == E_ACCESSDENIED) *err = QT_TRANSLATE_NOOP("Engine", "Güvenli masaüstü (UAC/kilit ekranı) aktif");
                else *err = QT_TRANSLATE_NOOP("Engine", "Masaüstü çoğaltma başlatılamadı");
            }
            return false;
        }
        DXGI_OUTDUPL_DESC dd{};
        dup_->GetDesc(&dd);
        deskW_ = int(dd.ModeDesc.Width);
        deskH_ = int(dd.ModeDesc.Height);
        if (targetW_ <= 0 || targetH_ <= 0) computeTargetSize(deskW_, deskH_, 0, targetW_, targetH_);
        haveImage_ = false;
        firstFrame_ = true;
        return createResources();
    }

    bool createResources() {
        releaseResources();
        D3D11_TEXTURE2D_DESC td{};
        td.Width = UINT(deskW_);
        td.Height = UINT(deskH_);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, desktopTex_.put()))) return false;

        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        td.MiscFlags = D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, composeTex_.put()))) return false;

        if (!createVideoProcessor()) {
            vp_.reset();
            D3D11_TEXTURE2D_DESC sd = td;
            sd.BindFlags = 0;
            sd.MiscFlags = 0;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(dev_->CreateTexture2D(&sd, nullptr, bgraStaging_.put()))) return false;
        }
        return true;
    }

    bool createVideoProcessor() {
        if (FAILED(dev_.as(vdev_)) || FAILED(ctx_.as(vctx_))) return false;

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputWidth = UINT(deskW_);
        cd.InputHeight = UINT(deskH_);
        cd.OutputWidth = UINT(targetW_);
        cd.OutputHeight = UINT(targetH_);
        cd.InputFrameRate = {60, 1};
        cd.OutputFrameRate = {60, 1};
        cd.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
        if (FAILED(vdev_->CreateVideoProcessorEnumerator(&cd, vpEnum_.put()))) return false;

        UINT fmtFlags = 0;
        if (FAILED(vpEnum_->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &fmtFlags)) ||
            !(fmtFlags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT))
            return false;
        if (FAILED(vpEnum_->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &fmtFlags)) ||
            !(fmtFlags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT))
            return false;
        if (FAILED(vdev_->CreateVideoProcessor(vpEnum_.get(), 0, vp_.put()))) return false;

        // NV12 target texture (vertical size must be a multiple of 2)
        texH_ = targetH_;
        D3D11_TEXTURE2D_DESC nd{};
        nd.Width = UINT(targetW_);
        nd.Height = UINT(texH_);
        nd.MipLevels = 1;
        nd.ArraySize = 1;
        nd.Format = DXGI_FORMAT_NV12;
        nd.SampleDesc.Count = 1;
        nd.Usage = D3D11_USAGE_DEFAULT;
        nd.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev_->CreateTexture2D(&nd, nullptr, nv12Tex_.put()))) return false;
        nd.Usage = D3D11_USAGE_STAGING;
        nd.BindFlags = 0;
        nd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev_->CreateTexture2D(&nd, nullptr, nv12Staging_.put()))) return false;

        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd{};
        ivd.FourCC = 0;
        ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ivd.Texture2D.MipSlice = 0;
        ivd.Texture2D.ArraySlice = 0;
        if (FAILED(vdev_->CreateVideoProcessorInputView(composeTex_.get(), vpEnum_.get(), &ivd, inView_.put())))
            return false;

        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
        ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        ovd.Texture2D.MipSlice = 0;
        if (FAILED(vdev_->CreateVideoProcessorOutputView(nv12Tex_.get(), vpEnum_.get(), &ovd, outView_.put())))
            return false;

        // Color space: input full range RGB, output BT.709 limited range (same as the encoder)
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE inCs{};
        inCs.RGB_Range = 0;
        vctx_->VideoProcessorSetStreamColorSpace(vp_.get(), 0, &inCs);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE outCs{};
        outCs.YCbCr_Matrix = 1;
        outCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        vctx_->VideoProcessorSetOutputColorSpace(vp_.get(), &outCs);
        vctx_->VideoProcessorSetStreamFrameFormat(vp_.get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        vctx_->VideoProcessorSetStreamAutoProcessingMode(vp_.get(), 0, FALSE);

        RECT srcRc{0, 0, deskW_, deskH_};
        RECT dstRc{0, 0, targetW_, targetH_};
        vctx_->VideoProcessorSetStreamSourceRect(vp_.get(), 0, TRUE, &srcRc);
        vctx_->VideoProcessorSetStreamDestRect(vp_.get(), 0, TRUE, &dstRc);
        vctx_->VideoProcessorSetOutputTargetRect(vp_.get(), TRUE, &dstRc);

        return true;
    }

#ifdef TELSIZ_CAPTURE_SYNTHETIC
    // ---- bench_video ONLY: synthetic source that does not use the screen. Id:
    //      "synthetic:<adapter>:<W>x<H>:<static|scroll|motion>:<content_fps>"
    //  The content is copied from a texture preloaded on the GPU into desktopTex_ with CopySubresourceRegion
    //  (GPU work equivalent to DWM's desktop copy); after that it is the production path.
    struct Synth {
        bool on = false;
        std::string content;
        int fps = 120;
        int srcW = 0, srcH = 0;
        uint64_t nextUs = 0;
        uint32_t frame = 0, rng = 12345;
        bool sentStatic = false;
        Com<ID3D11Texture2D> tex;
        void reset() {
            on = sentStatic = false;
            content.clear();
            fps = 120;
            srcW = srcH = 0;
            nextUs = 0;
            frame = 0;
            rng = 12345;
            tex.reset();
        }
    } synth_;

    bool startSynthetic(const CaptureSource& src, int targetW, int targetH, std::string* err) {
        unsigned a = 0;
        int w = 0, h = 0, fps = 0;
        char kind[16] = {};
        if (std::sscanf(src.id.c_str(), "synthetic:%u:%dx%d:%15[a-z]:%d", &a, &w, &h, kind, &fps) != 5 || w < 64 ||
            h < 64) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Geçersiz sentetik kaynak");
            return false;
        }
        Com<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.put()))) ||
            FAILED(factory->EnumAdapters1(a, adapter_.put()))) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Adaptör bulunamadı");
            return false;
        }
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT | debugFlag();
        if (FAILED(D3D11CreateDevice(adapter_.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 3,
                                     D3D11_SDK_VERSION, dev_.put(), nullptr, ctx_.put()))) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Direct3D 11 cihazı oluşturulamadı");
            return false;
        }
        videometrics::live().captureDevices.fetch_add(1, std::memory_order_relaxed);
        synth_.reset();
        synth_.on = true;
        synth_.content = kind;
        synth_.fps = std::max(1, fps);
        deskW_ = w;
        deskH_ = h;
        targetW_ = targetW;
        targetH_ = targetH;
        if (targetW_ <= 0 || targetH_ <= 0) computeTargetSize(deskW_, deskH_, 0, targetW_, targetH_);
        haveImage_ = false;
        firstFrame_ = true;
        if (!createResources() || !createSynthContent()) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Sentetik kaynak dokuları oluşturulamadı");
            return false;
        }
        return true;
    }

    bool createSynthContent() {
        const bool motion = synth_.content == "motion";
        const bool color = synth_.content == "color";
        const int SW = motion ? deskW_ + 256 : deskW_;
        const int SH = motion ? deskH_ + 256 : synth_.content == "scroll" ? deskH_ * 3 : deskH_;
        synth_.srcW = SW;
        synth_.srcH = SH;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = SW;
        bi.bmiHeader.biHeight = -SH;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC sdc = GetDC(nullptr);
        HDC mdc = CreateCompatibleDC(sdc);
        HBITMAP bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, sdc);
        if (!bmp) {
            DeleteDC(mdc);
            return false;
        }
        HGDIOBJ old = SelectObject(mdc, bmp);
        auto* px = static_cast<uint32_t*>(bits);
        uint32_t r = 7;
        if (motion) {
            for (size_t i = 0; i < size_t(SW) * SH; ++i) {
                r = r * 1664525u + 1013904223u;
                px[i] = 0xFF000000u | (r >> 8);
            }
        } else if (color) {
            // Color accuracy pattern (still): upper half 8 bars (white, yellow, cyan, green, magenta, red,
            // blue, black; 100%), lower half a 16 step gray ramp. Expected YUV: tools/video-quality.py
            static const uint32_t bars[8] = {0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000};
            for (int y = 0; y < SH; ++y)
                for (int x = 0; x < SW; ++x) {
                    uint32_t v;
                    if (y < SH / 2) {
                        v = bars[std::min(7, x * 8 / SW)];
                    } else {
                        const uint32_t g = uint32_t(std::min(15, x * 16 / SW) * 17);
                        v = (g << 16) | (g << 8) | g;
                    }
                    px[size_t(y) * SW + x] = 0xFF000000u | v;
                }
        } else {
            for (size_t i = 0; i < size_t(SW) * SH; ++i) px[i] = 0xFFFFFFFFu;
            // document-like text lines (ClearType): text readability / encoder load while scrolling
            const int fontPx = std::max(12, deskH_ / 60);
            HFONT font = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                                     L"Segoe UI");
            HGDIOBJ of = SelectObject(mdc, font);
            SetBkMode(mdc, TRANSPARENT);
            static const wchar_t* words[] = {L"yayın", L"gecikme", L"kodlayıcı", L"çözücü", L"paket", L"kare",
                                             L"görüntü", L"ekran", L"metin", L"okunabilirlik", L"renk", L"Sona",
                                             L"0123456789", L"ağ", L"FEC", L"NACK", L"D3D11", L"NV12"};
            int line = 0;
            for (int y = 4; y + fontPx < SH; y += fontPx + fontPx / 3, ++line) {
                std::wstring t = std::to_wstring(line) + L". ";
                while (int(t.size()) * fontPx / 2 < SW - 40) {
                    r = r * 1664525u + 1013904223u;
                    t += std::wstring(words[(r >> 16) % 18]) + L" ";
                }
                SetTextColor(mdc, line % 7 == 0 ? RGB(200, 30, 30) : line % 5 == 0 ? RGB(20, 90, 200) : RGB(20, 20, 20));
                TextOutW(mdc, 12, y, t.c_str(), int(t.size()));
            }
            SelectObject(mdc, of);
            DeleteObject(font);
            GdiFlush();
            for (size_t i = 0; i < size_t(SW) * SH; ++i) px[i] |= 0xFF000000u;
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = UINT(SW);
        td.Height = UINT(SH);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{bits, UINT(SW) * 4, 0};
        const bool ok = SUCCEEDED(dev_->CreateTexture2D(&td, &init, synth_.tex.put()));
        SelectObject(mdc, old);
        DeleteObject(bmp);
        DeleteDC(mdc);
        return ok;
    }

    // 1 = new frame (desktopTex_ updated), 0 = timeout (like Acquire)
    int synthAcquire(int timeoutMs) {
        const uint64_t period = 1'000'000ull / uint64_t(synth_.fps);
        uint64_t now = steadyUs();
        if (!synth_.nextUs) synth_.nextUs = now;
        if (synth_.content == "static" && synth_.sentStatic) {
            std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
            return 0;
        }
        if (synth_.nextUs > now) {
            if (synth_.nextUs - now > uint64_t(timeoutMs) * 1000) {
                std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
                return 0;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(synth_.nextUs - now));
        }
        synth_.nextUs = std::max(synth_.nextUs + period, steadyUs() - period);
        int ox = 0, oy = 0;
        if (synth_.content == "scroll") {
            oy = int((uint64_t(synth_.frame) * uint64_t(std::max(2, deskH_ / 270))) % uint64_t(synth_.srcH - deskH_));
        } else if (synth_.content == "motion") {
            synth_.rng = synth_.rng * 1664525u + 1013904223u;
            ox = int((synth_.rng >> 8) % 256);
            oy = int((synth_.rng >> 20) % 256);
        }
        ++synth_.frame;
        D3D11_BOX box{UINT(ox), UINT(oy), 0, UINT(ox + deskW_), UINT(oy + deskH_), 1};
        ctx_->CopySubresourceRegion(desktopTex_.get(), 0, 0, 0, 0, synth_.tex.get(), 0, &box);
        synth_.sentStatic = true;
        return 1;
    }
#endif

    void unmapStaging() {
        if (mapped_ && ctx_) ctx_->Unmap(mapped_, 0);
        mapped_ = nullptr;
    }

    void releaseResources() {
        unmapStaging();
        gpuViews_.clear();
        gpuQuery_.reset();
        inView_.reset();
        outView_.reset();
        vp_.reset();
        vpEnum_.reset();
        vctx_.reset();
        vdev_.reset();
        nv12Tex_.reset();
        nv12Staging_.reset();
        bgraStaging_.reset();
        composeTex_.reset();
        desktopTex_.reset();
    }

    unsigned adapterIdx_ = 0, outputIdx_ = 0;
    int originX_ = 0, originY_ = 0;
    int deskW_ = 0, deskH_ = 0;
    int targetW_ = 0, targetH_ = 0, texH_ = 0;
    bool cursor_ = true;
    bool haveImage_ = false;
    bool firstFrame_ = true;

    Com<IDXGIAdapter1> adapter_;
    Com<IDXGIOutput> output_;
    Com<ID3D11Device> dev_;
    Com<ID3D11DeviceContext> ctx_;
    Com<IDXGIOutputDuplication> dup_;
    Com<ID3D11Texture2D> desktopTex_, composeTex_, bgraStaging_, nv12Tex_, nv12Staging_;
    Com<ID3D11VideoDevice> vdev_;
    Com<ID3D11VideoContext> vctx_;
    Com<ID3D11VideoProcessorEnumerator> vpEnum_;
    Com<ID3D11VideoProcessor> vp_;
    Com<ID3D11VideoProcessorInputView> inView_;
    Com<ID3D11VideoProcessorOutputView> outView_;
    ID3D11Texture2D* mapped_ = nullptr;   // currently mapped staging (owned by the Com<> members below)
};

// =============================================================================
class WindowCapturer final : public ScreenCapturer {
public:
    ~WindowCapturer() override { stop(); }
    const char* backendName() const override { return "PrintWindow"; }

    bool start(const CaptureSource& src, int, int, bool drawCursor, std::string* err) override {
        unsigned long long h = 0;
        if (std::sscanf(src.id.c_str(), "win:%llx", &h) != 1 || !IsWindow(reinterpret_cast<HWND>(uintptr_t(h)))) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Pencere bulunamadı");
            return false;
        }
        hwnd_ = reinterpret_cast<HWND>(uintptr_t(h));
        cursor_ = drawCursor;
        HDC screen = GetDC(nullptr);
        memDc_ = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        return memDc_ != nullptr;
    }

    void stop() override {
        if (bmp_) { DeleteObject(bmp_); bmp_ = nullptr; }
        if (memDc_) { DeleteDC(memDc_); memDc_ = nullptr; }
        w_ = h_ = 0;
    }

    int capture(RawFrame& out, int timeoutMs) override {
        // PrintWindow reports no changes; the pace is set by the caller
        (void)timeoutMs;
        if (!IsWindow(hwnd_)) return -1;
        if (IsIconic(hwnd_)) return 0;
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const int w = std::max(2, int(rc.right - rc.left)) & ~1;
        const int h = std::max(2, int(rc.bottom - rc.top)) & ~1;
        if (w != w_ || h != h_) {
            if (bmp_) DeleteObject(bmp_);
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h; // top to bottom
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            bmp_ = CreateDIBSection(memDc_, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits_), nullptr, 0);
            if (!bmp_) return -1;
            SelectObject(memDc_, bmp_);
            w_ = w;
            h_ = h;
        }
        if (!PrintWindow(hwnd_, memDc_, PW_CLIENTONLY | PW_RENDERFULLCONTENT)) {
            HDC wdc = GetDC(hwnd_);
            BitBlt(memDc_, 0, 0, w_, h_, wdc, 0, 0, SRCCOPY);
            ReleaseDC(hwnd_, wdc);
        }
        if (cursor_) {
            POINT origin{0, 0};
            ClientToScreen(hwnd_, &origin);
            drawCursorOn(memDc_, origin.x, origin.y);
        }
        GdiFlush();
        out.format = RawPixelFormat::BGRA;
        out.width = w_;
        out.height = h_;
        out.data[0] = bits_;
        out.stride[0] = w_ * 4;
        return 1;
    }

private:
    HWND hwnd_ = nullptr;
    HDC memDc_ = nullptr;
    HBITMAP bmp_ = nullptr;
    uint8_t* bits_ = nullptr;
    int w_ = 0, h_ = 0;
    bool cursor_ = true;
};

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM lp) {
    auto* list = reinterpret_cast<std::vector<CaptureSource>*>(lp);
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return TRUE;
    DWORD cloaked = 0;
    DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    wchar_t title[256];
    if (GetWindowTextW(hwnd, title, 256) <= 0) return TRUE;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (rc.right - rc.left < 64 || rc.bottom - rc.top < 64) return TRUE;

    CaptureSource s;
    char id[48];
    std::snprintf(id, sizeof(id), "win:%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hwnd)));
    s.id = id;
    s.name = toUtf8(title);
    s.kind = CaptureSource::Kind::Window;
    s.width = int(rc.right - rc.left);
    s.height = int(rc.bottom - rc.top);
    list->push_back(std::move(s));
    return TRUE;
}

} // namespace

std::vector<CaptureSource> enumerateCaptureSources() {
    std::vector<CaptureSource> list;
    Com<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.put())))) {
        int screenNo = 1;
        for (UINT a = 0;; ++a) {
            Com<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(a, adapter.put()) == DXGI_ERROR_NOT_FOUND) break;
            for (UINT o = 0;; ++o) {
                Com<IDXGIOutput> output;
                if (adapter->EnumOutputs(o, output.put()) == DXGI_ERROR_NOT_FOUND) break;
                DXGI_OUTPUT_DESC od{};
                output->GetDesc(&od);
                if (!od.AttachedToDesktop) continue;
                CaptureSource s;
                char id[32];
                std::snprintf(id, sizeof(id), "dxgi:%u:%u", a, o);
                s.id = id;
                s.kind = CaptureSource::Kind::Monitor;
                s.x = od.DesktopCoordinates.left;
                s.y = od.DesktopCoordinates.top;
                s.width = od.DesktopCoordinates.right - od.DesktopCoordinates.left;
                s.height = od.DesktopCoordinates.bottom - od.DesktopCoordinates.top;
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(od.Monitor, &mi)) s.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
                s.name = QCoreApplication::translate("Engine", "Ekran %1").arg(screenNo++).toStdString() +
                         (s.primary ? QCoreApplication::translate("Engine", " (Birincil)").toStdString() : std::string());
                list.push_back(std::move(s));
            }
        }
    }
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&list));
    return list;
}

std::unique_ptr<ScreenCapturer> createCapturer(const CaptureSource& src) {
    if (src.kind == CaptureSource::Kind::Window) return std::make_unique<WindowCapturer>();
    return std::make_unique<DxgiCapturer>();
}


// ------------------------------------------------------------------ preview
namespace {
bool iconThumbnail(HWND hwnd, int maxW, int maxH, CaptureThumbnail& out) {
    const int tw = std::max(64, maxW), th = std::max(36, maxH);
    HICON icon = nullptr;
    DWORD_PTR r = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 50, &r) && r) icon = HICON(r);
    if (!icon) icon = HICON(GetClassLongPtrW(hwnd, GCLP_HICON));
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = tw;
    bi.bmiHeader.biHeight = -th;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    uint8_t* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    if (!bmp) { DeleteDC(dc); return false; }
    HGDIOBJ old = SelectObject(dc, bmp);
    for (int i = 0; i < tw * th; ++i) { bits[i * 4] = 0x1a; bits[i * 4 + 1] = 0x16; bits[i * 4 + 2] = 0x14; bits[i * 4 + 3] = 255; }
    if (icon) {
        const int s = std::min(64, th / 2);
        DrawIconEx(dc, (tw - s) / 2, (th - s) / 2, icon, s, s, 0, nullptr, DI_NORMAL);
    }
    GdiFlush();
    out.width = tw;
    out.height = th;
    out.bgra.assign(bits, bits + size_t(tw) * th * 4);
    for (size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255;
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    return true;
}
} // namespace

bool captureThumbnail(const CaptureSource& src, int maxW, int maxH, CaptureThumbnail& out) {
    HWND hwnd = nullptr;
    int sx = 0, sy = 0, sw = src.width, sh = src.height;
    const bool window = src.kind == CaptureSource::Kind::Window;
    if (window) {
        unsigned long long h = 0;
        if (std::sscanf(src.id.c_str(), "win:%llx", &h) != 1) return false;
        hwnd = reinterpret_cast<HWND>(uintptr_t(h));
        if (!IsWindow(hwnd)) return false;
        if (IsIconic(hwnd)) return iconThumbnail(hwnd, maxW, maxH, out);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        sw = rc.right - rc.left;
        sh = rc.bottom - rc.top;
    } else {
        sx = src.x;
        sy = src.y;
    }
    if (sw < 2 || sh < 2) return false;
    const double sc = std::min({1.0, double(maxW) / sw, double(maxH) / sh});
    const int tw = std::max(2, int(sw * sc)), th = std::max(2, int(sh * sc));

    HDC screen = GetDC(nullptr);
    HDC dst = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = tw;
    bi.bmiHeader.biHeight = -th;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    uint8_t* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dst, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&bits), nullptr, 0);
    if (!bmp) { DeleteDC(dst); ReleaseDC(nullptr, screen); return false; }
    HGDIOBJ old = SelectObject(dst, bmp);
    SetStretchBltMode(dst, HALFTONE);
    SetBrushOrgEx(dst, 0, 0, nullptr);

    bool ok = true;
    if (window) {
        // full size PrintWindow (DWM/DirectX windows included), then shrink
        HDC full = CreateCompatibleDC(screen);
        BITMAPINFO fb = bi;
        fb.bmiHeader.biWidth = sw;
        fb.bmiHeader.biHeight = -sh;
        uint8_t* fbits = nullptr;
        HBITMAP fbmp = CreateDIBSection(full, &fb, DIB_RGB_COLORS, reinterpret_cast<void**>(&fbits), nullptr, 0);
        if (fbmp) {
            HGDIOBJ fold = SelectObject(full, fbmp);
            if (!PrintWindow(hwnd, full, PW_CLIENTONLY | PW_RENDERFULLCONTENT)) {
                HDC wdc = GetDC(hwnd);
                BitBlt(full, 0, 0, sw, sh, wdc, 0, 0, SRCCOPY);
                ReleaseDC(hwnd, wdc);
            }
            StretchBlt(dst, 0, 0, tw, th, full, 0, 0, sw, sh, SRCCOPY);
            SelectObject(full, fold);
            DeleteObject(fbmp);
        } else {
            ok = false;
        }
        DeleteDC(full);
    } else {
        StretchBlt(dst, 0, 0, tw, th, screen, sx, sy, sw, sh, SRCCOPY);
    }
    GdiFlush();
    if (ok) {
        out.width = tw;
        out.height = th;
        out.bgra.assign(bits, bits + size_t(tw) * th * 4);
        bool allBlack = true;
        for (size_t i = 0; i < out.bgra.size(); i += 4) {
            out.bgra[i + 3] = 255;
            if (allBlack && (out.bgra[i] | out.bgra[i + 1] | out.bgra[i + 2]) > 8) allBlack = false;
        }
        if (window && allBlack) ok = false;
    }
    SelectObject(dst, old);
    DeleteObject(bmp);
    DeleteDC(dst);
    ReleaseDC(nullptr, screen);
    if (!ok && window) return iconThumbnail(hwnd, maxW, maxH, out);
    return ok;
}

#endif // _WIN32
