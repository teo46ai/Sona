// =============================================================================
//  bench_video - screen sharing path benchmark (Windows, REAL hardware)
//
//  The SAME production sources (no copy): StreamSender (DXGI capture + GPU NV12 + FFmpeg encoder +
//  packetizer/FEC + pacer) -> lossless in-process "network" -> N × StreamReceiver (assembly + D3D11VA
//  decoder + QVideoFrame) -> QVideoSink.
//
//  Content (default --src synthetic): a synthetic GPU source that DOES NOT USE THE SCREEN - content is produced on the GPU
//  and enters the production path of the DXGI capturer (desktopTex -> compose -> VideoProcessor NV12 -> staging Map);
//  only AcquireNextFrame is skipped. --src screen: a topmost window covering the target monitor (GDI) + real
//  DXGI Desktop Duplication; the CPU of the content thread is subtracted from process CPU.
//  Content kinds: static text / scrolling text / high motion (noise).
//  GPU engine use and VRAM: Windows PDH counters (GPU Engine / GPU Process Memory) - NO GPU query that blocks
//  the pipeline (timestamp query + wait) is used.
//
//  Use:
//    bench_video list
//    bench_video run [--src synthetic|screen] [--adapter 0] [--sw 3840] [--sh 2160] [--mon N] [--h 1080] [--fps 60] [--cfps 120] [--kbps 8000] [--secs 10] [--warm 3]
//                    [--content static|scroll|motion] [--enc auto|nvenc|amf|qsv|x264] [--viewers 1]
//                    [--cursor 0|1] [--tag name] [--json path]
//  Output: readable table + "METRIK video_bench k=v ..." line (+ optional JSON line).
//  End to end (glass to glass) latency is not measured: no camera rig. "capture->sink" = capture->send +
//  send->sink (the latter at ms resolution).
// =============================================================================

#include "adaptive/AdaptivePolicy.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QGuiApplication>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoSink>

#include <windows.h>
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "Protocol.h"
#include "platform/Platform.h"
#include "video/StreamReceiver.h"
#include "perf/PerfSourcesVideo.h"
#include "perf/PerfSourcesAudio.h"
#include "audio/AudioEngine.h"
#include <opus.h>
#include <mmsystem.h>
#include "perf_probe.h"
#include "video/StreamSender.h"
#include "video/VideoMetrics.h"

// ---------------------------------------------------------------- allocation counter (only code compiled into this binary:
// StreamSender/Receiver/Capture + bench; allocations inside Qt/FFmpeg DLLs are not counted -> page faults reported separately)
static std::atomic<uint64_t> g_news{0};
static thread_local uint64_t t_news = 0;   // per thread (perfmon probe allocation measurement)
static std::atomic<uint64_t> g_benchNews{0};   // the bench's own measurement allocations (PDH sampling) - subtracted
void* operator new(size_t n) {
    g_news.fetch_add(1, std::memory_order_relaxed);
    ++t_news;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) {
    g_news.fetch_add(1, std::memory_order_relaxed);
    ++t_news;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

namespace {

using videometrics::HistSnap;
using videometrics::since;
using videometrics::snap;
using Summary = audiometrics::Histogram::Summary;

struct Options {
    int mon = -1;
    std::string src = "synthetic";   // synthetic (screen not used) | screen (content window covers the monitor)
    int adapter = 0, srcW = 3840, srcH = 2160;
    int height = 1080;
    int fps = 60;
    int cfps = 120;   // content window draw rate (faster than capture: a new frame every tick)
    int kbps = 8000;
    double secs = 10;
    double warm = 3;
    std::string content = "scroll";
    std::string enc = "auto";
    int viewers = 1;
    bool cursor = false;
    std::string tag;
    std::string json;
    std::string dump;     // write the last presented frame raw (quality comparison: tools/video-quality.py)
    int keystormMs = 0;
    int perfmon = 0;       // 0 none | 1 Performance Monitor panel closed | 2 panel open (REAL collection code, QTimer on the main thread)
    int audio = 0;         // >0: production AudioEngine in the same process (no devices) + this many remote speakers (audio+video together)
    int perfPeriod = 0;    // >0: force the interval (ms; stress)
    int adaptive = 0;      // Adaptive Engine: 0 none | 1 shadow | 2 active (needs --perfmon; policy is the production AdaptivePolicy)
    int hidden = 0;        // resource management: 0 visible | 1 presentation paused (E1) | 2 + GPU->CPU transfer thinned (E2)
    double lossAt = 0;
    int joins = 0;        // >0: this many viewers join one by one during measurement; first frame time measured (V-10)    // >0: after this second fake 90% loss feedback (adaptation: bitrate/fps drop, encoder reopened)   // >0: requestKeyframe at this interval (resilience to a request storm)
};

uint64_t ft2us(const FILETIME& f) { return ((uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 10; }

// ---------------------------------------------------------------- content window
class ContentWindow {
public:
    ~ContentWindow() { stop(); }
    bool start(const CaptureSource& src, const std::string& kind, int fps) {
        src_ = src;
        kind_ = kind;
        fps_ = std::max(1, fps);
        running_ = true;
        th_ = std::thread([this] { run(); });
        while (!ready_.load() && running_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return ready_.load();
    }
    void stop() {
        running_ = false;
        if (th_.joinable()) th_.join();
    }
    uint64_t cpuUs() const { return cpuUs_.load(); }
    uint64_t framesDrawn() const { return frames_.load(); }

private:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

    void run() {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW wc{};
        wc.lpfnWndProc = proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"SonaBenchContent";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        const int W = src_.width, H = src_.height;
        HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"bench",
                                    WS_POPUP | WS_VISIBLE, src_.x, src_.y, W, H, nullptr, nullptr, wc.hInstance, nullptr);
        if (!hwnd) {
            running_ = false;
            return;
        }
        HDC wdc = GetDC(hwnd);
        // source bitmap: 3× height of text for scrolling, (W+256)×(H+256) noise for motion
        const int SW = kind_ == "motion" ? W + 256 : W;
        const int SH = kind_ == "motion" ? H + 256 : kind_ == "scroll" ? H * 3 : H;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = SW;
        bi.bmiHeader.biHeight = -SH;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC mdc = CreateCompatibleDC(wdc);
        HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(mdc, bmp);
        auto* px = static_cast<uint32_t*>(bits);
        if (kind_ == "motion") {
            std::mt19937 rng(7);
            for (size_t i = 0; i < size_t(SW) * SH; ++i) px[i] = rng() & 0x00FFFFFF;
        } else {
            for (size_t i = 0; i < size_t(SW) * SH; ++i) px[i] = 0x00FFFFFF;
            const int fontPx = std::max(12, H / 60);
            HFONT font = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                                     L"Segoe UI");
            HGDIOBJ of = SelectObject(mdc, font);
            SetBkMode(mdc, TRANSPARENT);
            static const wchar_t* words[] = {L"yayın", L"gecikme", L"kodlayıcı", L"çözücü", L"paket", L"kare",
                                             L"görüntü", L"ekran", L"metin", L"okunabilirlik", L"renk", L"Sona",
                                             L"0123456789", L"ağ", L"FEC", L"NACK", L"D3D11", L"NV12"};
            std::mt19937 rng(3);
            int line = 0;
            for (int y = 4; y + fontPx < SH; y += fontPx + fontPx / 3, ++line) {
                std::wstring s = std::to_wstring(line) + L". ";
                while (int(s.size()) * fontPx / 2 < SW - 40) s += std::wstring(words[rng() % 18]) + L" ";
                SetTextColor(mdc, line % 7 == 0 ? RGB(200, 30, 30) : line % 5 == 0 ? RGB(20, 90, 200) : RGB(20, 20, 20));
                TextOutW(mdc, 12, y, s.c_str(), int(s.size()));
            }
            SelectObject(mdc, of);
            DeleteObject(font);
        }
        BitBlt(wdc, 0, 0, W, H, mdc, 0, 0, SRCCOPY);
        ready_ = true;

        const auto period = std::chrono::microseconds(1'000'000 / fps_);
        auto next = std::chrono::steady_clock::now();
        int frame = 0;
        std::mt19937 rng(11);
        const int step = std::max(2, H / 270);   // scroll step: ~4 px @1080p
        while (running_.load()) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            if (kind_ == "scroll") {
                const int y = (frame * step) % (SH - H);
                BitBlt(wdc, 0, 0, W, H, mdc, 0, y, SRCCOPY);
                ++frames_;
            } else if (kind_ == "motion") {
                BitBlt(wdc, 0, 0, W, H, mdc, int(rng() % 256), int(rng() % 256), SRCCOPY);
                // hareketli bloklar
                for (int b = 0; b < 6; ++b) {
                    RECT rc;
                    const int bx = (frame * (7 + b * 3) + b * 300) % std::max(1, W - 200);
                    const int by = (frame * (5 + b * 2) + b * 170) % std::max(1, H - 200);
                    SetRect(&rc, bx, by, bx + 200, by + 200);
                    HBRUSH br = CreateSolidBrush(RGB((b * 50 + frame) & 255, (b * 90) & 255, (255 - frame) & 255));
                    FillRect(wdc, &rc, br);
                    DeleteObject(br);
                }
                ++frames_;
            }
            ++frame;
            FILETIME c, e, k, u;
            if (GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) cpuUs_ = ft2us(k) + ft2us(u);
            next += period;
            std::this_thread::sleep_until(next);
            if (std::chrono::steady_clock::now() - next > period * 4) next = std::chrono::steady_clock::now();
        }
        SelectObject(mdc, old);
        DeleteObject(bmp);
        DeleteDC(mdc);
        ReleaseDC(hwnd, wdc);
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
    }

    CaptureSource src_;
    std::string kind_;
    int fps_ = 60;
    std::thread th_;
    std::atomic<bool> running_{false}, ready_{false};
    std::atomic<uint64_t> cpuUs_{0}, frames_{0};
};

// ---------------------------------------------------------------- lossless in-process network (allocation free ring)
class LoopbackNet {
public:
    explicit LoopbackNet(std::vector<StreamReceiver*> rx) : rx_(std::move(rx)), slots_(kSlots) {
        th_ = std::thread([this] { run(); });
    }
    ~LoopbackNet() {
        running_ = false;
        cv_.notify_all();
        if (th_.joinable()) th_.join();
    }
    void send(const uint8_t* p, size_t n) {
        {
            std::lock_guard lk(m_);
            if (count_ == kSlots || n > proto::kMaxUdpPacket) {
                ++overflow_;
                return;
            }
            Slot& s = slots_[(head_ + count_) % kSlots];
            s.len = uint16_t(n);
            std::memcpy(s.data, p, n);
            ++count_;
        }
        cv_.notify_one();
    }
    uint64_t overflow() const { return overflow_; }
    // Viewer joining while running (the network thread delivers from the next packet)
    void addReceiver(StreamReceiver* r) {
        std::lock_guard lk(rxM_);
        rx_.push_back(r);
    }
    // Viewer leaving while running: once the network thread finishes delivering, the last receiver is removed (then destroyable)
    // PerfMonitor read: under rxM_ like AppController::forEachReceiver, atomic reads only
    template <class F>
    void forEachRx(F f, audiometrics::Histogram* waitNs, audiometrics::Histogram* holdNs) {
        const uint64_t t0 = audiometrics::nowNs();
        std::lock_guard lk(rxM_);
        const uint64_t t1 = audiometrics::nowNs();
        for (size_t i = 0; i < rx_.size(); ++i) f(uint32_t(rx_[i]->userId()), *rx_[i]);
        if (waitNs) waitNs->record(t1 - t0);
        if (holdNs) holdNs->record(audiometrics::nowNs() - t1);
    }
    // rxM_ wait time of the network thread (ns) — measured in every mode
    audiometrics::Histogram netRxWaitNs;
    void removeLastReceiver() {
        std::lock_guard lk(rxM_);
        if (!rx_.empty()) rx_.pop_back();
    }

private:
    struct Slot {
        uint16_t len = 0;
        uint8_t data[proto::kMaxUdpPacket];
    };
    static constexpr size_t kSlots = 16384;
    void run() {
        platform::setCurrentThreadName("bench-net");
        Slot local;
        uint64_t lastTick = 0;
        while (running_.load()) {
            bool have = false;
            {
                std::unique_lock lk(m_);
                cv_.wait_for(lk, std::chrono::milliseconds(5), [&] { return count_ > 0 || !running_.load(); });
                if (count_ > 0) {
                    const Slot& s = slots_[head_];
                    local.len = s.len;
                    std::memcpy(local.data, s.data, s.len);
                    head_ = (head_ + 1) % kSlots;
                    --count_;
                    have = true;
                }
            }
            const uint64_t w0 = audiometrics::nowNs();
            std::lock_guard rlk(rxM_);
            netRxWaitNs.record(audiometrics::nowNs() - w0);
            if (have)
                for (auto* r : rx_) r->onPacket(local.data + proto::kUdpHeaderSize, local.len - proto::kUdpHeaderSize);
            const uint64_t now = platform::monotonicUs();
            if (now - lastTick > 20'000) {   // like the production network thread tick
                for (auto* r : rx_) r->tick();
                lastTick = now;
            }
        }
    }
    std::vector<StreamReceiver*> rx_;   // under rxM_
    std::mutex rxM_;
    std::vector<Slot> slots_;
    size_t head_ = 0, count_ = 0;
    uint64_t overflow_ = 0;
    std::mutex m_;
    std::condition_variable cv_;
    std::atomic<bool> running_{true};
    std::thread th_;
};

// ---------------------------------------------------------------- PDH: GPU engines + VRAM
class GpuCounters {
public:
    bool open() {
        if (PdhOpenQueryW(nullptr, 0, &q_) != ERROR_SUCCESS) return false;
        PdhAddEnglishCounterW(q_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &eng_);
        PdhAddEnglishCounterW(q_, L"\\GPU Process Memory(*)\\Dedicated Usage", 0, &ded_);
        PdhAddEnglishCounterW(q_, L"\\GPU Process Memory(*)\\Shared Usage", 0, &shr_);
        PdhCollectQueryData(q_);
        pidTag_ = L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_";
        return true;
    }
    ~GpuCounters() {
        if (q_) PdhCloseQuery(q_);
    }
    // Sample and accumulate (main thread, ~500 ms)
    void sample() {
        if (!q_ || PdhCollectQueryData(q_) != ERROR_SUCCESS) return;
        std::map<std::string, double> proc, sys;
        forEach(eng_, [&](const std::wstring& name, double v) {
            const auto p = name.find(L"engtype_");
            if (p == std::wstring::npos) return;
            const std::string type(name.begin() + long(p + 8), name.end());
            // separate by luid: the same engine type on several GPUs
            const auto l = name.find(L"luid_");
            const std::string luid = l == std::wstring::npos ? "" : std::string(name.begin() + long(l + 5), name.begin() + long(l + 5 + 21));
            const std::string key = luid + "|" + type;
            sys[key] += v;
            if (name.find(pidTag_) != std::wstring::npos) proc[key] += v;
        });
        double ded = 0, shr = 0;
        forEach(ded_, [&](const std::wstring& n, double v) { if (n.find(pidTag_) != std::wstring::npos) ded += v; });
        forEach(shr_, [&](const std::wstring& n, double v) { if (n.find(pidTag_) != std::wstring::npos) shr += v; });
        for (auto& [k, v] : proc) procAcc_[k] += v;
        for (auto& [k, v] : sys) sysAcc_[k] += v;
        dedMax_ = std::max(dedMax_, ded);
        shrMax_ = std::max(shrMax_, shr);
        ++n_;
    }
    void reset() {
        procAcc_.clear();
        sysAcc_.clear();
        n_ = 0;
        dedMax_ = shrMax_ = 0;
    }
    int n() const { return n_; }
    const std::map<std::string, double>& proc() const { return procAcc_; }
    const std::map<std::string, double>& sys() const { return sysAcc_; }
    double dedMaxMB() const { return dedMax_ / 1048576.0; }
    double shrMaxMB() const { return shrMax_ / 1048576.0; }

private:
    template <class F>
    void forEach(PDH_HCOUNTER c, F f) {
        if (!c) return;
        DWORD size = 0, count = 0;
        if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr) != PDH_MORE_DATA)
            return;
        buf_.resize(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf_.data());
        if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items) != ERROR_SUCCESS)
            return;
        for (DWORD i = 0; i < count; ++i)
            if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                f(std::wstring(items[i].szName), items[i].FmtValue.doubleValue);
    }
    PDH_HQUERY q_ = nullptr;
    PDH_HCOUNTER eng_ = nullptr, ded_ = nullptr, shr_ = nullptr;
    std::wstring pidTag_;
    std::vector<uint8_t> buf_;
    std::map<std::string, double> procAcc_, sysAcc_;
    double dedMax_ = 0, shrMax_ = 0;
    int n_ = 0;
};

// LUID -> adapter name
std::map<std::string, std::string> adapterNames() {
    std::map<std::string, std::string> m;
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f)))) return m;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        a->GetDesc1(&d);
        char key[32];
        std::snprintf(key, sizeof(key), "0x%08lX_0x%08lX", (unsigned long)d.AdapterLuid.HighPart,
                      (unsigned long)d.AdapterLuid.LowPart);
        char name[128];
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof(name), nullptr, nullptr);
        m[key] = name;
        a->Release();
    }
    f->Release();
    return m;
}

struct ProcSample {
    uint64_t cpuUs = 0, wallUs = 0, pageFaults = 0, privateBytes = 0, workingSet = 0, news = 0;
};
ProcSample procSample() {
    ProcSample s;
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    s.cpuUs = ft2us(k) + ft2us(u);
    s.wallUs = platform::monotonicUs();
    PROCESS_MEMORY_COUNTERS_EX pm{};
    pm.cb = sizeof(pm);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm), sizeof(pm));
    s.pageFaults = pm.PageFaultCount;
    s.privateBytes = pm.PrivateUsage;
    s.workingSet = pm.WorkingSetSize;
    s.news = g_news.load() - g_benchNews.load();
    return s;
}

std::string fmtSum(const Summary& s) {
    char b[160];
    std::snprintf(b, sizeof(b), "n=%-6llu ort %7.2f  p50 %7.2f  p95 %7.2f  p99 %7.2f  max %7.2f ms",
                  (unsigned long long)s.count, s.mean / 1000.0, s.p50 / 1000.0, s.p95 / 1000.0, s.p99 / 1000.0,
                  s.max / 1000.0);
    return b;
}

struct SenderSnaps {
    HistSnap captureProc, mapWait, convert, submitInterval, encode, captureToSend, paceDelay, gpuSync;
    uint64_t gpuFrames, readback, upload;
    uint64_t captured, statics, resent, pool, mailbox, encoded, keys, bytes, sentBytes, sentPkts, reopen;
};
SenderSnaps takeSender(const videometrics::SenderMetrics& m) {
    SenderSnaps s;
    s.captureProc = snap(m.captureProcUs);
    s.mapWait = snap(m.mapWaitUs);
    s.convert = snap(m.convertUs);
    s.submitInterval = snap(m.submitIntervalUs);
    s.encode = snap(m.encodeUs);
    s.captureToSend = snap(m.captureToSendUs);
    s.paceDelay = snap(m.paceDelayUs);
    s.gpuSync = snap(m.gpuSyncUs);
    s.gpuFrames = m.gpuFrames.v;
    s.readback = m.readbackBytes.v;
    s.upload = m.uploadBytes.v;
    s.captured = m.framesCaptured.v;
    s.statics = m.framesStatic.v;
    s.resent = m.framesResent.v;
    s.pool = m.poolExhausted.v;
    s.mailbox = m.mailboxDropped.v;
    s.encoded = m.framesEncoded.v;
    s.keys = m.keyframes.v;
    s.bytes = m.encodedBytes.v;
    s.sentBytes = m.bytesSent.v;
    s.sentPkts = m.packetsSent.v;
    s.reopen = m.encoderReopens.v;
    return s;
}
struct RecvSnaps {
    HistSnap decode, transfer, presentCopy, queueWait, sendToPresent, assemble;
    uint64_t decoded, presented, superseded, drops;
};
RecvSnaps takeRecv(const videometrics::ReceiverMetrics& m) {
    RecvSnaps s;
    s.decode = snap(m.decodeUs);
    s.transfer = snap(m.transferUs);
    s.presentCopy = snap(m.presentCopyUs);
    s.queueWait = snap(m.queueWaitUs);
    s.sendToPresent = snap(m.sendToPresentUs);
    s.assemble = snap(m.assembleUs);
    s.decoded = m.framesDecoded.v;
    s.presented = m.framesPresented.v;
    s.superseded = m.framesSuperseded.v;
    s.drops = m.dropTimeout.v + m.dropGap.v + m.dropJumpToKey.v + m.dropQueueFull.v + m.discardWaitKey.v;
    return s;
}

// ---------------------------------------------------------------- concurrent audio in the same process (--audio N)
// Production AudioEngine without devices: 10 ms device thread (onPlayback+onCapture) + one Opus packet every 20 ms
// for N speakers (onVoicePacket). SYNTHETIC: no real audio device/driver. SAME process as the video path and PerfMonitor probe.
class MixedAudio {
public:
    explicit MixedAudio(int speakers) : n_(speakers) {}
    ~MixedAudio() { stop(); }
    bool start() {
        timeBeginPeriod(1);
        AudioEngine::Config cfg;
        cfg.echoCancel = true;
        cfg.noiseSuppression = true;
        eng.startHeadless(cfg);
        eng.setSender([](const uint8_t*, size_t) {}, 1);
        eng.setTransmitEnabled(true);
        int e = 0;
        OpusEncoder* enc = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &e);
        opus_encoder_ctl(enc, OPUS_SET_BITRATE(64000));
        opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
        packets_.resize(size_t(n_));
        for (int sp = 0; sp < n_; ++sp) {
            const double f0 = 110.0 + 17.0 * sp;
            for (int k = 0; k < 100; ++k) {   // 2 s loop
                float pcm[960];
                for (int i = 0; i < 960; ++i) {
                    const double t = double(k * 960 + i) / 48000.0;
                    const double env = 0.5 + 0.5 * std::sin(2 * 3.14159265 * 3.0 * t + sp);
                    pcm[i] = float(0.2 * env * (std::sin(2 * 3.14159265 * f0 * t) + 0.5 * std::sin(2 * 3.14159265 * 2.1 * f0 * t)));
                }
                uint8_t buf[1500];
                const int nb = opus_encode_float(enc, pcm, 960, buf + 7, int(sizeof(buf)) - 7);
                proto::putU16(buf, uint16_t(k));
                proto::putU32(buf + 2, uint32_t(k) * 960u);
                buf[6] = uint8_t(proto::VoiceSpeaking);
                packets_[size_t(sp)].emplace_back(buf, buf + 7 + std::max(nb, 0));
            }
        }
        opus_encoder_destroy(enc);
        run_ = true;
        const auto t0 = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        dev_ = std::thread([this, t0] {
            platform::setCurrentThreadName("bench-adev");
            std::vector<float> mic(480), out(960);
            uint32_t seed = 12345;
            for (uint64_t i = 0; run_.load(); ++i) {
                std::this_thread::sleep_until(t0 + std::chrono::microseconds(int64_t(i) * 10000));
                eng.onPlayback(out.data(), 480);
                for (int j = 0; j < 480; ++j) {
                    seed = seed * 1664525u + 1013904223u;
                    mic[size_t(j)] = 0.05f * (float(seed >> 8) / 8388608.0f - 1.0f);
                }
                eng.onCapture(mic.data(), 480);
            }
        });
        net_ = std::thread([this, t0] {
            platform::setCurrentThreadName("bench-anet");
            uint8_t buf[1600];
            for (uint64_t k = 0; run_.load(); ++k) {
                std::this_thread::sleep_until(t0 + std::chrono::milliseconds(3000 + int64_t(k) * 20));
                for (int sp = 0; sp < n_; ++sp) {
                    const auto& pk = packets_[size_t(sp)][size_t(k % 100)];
                    std::memcpy(buf, pk.data(), pk.size());
                    proto::putU16(buf, uint16_t(k));
                    proto::putU32(buf + 2, uint32_t(k) * 960u);
                    eng.onVoicePacket(uint32_t(300 + sp), buf, pk.size());
                }
            }
        });
        return true;
    }
    void stop() {
        if (!run_.exchange(false)) return;
        if (dev_.joinable()) dev_.join();
        if (net_.joinable()) net_.join();
        eng.setSender(nullptr, 0);
        eng.stop();
    }
    AudioEngine eng;

private:
    int n_;
    std::atomic<bool> run_{false};
    std::thread dev_, net_;
    std::vector<std::vector<std::vector<uint8_t>>> packets_;
};

int runBench(QGuiApplication& app, const Options& o) {
    auto sources = enumerateCaptureSources();
    std::vector<CaptureSource> mons;
    for (auto& s : sources)
        if (s.kind == CaptureSource::Kind::Monitor) mons.push_back(s);
    if (mons.empty()) {
        std::puts("no monitor");
        return 2;
    }
    int mi = o.mon;
    if (mi < 0) mi = int(std::find_if(mons.begin(), mons.end(), [](auto& s) { return s.primary; }) - mons.begin());
    if (mi < 0 || mi >= int(mons.size())) mi = 0;
    CaptureSource src = mons[size_t(mi)];

    ContentWindow content;
    if (o.src == "screen") {
        if (!content.start(src, o.content, o.cfps)) {
            std::puts("could not open the content window");
            return 2;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    } else {
        // Synthetic GPU source: does not touch the screen (see CaptureWin.cpp TELSIZ_CAPTURE_SYNTHETIC)
        src = CaptureSource{};
        src.id = "synthetic:" + std::to_string(o.adapter) + ":" + std::to_string(o.srcW) + "x" + std::to_string(o.srcH) +
                 ":" + o.content + ":" + std::to_string(o.cfps);
        src.name = "sentetik";
        src.width = o.srcW;
        src.height = o.srcH;
        mi = -1;
    }

    std::vector<std::unique_ptr<StreamReceiver>> rx;
    std::vector<StreamReceiver*> rxp;
    std::vector<std::unique_ptr<QVideoSink>> sinks;
    for (int i = 0; i < std::max(1, o.viewers); ++i) {
        rx.push_back(std::make_unique<StreamReceiver>(uint32_t(100 + i)));
        sinks.push_back(std::make_unique<QVideoSink>());
        rx.back()->setVideoSink(sinks.back().get());
        rx.back()->setRttMs(2);
        rxp.push_back(rx.back().get());
    }
    // presentation interval (first viewer; main thread)
    audiometrics::Histogram presentInterval;
    uint64_t lastPresent = 0;
    QVideoFrame lastFrame;   // --dump: last presented frame (reference; no copy)
    QObject::connect(sinks[0].get(), &QVideoSink::videoFrameChanged, &app, [&](const QVideoFrame& vf) {
        if (!o.dump.empty()) lastFrame = vf;
        const uint64_t now = platform::monotonicUs();
        if (lastPresent) presentInterval.record(now - lastPresent);
        lastPresent = now;
    });

    // Viewers joining later (V-10 first frame time): defined before the network, destroyed after the network closes
    std::vector<std::unique_ptr<StreamReceiver>> joinRx;
    std::vector<std::unique_ptr<QVideoSink>> joinSinks;
    audiometrics::Histogram joinFirstUs;
    std::vector<uint64_t> joinT0;
    auto net = std::make_unique<LoopbackNet>(rxp);
    StreamSender sender;
    for (auto* r : rxp)
        QObject::connect(r, &StreamReceiver::keyframeNeeded, &app, [&sender](quint32) { sender.requestKeyframe(); });
    QTimer joiner;
    if (o.joins > 0) {
        QObject::connect(&joiner, &QTimer::timeout, &app, [&] {
            if (int(joinRx.size()) >= o.joins) {
                joiner.stop();
                return;
            }
            const size_t idx = joinRx.size();
            joinRx.push_back(std::make_unique<StreamReceiver>(uint32_t(500 + idx)));
            joinSinks.push_back(std::make_unique<QVideoSink>());
            StreamReceiver* r = joinRx.back().get();
            r->setVideoSink(joinSinks.back().get());
            r->setRttMs(2);
            QObject::connect(r, &StreamReceiver::keyframeNeeded, &app, [&sender](quint32) { sender.requestKeyframe(); });
            joinT0.push_back(platform::monotonicUs());
            auto done = std::make_shared<bool>(false);
            QObject::connect(joinSinks.back().get(), &QVideoSink::videoFrameChanged, &app, [&, idx, done](const QVideoFrame&) {
                if (*done) return;
                *done = true;
                joinFirstUs.record(platform::monotonicUs() - joinT0[idx]);
            });
            net->addReceiver(r);
            sender.requestKeyframe();   // in production the server asks for a keyframe at once on StreamSubscribe (Server.cpp)
        });
    }
    StreamSender::Config cfg;
    cfg.source = src;
    cfg.targetHeight = o.height;
    cfg.fps = o.fps;
    cfg.bitrateKbps = o.kbps;
    cfg.encoder = o.enc;
    cfg.drawCursor = o.cursor;
    cfg.gpuEncode = qEnvironmentVariableIntValue("TELSIZ_GPU_ENCODE") == 1;   // deneysel GPU yolu
    std::string err;
    LoopbackNet* netp = net.get();
    if (!sender.start(cfg, 7, [netp](const uint8_t* d, size_t n) { netp->send(d, n); },
                      [](const std::string& e) { std::printf("ERROR: %s\n", e.c_str()); }, &err)) {
        std::printf("could not start the stream: %s\n", err.c_str());
        return 2;
    }

    std::unique_ptr<MixedAudio> mixed;
    if (o.audio > 0) {
        mixed = std::make_unique<MixedAudio>(o.audio);
        mixed->start();
    }
    // Performance Monitor probe: QTimer on the main thread (like onSlowTick from the GUI thread in production)
    audiometrics::Histogram probeRxWait, probeRxHold;
    harness::PerfProbe probe(harness::PerfProbe::Mode(o.perfmon), o.perfPeriod,
        [&](perf::PerfInputs& in) {
            perf::collectVideoTx(in.vtx, sender, o.perfmon == 2);
            if (mixed) perf::collectAudio(in.audio, mixed->eng, true, 1);
            netp->forEachRx([&](uint32_t id, const StreamReceiver& r) {
                if (in.rxCount >= perf::kMaxRx) { ++in.rxOverflow; return; }
                perf::collectRx(in.rx[size_t(in.rxCount++)], id, r);
            }, &probeRxWait, &probeRxHold);
        },
        [] { return uint64_t(t_news); });
    QTimer perfTimer;
    if (o.perfmon > 0) {
        probe.begin();
        QObject::connect(&perfTimer, &QTimer::timeout, &app, [&] { probe.tickOnce(); });
        perfTimer.start(probe.effectivePeriodMs());
    }
    GpuCounters gpu;
    gpu.open();
    QTimer sampler;
    QObject::connect(&sampler, &QTimer::timeout, &app, [&] {
        const uint64_t a = g_news.load();
        gpu.sample();
        g_benchNews += g_news.load() - a;
    });
    sampler.start(500);
    // as in production: viewer feedback + adaptation (~1 s)
    // Adaptive Engine (production AdaptivePolicy): reads the perf probe snapshot, gives the ceiling to the sender (active only)
    adaptive::State astate;
    audiometrics::Histogram aStepCost;
    int qChanges = 0, lastQk = 0, lastQf = 0;
    QTimer adapt;
    const uint64_t benchT0 = platform::monotonicUs();
    QObject::connect(&adapt, &QTimer::timeout, &app, [&] {
        const bool fakeLoss = o.lossAt > 0 && double(platform::monotonicUs() - benchT0) / 1e6 >= o.lossAt;
        for (auto* r : rxp) {
            int loss = 0, kbps = 0, raw = 0, qd = 0;
            r->feedbackSample(loss, kbps, raw, qd);
            if (fakeLoss) loss = raw = 900;
            sender.onViewerFeedback(r->userId(), loss, kbps, raw, qd);
        }
        sender.adaptTick();
        if (o.adaptive > 0 && o.perfmon > 0) {
            adaptive::Input in = adaptive::fromSnapshot(probe.collector().latest());
            if (in.seq != 0) {
                const uint64_t t0 = audiometrics::nowNs();
                const auto q = sender.quality();
                in.nowNs = t0;
                in.gen = 1;
                in.mode = adaptive::Mode(o.adaptive);
                in.streaming = true;
                in.userKbps = sender.userMaxKbps();
                in.userFps = sender.userFps();
                in.senderCeilKbps = q.ceilKbps;
                in.senderCeilFps = q.ceilFps;
                const auto res = astate.step(in);
                aStepCost.record(audiometrics::nowNs() - t0);
                sender.setPolicyCeiling(res.apply ? res.ceilKbps : 0, res.apply ? res.ceilFps : 0);
            }
        }
        const auto q2 = sender.quality();
        if (lastQk != 0 && (q2.kbps != lastQk || q2.fps != lastQf)) ++qChanges;
        lastQk = q2.kbps;
        lastQf = q2.fps;
    });
    adapt.start(1000);
    QTimer storm;
    if (o.keystormMs > 0) {
        QObject::connect(&storm, &QTimer::timeout, &app, [&] { sender.requestKeyframe(); });
        storm.start(o.keystormMs);
    }

    SenderSnaps s0;
    std::vector<RecvSnaps> r0;
    ProcSample p0;
    uint64_t content0 = 0;
    HistSnap pi0;
    // Bitrate time series (NVENC overshoot analysis): bytes encoded every 250 ms in the measurement window
    std::vector<std::pair<uint64_t, uint64_t>> rcSamples;
    QTimer rcTimer;
    QObject::connect(&rcTimer, &QTimer::timeout, &app, [&] {
        rcSamples.emplace_back(platform::monotonicUs(), sender.metrics().encodedBytes.v.load());
    });
    if (o.hidden > 0)   // invisible stream: from the start of warm-up (first frame downloaded normally, later ones thinned)
        for (auto* r : rxp) r->setHiddenPaused(true, o.hidden >= 2);
    QTimer::singleShot(int(o.warm * 1000), &app, [&] {
        rcSamples.emplace_back(platform::monotonicUs(), sender.metrics().encodedBytes.v.load());
        rcTimer.start(250);
        s0 = takeSender(sender.metrics());
        r0.clear();
        for (auto* r : rxp) r0.push_back(takeRecv(r->metrics()));
        p0 = procSample();
        content0 = content.cpuUs();
        pi0 = snap(presentInterval);
        gpu.reset();
        if (mixed) mixed->eng.resetMetrics();
    });
    if (o.joins > 0) QTimer::singleShot(int(o.warm * 1000) + 100, &app, [&] { joiner.start(737); });   // so it does not line up with IDRs
    QTimer::singleShot(int((o.warm + o.secs) * 1000), &app, [&] { app.quit(); });
    app.exec();
    if (o.hidden > 0 && !rxp.empty())
        std::printf("METRIK video_hidden tag=%s mod=%d atlanan_aktarim=%llu sunulan_toplam=%llu\n", o.tag.empty() ? "-" : o.tag.c_str(), o.hidden,
                    (unsigned long long)rxp[0]->metrics().transfersSkipped.get(), (unsigned long long)rxp[0]->metrics().framesPresented.get());

    const ProcSample p1 = procSample();
    const uint64_t content1 = content.cpuUs();
    const auto& sm = sender.metrics();
    const SenderSnaps s1 = takeSender(sm);
    const auto st = sender.stats();
    const double secs = double(p1.wallUs - p0.wallUs) / 1e6;
    const int cores = int(std::thread::hardware_concurrency());
    const double procCpu = double(p1.cpuUs - p0.cpuUs) / 1e6 / secs * 100.0;   // one core = 100%
    const double contentCpu = double(content1 - content0) / 1e6 / secs * 100.0;
    const double pipeCpu = procCpu - contentCpu;
    const uint64_t encoded = s1.encoded - s0.encoded, captured = s1.captured - s0.captured;

    std::printf("\n=== bench_video %s | monitor %d %s %dx%d -> %dx%d @%d fps %d kbps | content %s | encoder %s | capture %s | viewers %d ===\n",
                o.tag.c_str(), mi, src.name.c_str(), src.width, src.height, sender.outputWidth(), sender.outputHeight(),
                o.fps, o.kbps, o.content.c_str(), st.encoder.c_str(), st.capture.c_str(), int(rxp.size()));
    const auto sCap = since(sm.captureProcUs, s0.captureProc), sMap = since(sm.mapWaitUs, s0.mapWait),
               sConv = since(sm.convertUs, s0.convert), sInt = since(sm.submitIntervalUs, s0.submitInterval),
               sEnc = since(sm.encodeUs, s0.encode), sC2S = since(sm.captureToSendUs, s0.captureToSend),
               sPace = since(sm.paceDelayUs, s0.paceDelay);
    std::printf("SENDER   capture processing (Acquire->return) %s\n", fmtSum(sCap).c_str());
    std::printf("         staging Map wait             %s\n", fmtSum(sMap).c_str());
    std::printf("         convert (CPU kopya/swscale)  %s\n", fmtSum(sConv).c_str());
    std::printf("         kodlama                      %s\n", fmtSum(sEnc).c_str());
    std::printf("         capture->send queue          %s\n", fmtSum(sC2S).c_str());
    std::printf("         pacer wait                   %s\n", fmtSum(sPace).c_str());
    const auto sGpu = since(sm.gpuSyncUs, s0.gpuSync);
    const uint64_t gpuFr = sm.gpuFrames.v - s0.gpuFrames, rb = sm.readbackBytes.v - s0.readback,
                   up = sm.uploadBytes.v - s0.upload;
    std::printf("         GPU path %s | GPU frames %llu | GPU completion wait %s\n", st.gpuPath ? "ON" : "off",
                (unsigned long long)gpuFr, fmtSum(sGpu).c_str());
    std::printf("         GPU->CPU readback %.1f MB/s (%.2f MB/frame) | CPU frame writes %.1f MB/s\n", rb / 1048576.0 / secs,
                rb / 1048576.0 / double(std::max<uint64_t>(1, captured)), up / 1048576.0 / secs);
    std::printf("         frame interval (new frames)  %s\n", fmtSum(sInt).c_str());
    const double encFps = encoded / secs, capFps = captured / secs;
    std::printf("         FPS encoded %.1f, captured(new) %.1f | unchanged %llu, resent %llu, pool full %llu, mailbox dropped %llu | keyframes %llu, encoder reopen %llu\n",
                encFps, capFps, (unsigned long long)(sm.framesStatic.v - s0.statics),
                (unsigned long long)(sm.framesResent.v - s0.resent), (unsigned long long)(sm.poolExhausted.v - s0.pool),
                (unsigned long long)(sm.mailboxDropped.v - s0.mailbox), (unsigned long long)(sm.keyframes.v - s0.keys),
                (unsigned long long)(sm.encoderReopens.v - s0.reopen));
    const double encKbps = double(s1.bytes - s0.bytes) * 8 / 1000 / secs, netKbps = double(s1.sentBytes - s0.sentBytes) * 8 / 1000 / secs;
    std::printf("         bitrate encoded %.0f kbps, network (header+FEC) %.0f kbps, %.0f pkt/s | pacer queue max %llu | net overflow %llu\n",
                encKbps, netKbps, double(s1.sentPkts - s0.sentPkts) / secs, (unsigned long long)sm.pacerQueueMax.v.load(),
                (unsigned long long)net->overflow());

    double worstPresentFps = 1e9;
    uint64_t rxDropsTotal = 0, rxQueueFull = 0, rxTimeout = 0;
    Summary rDec{}, rTr{}, rPc{}, rS2P{}, rQw{};
    for (size_t i = 0; i < rxp.size(); ++i) {
        const auto& rm = rxp[i]->metrics();
        const RecvSnaps r1 = takeRecv(rm);
        const auto d = since(rm.decodeUs, r0[i].decode), t = since(rm.transferUs, r0[i].transfer),
                   pc = since(rm.presentCopyUs, r0[i].presentCopy), qw = since(rm.queueWaitUs, r0[i].queueWait),
                   s2p = since(rm.sendToPresentUs, r0[i].sendToPresent);
        if (i == 0) {
            rDec = d; rTr = t; rPc = pc; rS2P = s2p; rQw = qw;
            std::printf("VIEWER decoder: %s\n", rxp[i]->stats()["decoder"].toString().toUtf8().constData());
            std::printf("  decode                        %s\n", fmtSum(d).c_str());
            std::printf("  GPU->CPU transfer             %s\n", fmtSum(t).c_str());
            std::printf("  QVideoFrame preparation       %s\n", fmtSum(pc).c_str());
            std::printf("  decoder queue wait            %s\n", fmtSum(qw).c_str());
            std::printf("  send->sink (incl. decode ms)  %s\n", fmtSum(s2p).c_str());
            std::printf("  presentation interval         %s\n", fmtSum(since(presentInterval, pi0)).c_str());
        }
        const double pfps = double(r1.presented - r0[i].presented) / secs;
        rxDropsTotal += r1.drops - r0[i].drops;
        rxQueueFull += rm.dropQueueFull.v.load();
        rxTimeout += rm.dropTimeout.v.load() + rm.dropGap.v.load();
        worstPresentFps = std::min(worstPresentFps, pfps);
        std::printf("  viewer %zu: decoded %.1f fps, presented %.1f fps, skipped without showing %llu, dropped %llu, decoder queue max %llu\n",
                    i, double(r1.decoded - r0[i].decoded) / secs, pfps, (unsigned long long)(r1.superseded - r0[i].superseded),
                    (unsigned long long)(r1.drops - r0[i].drops), (unsigned long long)rm.decodeQueueMax.v.load());
    }
    if (mixed) {
        const auto m = mixed->eng.metrics();
        auto u = [](double ns) { return ns / 1e3; };
        std::printf("AUDIOMIX %d speakers | capture p99 %.1f max %.1f us | playback p99 %.1f max %.1f us | DSP p99 %.1f us |"
                    "playback lock wait p99 %.1f max %.1f us | net lock wait p99 %.1f max %.1f us | overruns playback %llu capture %llu |"
                    "overflow %llu | jb drain PLC %llu%s",
                    o.audio, u(double(m.capture.p99)), u(double(m.capture.max)), u(double(m.playback.p99)), u(double(m.playback.max)),
                    u(double(m.dspFrame.p99)), u(double(m.playLockWait.p99)), u(double(m.playLockWait.max)),
                    u(double(m.netLockWait.p99)), u(double(m.netLockWait.max)), (unsigned long long)m.playback.over,
                    (unsigned long long)m.capture.over, (unsigned long long)m.captureOverflow,
                    (unsigned long long)m.jbUnderrunPlc, "\n");
        std::printf("METRIK video_audiomix tag=%s mod=%d cap_p99=%.1f play_p99=%.1f play_max=%.1f dsp_p99=%.1f playlock_p99=%.1f "
                    "playlock_max=%.1f netlock_p99=%.1f netlock_max=%.1f play_over=%llu cap_over=%llu overflow=%llu underrun=%llu%s",
                    o.tag.empty() ? "-" : o.tag.c_str(), o.perfmon, u(double(m.capture.p99)), u(double(m.playback.p99)),
                    u(double(m.playback.max)), u(double(m.dspFrame.p99)), u(double(m.playLockWait.p99)),
                    u(double(m.playLockWait.max)), u(double(m.netLockWait.p99)), u(double(m.netLockWait.max)),
                    (unsigned long long)m.playback.over, (unsigned long long)m.capture.over,
                    (unsigned long long)m.captureOverflow, (unsigned long long)m.jbUnderrunPlc, "\n");
    }
    if (o.perfmon > 0) {
        perfTimer.stop();
        probe.end();
        const auto pr = probe.result();
        const auto rw = probeRxWait.summary(), rh = probeRxHold.summary();
        std::printf("PERFMON  mode %s | ticks %llu | cost mean %.1f p99 %.1f max %.1f us | allocations/tick %.2f (max %llu) |"
                    "probe rxM_ wait p99 %.1f max %.1f us, hold p99 %.1f max %.1f us | GPU subscribed %llu valid %s%s",
                    o.perfmon == 2 ? "on" : "off", (unsigned long long)pr.ticks, pr.costMeanUs, pr.costP99Us, pr.costMaxUs,
                    pr.allocTicks ? double(pr.allocTotal) / double(pr.allocTicks) : 0.0, (unsigned long long)pr.allocMax,
                    double(rw.p99) / 1e3, double(rw.max) / 1e3, double(rh.p99) / 1e3, double(rh.max) / 1e3,
                    (unsigned long long)pr.gpuSubscribersSeen, pr.anyGpuValid ? "evet" : "no", "\n");
    }
    if (o.perfmon > 0) {
        const auto ac = aStepCost.summary();
        const auto& cn = astate.counters();
        const auto fq = sender.quality();
        std::printf("ADAPTIVE mode=%d | decisions: down %llu up %llu failed %llu insufficient %llu | last level %d phase %d | quality changes %d |"
                    "step ort %.3f p99 %.3f us | son hedef %d kbps %d fps (tavan %d/%d)%s",
                    o.adaptive, (unsigned long long)cn.levelDowns, (unsigned long long)cn.levelUps, (unsigned long long)cn.failed,
                    (unsigned long long)cn.insufficient, astate.level(), int(astate.phase()), qChanges, ac.mean / 1000.0,
                    double(ac.p99) / 1000.0, fq.kbps, fq.fps, fq.ceilKbps, fq.ceilFps, "\n");
        std::printf("METRIK video_adaptive tag=%s mod=%d downs=%llu ups=%llu failed=%llu insufficient=%llu level=%d qchanges=%d "
                    "step_mean_us=%.3f step_p99_us=%.3f final_kbps=%d final_fps=%d%s",
                    o.tag.empty() ? "-" : o.tag.c_str(), o.adaptive, (unsigned long long)cn.levelDowns, (unsigned long long)cn.levelUps,
                    (unsigned long long)cn.failed, (unsigned long long)cn.insufficient, astate.level(), qChanges, ac.mean / 1000.0,
                    double(ac.p99) / 1000.0, fq.kbps, fq.fps, "\n");
    }
    {
        const auto nw = net->netRxWaitNs.summary();
        std::printf("RXMUTEX  network thread rxM_ wait n=%llu p99 %.2f max %.2f us%s", (unsigned long long)nw.count,
                    double(nw.p99) / 1e3, double(nw.max) / 1e3, "\n");
        std::printf("METRIK video_perfmon tag=%s mod=%d rx_bekleme_p99=%.2f rx_bekleme_max=%.2f kodlama_p99=%.2f cozme_p99=%.2f "
                    "c2s_p99=%.2f fps_kod=%.1f fps_sunum=%.1f posta_atilan=%llu rx_dusen=%llu cpu_hat=%.1f ozel_mb=%.0f%s",
                    o.tag.empty() ? "-" : o.tag.c_str(), o.perfmon, double(nw.p99) / 1e3, double(nw.max) / 1e3, sEnc.p99 / 1e3,
                    rDec.p99 / 1e3, sC2S.p99 / 1e3, encFps, worstPresentFps,
                    (unsigned long long)(sm.mailboxDropped.v - s0.mailbox), (unsigned long long)rxDropsTotal, pipeCpu,
                    p1.privateBytes / 1048576.0, "\n");
    }
    const auto names = adapterNames();
    {
        // highest / lowest bitrate in short (250 ms) and 1 s windows, ratio to target
        auto windowKbps = [&](size_t step, double& mx, double& mn) {
            mx = 0;
            mn = 1e18;
            for (size_t i = 0; i + step < rcSamples.size(); ++i) {
                const double dt = double(rcSamples[i + step].first - rcSamples[i].first) / 1e6;
                const double k = double(rcSamples[i + step].second - rcSamples[i].second) * 8 / 1000 / dt;
                mx = std::max(mx, k);
                mn = std::min(mn, k);
            }
            if (mn > 1e17) mn = 0;
        };
        double mx250 = 0, mn250 = 0, mx1 = 0, mn1 = 0;
        windowKbps(1, mx250, mn250);
        windowKbps(4, mx1, mn1);
        const double tgt = double(o.kbps);
        std::printf("BITRATE  target %d kbps | mean %.0f (x%.3f) | 1 s window highest %.0f (x%.3f) lowest %.0f |"
                    "250 ms window highest %.0f (x%.3f)\n", o.kbps, encKbps, encKbps / tgt, mx1, mx1 / tgt, mn1, mx250,
                    mx250 / tgt);
        std::printf("METRIK video_rc tag=%s hedef=%d ort_oran=%.3f p1s_max_oran=%.3f p1s_min_oran=%.3f p250_max_oran=%.3f\n",
                    o.tag.empty() ? "-" : o.tag.c_str(), o.kbps, encKbps / tgt, mx1 / tgt, mn1 / tgt, mx250 / tgt);
    }
    if (o.joins > 0) {
        const Summary js = joinFirstUs.summary();
        std::printf("JOIN     %zu/%d viewers first frame (join->presentation) %s\n", size_t(js.count), o.joins, fmtSum(js).c_str());
        std::printf("METRIK video_join tag=%s katilim=%d ilk_kare_n=%llu ilk_kare_p50=%.1f ilk_kare_p95=%.1f ilk_kare_max=%.1f "
                    "ertelenen_anahtar=%llu\n", o.tag.empty() ? "-" : o.tag.c_str(), o.joins, (unsigned long long)js.count,
                    js.p50 / 1e3, js.p95 / 1e3, js.max / 1e3, (unsigned long long)(sm.keyDeferred.v.load()));
    }
    std::printf("PROCESS  CPU %.1f%% (one core=%%100; %d logical cores) = pipeline %.1f%% + content window %.1f%%\n",
                procCpu, cores, pipeCpu, contentCpu);
    const double frames = double(std::max<uint64_t>(1, encoded));
    std::printf("         memory: private %.0f MB, working set %.0f MB | page faults/frame %.1f | new/frame (in binary) %.2f\n",
                p1.privateBytes / 1048576.0, p1.workingSet / 1048576.0, double(p1.pageFaults - p0.pageFaults) / frames,
                double(p1.news - p0.news) / frames);
    std::printf("GPU (PDH, mean of %d samples; process / system %%)  VRAM process max: dedicated %.0f MB, shared %.0f MB\n", gpu.n(),
                gpu.dedMaxMB(), gpu.shrMaxMB());
    std::string gpuKv;
    for (auto& [k, v] : gpu.sys()) {
        const auto bar = k.find('|');
        const std::string luid = k.substr(0, bar), type = k.substr(bar + 1);
        const double sys = v / std::max(1, gpu.n());
        const auto pit = gpu.proc().find(k);
        const double pr = pit == gpu.proc().end() ? 0 : pit->second / std::max(1, gpu.n());
        if (sys < 0.05 && pr < 0.05) continue;
        auto nit = names.find(luid);
        std::string an = nit == names.end() ? luid : nit->second;
        std::printf("  %-28s %-14s process %5.1f  system %5.1f\n", an.c_str(), type.c_str(), pr, sys);
        std::string shortName = an.find("NVIDIA") != std::string::npos ? "nv" : an.find("AMD") != std::string::npos ? "amd" : "gpu";
        std::string t2 = type;
        for (auto& ch : t2) if (ch == ' ') ch = '_';
        char b[96];
        std::snprintf(b, sizeof(b), " gpu_%s_%s=%.1f", shortName.c_str(), t2.c_str(), pr);
        gpuKv += b;
    }
    std::printf("METRIK video_gpu tag=%s gpu_yol=%d gpu_kare=%llu gpu_bekleme_p50=%.2f gpu_bekleme_p99=%.2f okuma_mbs=%.1f "
                "yazma_mbs=%.1f\n",
                o.tag.empty() ? "-" : o.tag.c_str(), st.gpuPath ? 1 : 0, (unsigned long long)gpuFr, sGpu.p50 / 1e3,
                sGpu.p99 / 1e3, rb / 1048576.0 / secs, up / 1048576.0 / secs);
    char line[2048];
    std::snprintf(line, sizeof(line),
                  "METRIK video_bench tag=%s h=%d fps_hedef=%d kbps_hedef=%d icerik=%s izleyici=%d genislik=%d yukseklik=%d "
                  "fps_kod=%.1f fps_sunum=%.1f yakalama_p50=%.2f yakalama_p99=%.2f map_p50=%.2f map_p99=%.2f "
                  "convert_p50=%.2f convert_p99=%.2f kodlama_p50=%.2f kodlama_p99=%.2f c2s_p50=%.2f c2s_p95=%.2f c2s_p99=%.2f c2s_max=%.2f "
                  "aralik_p50=%.2f aralik_p99=%.2f cozme_p50=%.2f cozme_p99=%.2f aktarim_p50=%.2f aktarim_p99=%.2f "
                  "qvf_p50=%.2f qvf_p99=%.2f s2p_p50=%.2f s2p_p99=%.2f posta_atilan=%llu anahtar=%llu pacer_tasma=%llu "
                  "pacer_max=%llu ertelenen_anahtar=%llu rx_dusen=%llu rx_kuyruk_dolu=%llu rx_zaman_asimi=%llu ag_tasma=%llu "
                  "kbps=%.0f ag_kbps=%.0f "
                  "cpu_hat=%.1f cpu_icerik=%.1f ozel_mb=%.0f sayfa_hatasi_kare=%.1f new_kare=%.2f vram_mb=%.0f%s\n",
                  o.tag.empty() ? "-" : o.tag.c_str(), o.height, o.fps, o.kbps, o.content.c_str(), int(rxp.size()),
                  sender.outputWidth(), sender.outputHeight(), encFps, worstPresentFps, sCap.p50 / 1e3, sCap.p99 / 1e3,
                  sMap.p50 / 1e3, sMap.p99 / 1e3, sConv.p50 / 1e3, sConv.p99 / 1e3, sEnc.p50 / 1e3, sEnc.p99 / 1e3,
                  sC2S.p50 / 1e3, sC2S.p95 / 1e3, sC2S.p99 / 1e3, sC2S.max / 1e3, sInt.p50 / 1e3, sInt.p99 / 1e3,
                  rDec.p50 / 1e3, rDec.p99 / 1e3, rTr.p50 / 1e3, rTr.p99 / 1e3, rPc.p50 / 1e3, rPc.p99 / 1e3,
                  rS2P.p50 / 1e3, rS2P.p99 / 1e3, (unsigned long long)(sm.mailboxDropped.v - s0.mailbox),
                  (unsigned long long)(sm.keyframes.v - s0.keys), (unsigned long long)sm.pacerOverflow.v.load(),
                  (unsigned long long)sm.pacerQueueMax.v.load(), (unsigned long long)sm.keyDeferred.v.load(),
                  (unsigned long long)rxDropsTotal, (unsigned long long)rxQueueFull, (unsigned long long)rxTimeout,
                  (unsigned long long)net->overflow(), encKbps, netKbps,
                  pipeCpu, contentCpu, p1.privateBytes / 1048576.0, double(p1.pageFaults - p0.pageFaults) / frames,
                  double(p1.news - p0.news) / frames, gpu.dedMaxMB(), gpuKv.c_str());
    std::fputs(line, stdout);
    if (!o.json.empty()) {
        if (FILE* f = std::fopen(o.json.c_str(), "ab")) {
            std::fputs(line, f);
            std::fclose(f);
        }
    }
    std::fflush(stdout);

    if (!o.dump.empty() && lastFrame.isValid()) {
        // Format: "SONADUMP <format> <W> <H> <interval>\n" + packed planes (Y, then UV or U, V)
        QVideoFrame vf = lastFrame;
        if (vf.map(QVideoFrame::ReadOnly)) {
            const auto pf = vf.pixelFormat();
            const int w = vf.width(), h = vf.height();
            const bool nv12 = pf == QVideoFrameFormat::Format_NV12;
            if (FILE* f = std::fopen(o.dump.c_str(), "wb")) {
                std::fprintf(f, "SONADUMP %s %d %d %s\n", nv12 ? "nv12" : "yuv420p", w, h,
                             vf.surfaceFormat().colorRange() == QVideoFrameFormat::ColorRange_Full ? "full" : "video");
                for (int y = 0; y < h; ++y) std::fwrite(vf.bits(0) + size_t(y) * vf.bytesPerLine(0), 1, size_t(w), f);
                if (nv12) {
                    for (int y = 0; y < h / 2; ++y) std::fwrite(vf.bits(1) + size_t(y) * vf.bytesPerLine(1), 1, size_t(w), f);
                } else {
                    for (int p = 1; p <= 2; ++p)
                        for (int y = 0; y < h / 2; ++y)
                            std::fwrite(vf.bits(p) + size_t(y) * vf.bytesPerLine(p), 1, size_t(w / 2), f);
                }
                std::fclose(f);
                std::printf("dump: %s (%dx%d %s)\n", o.dump.c_str(), w, h, nv12 ? "nv12" : "yuv420p");
            }
            vf.unmap();
        }
    }
    lastFrame = QVideoFrame();

    if (mixed) mixed->stop();
    sender.stop();
    net.reset();
    content.stop();
    return 0;
}

}  // namespace

// ---------------------------------------------------------------- durability: restart / viewer / resolution
// Each cycle: new receivers (viewer change) + new stream (alternating resolution and encoder), bitrate change and
// keyframe request while running, then stop and destroy. Memory/handle growth is measured after the first warm-up cycles.

// ---------------------------------------------------------------- crash diagnosis: stack trace (DbgHelp, needs PDB)
#include <dbghelp.h>
#include <d3d11.h>
#include <dxgidebug.h>
static LONG WINAPI benchCrashFilter(EXCEPTION_POINTERS* ep) {
    HANDLE proc = GetCurrentProcess();
    HANDLE th = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    std::fprintf(stdout, "\nCRASH: code 0x%08lX address %p thread %lu\n", ep->ExceptionRecord->ExceptionCode,
                 ep->ExceptionRecord->ExceptionAddress, GetCurrentThreadId());
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        std::fprintf(stdout, "  access: %s 0x%llx\n", ep->ExceptionRecord->ExceptionInformation[0] ? "yazma" : "okuma",
                     (unsigned long long)ep->ExceptionRecord->ExceptionInformation[1]);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = ctx.Rip;
    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp;
    sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp;
    sf.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 40; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, th, &sf, &ctx, nullptr, SymFunctionTableAccess64,
                         SymGetModuleBase64, nullptr) || sf.AddrPC.Offset == 0)
            break;
        alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 512];
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 511;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD ldisp = 0;
        char mod[MAX_PATH] = "?";
        const DWORD64 base = SymGetModuleBase64(proc, sf.AddrPC.Offset);
        if (base) GetModuleFileNameA(HMODULE(base), mod, MAX_PATH);
        const char* modName = std::strrchr(mod, char(92)) ? std::strrchr(mod, char(92)) + 1 : mod;   // 92 = backslash
        const bool hasSym = SymFromAddr(proc, sf.AddrPC.Offset, &disp, sym);
        const bool hasLine = SymGetLineFromAddr64(proc, sf.AddrPC.Offset, &ldisp, &line);
        std::fprintf(stdout, "  #%02d %s!%s+0x%llx", i, modName, hasSym ? sym->Name : "?", (unsigned long long)disp);
        if (hasLine) std::fprintf(stdout, "  (%s:%lu)", line.FileName, line.LineNumber);
        std::fprintf(stdout, "\n");
    }
    std::fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}

// Process heaps: allocated (live allocations) and committed bytes. Difference = free space held by the allocator.
void heapTotals(uint64_t& allocated, uint64_t& committed) {
    allocated = committed = 0;
    HANDLE heaps[256];
    const DWORD n = GetProcessHeaps(256, heaps);
    for (DWORD i = 0; i < n && i < 256; ++i) {
        HEAP_SUMMARY hs{};
        hs.cb = sizeof(hs);
        if (HeapSummary(heaps[i], 0, &hs)) {
            allocated += hs.cbAllocated;
            committed += hs.cbCommitted;
        }
    }
}

// With TELSIZ_D3D_DEBUG=1 a DXGI/D3D11 live object report (debug layer messages counted).
void reportLiveD3D() {
    using GetDbg = HRESULT(WINAPI*)(REFIID, void**);
    HMODULE m = LoadLibraryW(L"dxgidebug.dll");
    auto fn = m ? reinterpret_cast<GetDbg>(reinterpret_cast<void*>(GetProcAddress(m, "DXGIGetDebugInterface"))) : nullptr;
    IDXGIDebug* dbg = nullptr;
    IDXGIInfoQueue* q = nullptr;
    if (!fn || FAILED(fn(__uuidof(IDXGIDebug), reinterpret_cast<void**>(&dbg))) ||
        FAILED(fn(__uuidof(IDXGIInfoQueue), reinterpret_cast<void**>(&q)))) {
        std::printf("D3D live object report: dxgidebug.dll not found\n");
        return;
    }
    auto report = [&] {
        q->ClearStoredMessages(DXGI_DEBUG_ALL);
        dbg->ReportLiveObjects(DXGI_DEBUG_ALL, DXGI_DEBUG_RLO_FLAGS(DXGI_DEBUG_RLO_SUMMARY | DXGI_DEBUG_RLO_IGNORE_INTERNAL));
        return q->GetNumStoredMessages(DXGI_DEBUG_ALL);
    };
    {
        // Control: a live debug device must appear in the report (is the layer really active?)
        ID3D11Device* cdev = nullptr;
        const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_DEBUG, nullptr, 0,
                                             D3D11_SDK_VERSION, &cdev, nullptr, nullptr);
        const UINT64 nc = SUCCEEDED(hr) ? report() : 0;
        std::printf("D3D check (1 live debug device): %s, %llu messages\n", SUCCEEDED(hr) ? "appeared" : "DID NOT APPEAR",
                    (unsigned long long)nc);
        if (cdev) cdev->Release();
    }
    const UINT64 n = report();
    std::printf("D3D live object report (after the streams closed): %llu messages\n", (unsigned long long)n);
    for (UINT64 i = 0; i < n && i < 12; ++i) {
        SIZE_T len = 0;
        q->GetMessage(DXGI_DEBUG_ALL, i, nullptr, &len);
        std::vector<char> buf(len);
        auto* msg = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(buf.data());
        if (SUCCEEDED(q->GetMessage(DXGI_DEBUG_ALL, i, msg, &len)))
            std::printf("  %.*s\n", int(msg->DescriptionByteLength), msg->pDescription);
    }
    q->Release();
    dbg->Release();
}

int runChurn(QGuiApplication& app, int cycles, double secsPerCycle, const std::string& encList) {
    GpuCounters gpuMem;
    gpuMem.open();
    std::vector<std::string> encs;
    for (size_t a = 0; a <= encList.size();) {
        const size_t b = encList.find(',', a);
        const std::string e = encList.substr(a, b == std::string::npos ? std::string::npos : b - a);
        if (!e.empty()) encs.push_back(e);
        if (b == std::string::npos) break;
        a = b + 1;
    }
    if (encs.empty()) encs.push_back("nvenc");
    const int heights[] = {720, 1080, 1440, 1080};
    const char* contents[] = {"scroll", "motion", "scroll", "static"};
    uint64_t priv0 = 0, ws0 = 0;
    DWORD h0 = 0, gdi0 = 0;
    int failures = 0, liveLeaks = 0;
    std::printf("cycle  encoder  load   content  views  shown(min)  dropped  priv MB  working MB  heap alloc/commit MB  VRAM MB"
                "handles  GDI  live send/enc/encframe/cap/recv/dec/presframe\n");
    for (int c = 0; c < cycles; ++c) {
        const int viewers = 1 + c % 3;
        const int h = heights[c % 4];
        const std::string enc = encs[size_t(c) % encs.size()];
        CaptureSource src;
        src.id = "synthetic:0:1920x1080:" + std::string(contents[c % 4]) + ":60";
        if (h > 1080) src.id = "synthetic:0:2560x1440:" + std::string(contents[c % 4]) + ":60";
        src.name = "sentetik";
        src.width = h > 1080 ? 2560 : 1920;
        src.height = h > 1080 ? 1440 : 1080;

        std::vector<std::unique_ptr<StreamReceiver>> rx;
        std::vector<StreamReceiver*> rxp;
        std::vector<std::unique_ptr<QVideoSink>> sinks;
        for (int i = 0; i < viewers; ++i) {
            rx.push_back(std::make_unique<StreamReceiver>(uint32_t(100 + i)));
            sinks.push_back(std::make_unique<QVideoSink>());
            rx.back()->setVideoSink(sinks.back().get());
            rx.back()->setRttMs(2);
            rxp.push_back(rx.back().get());
        }
        auto net = std::make_unique<LoopbackNet>(rxp);
        auto sender = std::make_unique<StreamSender>();
        // context object: when destroyed, queued keyframeNeeded calls are removed too (none reach a destroyed sender)
        auto ctx = std::make_unique<QObject>();
        for (auto* r : rxp)
            QObject::connect(r, &StreamReceiver::keyframeNeeded, ctx.get(), [s = sender.get()](quint32) { s->requestKeyframe(); });
        StreamSender::Config cfg;
        cfg.source = src;
        cfg.targetHeight = h;
        cfg.fps = 60;
        cfg.bitrateKbps = h >= 1440 ? 12000 : 6000;
        cfg.encoder = enc;
        cfg.gpuEncode = qEnvironmentVariableIntValue("TELSIZ_GPU_ENCODE") == 1;
        cfg.drawCursor = false;
        std::string err;
        LoopbackNet* netp = net.get();
        if (!sender->start(cfg, 7, [netp](const uint8_t* d, size_t n) { netp->send(d, n); },
                           [](const std::string& e) { std::printf("ERROR: %s\n", e.c_str()); }, &err)) {
            std::printf("cycle %d: could not start the stream (%s): %s\n", c, enc.c_str(), err.c_str());
            ++failures;
            ctx.reset();
            continue;
        }
        QEventLoop loop;
        QTimer::singleShot(int(secsPerCycle * 400), &loop, [&] {
            sender->setBitrate(cfg.bitrateKbps / 2);   // bitrate change while running (encoder reopen path)
            sender->requestKeyframe();
        });
        QTimer::singleShot(int(secsPerCycle * 700), &loop, [&] {
            // a viewer leaves and is destroyed while running (last viewer)
            if (rxp.size() > 1) {
                net->removeLastReceiver();
                rxp.pop_back();
                rx.pop_back();
            }
        });
        QTimer::singleShot(int(secsPerCycle * 1000), &loop, &QEventLoop::quit);
        loop.exec();
        sender->stop();
        net.reset();
        ctx.reset();
        uint64_t minPresented = UINT64_MAX, drops = 0;
        for (auto* r : rxp) {
            minPresented = std::min<uint64_t>(minPresented, r->metrics().framesPresented.v.load());
            drops += r->metrics().dropTimeout.v.load() + r->metrics().dropGap.v.load() +
                     r->metrics().dropQueueFull.v.load() + r->metrics().dropJumpToKey.v.load();
        }
        sender.reset();
        rx.clear();
        sinks.clear();
        QCoreApplication::processEvents();
        const ProcSample p = procSample();
        const DWORD hc = [] { DWORD n = 0; GetProcessHandleCount(GetCurrentProcess(), &n); return n; }();
        const DWORD gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        uint64_t hAlloc = 0, hCommit = 0;
        heapTotals(hAlloc, hCommit);
        gpuMem.reset();
        gpuMem.sample();
        const auto& lv = videometrics::live();
        char liveBuf[96];
        std::snprintf(liveBuf, sizeof(liveBuf), "%lld/%lld/%lld/%lld/%lld/%lld/%lld", (long long)lv.senders.load(),
                      (long long)lv.encoders.load(), (long long)lv.encoderFrames.load(), (long long)lv.captureDevices.load(),
                      (long long)lv.receivers.load(), (long long)lv.decoders.load(), (long long)lv.presentFrames.load());
        // static content produces a single frame + resends; for others at least 1 s of frames expected
        const uint64_t minExpect = std::string(contents[c % 4]) == "static" ? 1 : uint64_t(secsPerCycle * 60 * 0.5);
        if (minPresented < minExpect) ++failures;
        std::printf("%5d  %-9s  %4dp  %-6s  %3d  %12llu  %5llu  %7.1f  %10.1f  %8.1f/%8.1f  %7.1f  %7lu  %3lu  %s%s\n", c,
                    enc.c_str(), h, contents[c % 4], viewers, (unsigned long long)minPresented, (unsigned long long)drops,
                    p.privateBytes / 1048576.0, p.workingSet / 1048576.0, hAlloc / 1048576.0, hCommit / 1048576.0,
                    gpuMem.dedMaxMB(), (unsigned long)hc, (unsigned long)gdi, liveBuf,
                    minPresented < minExpect ? "  << SUNUM YOK" : "");
        const bool leaked = platform::mediaActivityCount() != 0 || lv.senders.load() || lv.encoders.load() || lv.encoderFrames.load() ||
                            lv.captureDevices.load() || lv.receivers.load() || lv.decoders.load() || lv.presentFrames.load();
        if (leaked) ++liveLeaks;
        std::fflush(stdout);
        if (c == 3) {   // first 4 cycles are warm-up (encoder/decoder DLLs, driver caches)
            priv0 = p.privateBytes;
            ws0 = p.workingSet;
            h0 = hc;
            gdi0 = gdi;
        }
    }
    const ProcSample p = procSample();
    DWORD hc = 0;
    GetProcessHandleCount(GetCurrentProcess(), &hc);
    const DWORD gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const double dPriv = (double(p.privateBytes) - double(priv0)) / 1048576.0;
    const double dWs = (double(p.workingSet) - double(ws0)) / 1048576.0;
    std::printf("METRIK video_churn dongu=%d basarisiz=%d canli_nesne_kalan_dongu=%d ozel_artis_mb=%.1f calisma_artis_mb=%.1f"
                "tutamac_artis=%ld gdi_artis=%ld\n",
                cycles, failures, liveLeaks, dPriv, dWs, long(hc) - long(h0), long(gdi) - long(gdi0));
    if (qEnvironmentVariableIntValue("TELSIZ_D3D_DEBUG") == 1) reportLiveD3D();
    return failures == 0 && liveLeaks == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    SetUnhandledExceptionFilter(benchCrashFilter);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QGuiApplication app(argc, argv);
    platform::initialize();
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "list") {
        int i = 0;
        for (auto& s : enumerateCaptureSources())
            if (s.kind == CaptureSource::Kind::Monitor)
                std::printf("monitor %d: %s  %s  %dx%d @(%d,%d)%s\n", i++, s.id.c_str(), s.name.c_str(), s.width,
                            s.height, s.x, s.y, s.primary ? " birincil" : "");
        for (auto& e : StreamSender::availableEncoders()) std::printf("encoder: %s\n", e.c_str());
        return 0;
    }
    if (mode == "sleep") {
        // Timer resolution diagnosis: real duration of sleep_for(200 µs / 1 ms); [2] = seconds (change over time)
        // [3] = "media": measure under active media (platform::beginMediaActivity); else idle (P-01 lifecycle)
        const int secs = argc > 2 ? std::atoi(argv[2]) : 0;
        const bool media = argc > 3 && std::string(argv[3]) == "media";
        if (media) platform::beginMediaActivity();
        std::printf("etkin medya: %s\n", media ? "evet" : "no (idle)");
        for (int t = 0; t < secs; ++t) {
            uint64_t tot = 0, n = 0;
            const uint64_t end = platform::monotonicUs() + 1'000'000;
            while (platform::monotonicUs() < end) {
                const uint64_t t0 = platform::monotonicUs();
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                tot += platform::monotonicUs() - t0;
                ++n;
            }
            std::printf("t=%2d s: sleep_for(200 us) ort %.0f us\n", t, double(tot) / double(n));
            std::fflush(stdout);
        }
        for (int us : {200, 1000}) {
            uint64_t tot = 0, mx = 0;
            for (int i = 0; i < 50; ++i) {
                const uint64_t t0 = platform::monotonicUs();
                std::this_thread::sleep_for(std::chrono::microseconds(us));
                const uint64_t d = platform::monotonicUs() - t0;
                tot += d;
                mx = std::max(mx, d);
            }
            std::printf("sleep_for(%d us): ort %.0f us, max %llu us\n", us, tot / 50.0, (unsigned long long)mx);
        }
        if (media) platform::endMediaActivity();
        return 0;
    }
    if (mode == "churn") {
        // bench_video churn [cycles=20] [cycle_s=3] [encoders=nvenc,x264]
        return runChurn(app, argc > 2 ? std::atoi(argv[2]) : 20, argc > 3 ? std::atof(argv[3]) : 3.0,
                        argc > 4 ? argv[4] : "nvenc,x264");
    }
    if (mode != "run") {
        std::puts("usage: bench_video list | sleep [s] | churn [cycles] [s] [encoders] | run [--src synthetic|screen] [--adapter 0] [--sw 3840] [--sh 2160] [--mon N] [--h 1080] [--fps 60] [--kbps 8000] [--secs 10] [--warm 3]\n"
                  "          [--cfps 120] [--content static|scroll|motion] [--enc auto|nvenc|amf|qsv|x264] [--viewers 1] [--cursor 0|1]\n"
                  "          [--tag ad] [--json yol]");
        return 1;
    }
    Options o;
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string k = argv[i], v = argv[i + 1];
        if (k == "--mon") o.mon = std::atoi(v.c_str());
        else if (k == "--h") o.height = std::atoi(v.c_str());
        else if (k == "--fps") o.fps = std::atoi(v.c_str());
        else if (k == "--cfps") o.cfps = std::atoi(v.c_str());
        else if (k == "--src") o.src = v;
        else if (k == "--adapter") o.adapter = std::atoi(v.c_str());
        else if (k == "--sw") o.srcW = std::atoi(v.c_str());
        else if (k == "--sh") o.srcH = std::atoi(v.c_str());
        else if (k == "--kbps") o.kbps = std::atoi(v.c_str());
        else if (k == "--secs") o.secs = std::atof(v.c_str());
        else if (k == "--warm") o.warm = std::atof(v.c_str());
        else if (k == "--content") o.content = v;
        else if (k == "--enc") o.enc = v;
        else if (k == "--viewers") o.viewers = std::atoi(v.c_str());
        else if (k == "--cursor") o.cursor = v == "1";
        else if (k == "--tag") o.tag = v;
        else if (k == "--perfmon") o.perfmon = v == "open" ? 2 : (v == "closed" ? 1 : 0);
        else if (k == "--audio") o.audio = std::atoi(v.c_str());
        else if (k == "--perfperiod") o.perfPeriod = std::atoi(v.c_str());
        else if (k == "--adaptive") o.adaptive = v == "active" ? 2 : (v == "shadow" ? 1 : 0);
        else if (k == "--hidden") o.hidden = v == "throttle" ? 2 : (v == "pause" ? 1 : 0);
        else if (k == "--json") o.json = v;
        else if (k == "--dump") o.dump = v;
        else if (k == "--keystorm") o.keystormMs = std::atoi(v.c_str());
        else if (k == "--loss-at") o.lossAt = std::atof(v.c_str());
        else if (k == "--join") o.joins = std::atoi(v.c_str());
    }
    return runBench(app, o);
}
