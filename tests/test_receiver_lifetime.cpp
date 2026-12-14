// R1 copy-free presentation (AvFrameVideoBuffer) source lifetime test.
// Real H.264 (libx264) -> packetizer -> StreamReceiver (hardware and software decoder) -> QVideoSink.
// Scenarios:
//   hold    : all received frames are held; after resolution change (pool reset) + receiver destruction + memory churn
//             the bytes of every frame are compared with the checksum taken when it was received (early
//             release / buffer reuse).
//   render  : a separate "render" thread keeps mapping and reading the latest frames (like the Qt render thread);
//             meanwhile the stream goes on, resolution changes and the receiver is destroyed (data race / UAF).
//   window  : holds the latest 3 frames like Qt, drops the older; the checksum must be unchanged when dropping
//             (a pool buffer must not be reused while still held).
//   teardown: the receiver is destroyed with queued frames and pending flushToSink calls; the sink is destroyed before
//             the receiver (window closing); the event loop is drained afterwards.
// The ASan variant (test_receiver_lifetime_asan, MSVC /fsanitize=address) instruments StreamReceiver too.
// Use: test_receiver_lifetime [hw|sw|all=all]
#include <QCoreApplication>
#include <QGuiApplication>
#include <QVideoFrame>
#include <QVideoSink>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "Protocol.h"
#include "platform/Platform.h"
#include "video/Packetizer.h"
#include "video/StreamReceiver.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/opt.h>
}

namespace {

int g_fail = 0;
void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "DONE" : "FAIL", what);
    if (!ok) ++g_fail;
}

// Checksum by reading the frame (FNV-1a, visible bytes). 0 if it cannot be mapped.
uint64_t frameSum(const QVideoFrame& in) {
    QVideoFrame f = in;
    if (!f.map(QVideoFrame::MapMode::ReadOnly)) return 0;
    uint64_t h = 1469598103934665603ull;
    const int planes = f.planeCount();
    for (int p = 0; p < planes; ++p) {
        const int rows = p == 0 ? f.height() : (f.height() + 1) / 2;
        const int bpl = f.bytesPerLine(p);
        const int rowBytes = f.pixelFormat() == QVideoFrameFormat::Format_NV12 || p == 0 ? f.width() : (f.width() + 1) / 2;
        const uint8_t* b = f.bits(p);
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < rowBytes; ++x) {
                h ^= b[size_t(y) * size_t(bpl) + size_t(x)];
                h *= 1099511628211ull;
            }
        (void)bpl;
    }
    f.unmap();
    return h ? h : 1;
}

// Produces a real H.264 sequence: each element is the UDP packets of one frame (header included)
struct Encoded {
    std::vector<std::vector<std::vector<uint8_t>>> frames;
};
Encoded encodeSeq(int W, int H, int n, int startId, int seed) {
    Encoded out;
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) return out;
    AVCodecContext* enc = avcodec_alloc_context3(codec);
    enc->width = W;
    enc->height = H;
    enc->time_base = {1, 30};
    enc->framerate = {30, 1};
    enc->pix_fmt = AV_PIX_FMT_YUV420P;
    enc->bit_rate = 1'500'000;
    enc->gop_size = 30;
    enc->max_b_frames = 0;
    av_opt_set(enc->priv_data, "preset", "ultrafast", 0);
    av_opt_set(enc->priv_data, "tune", "zerolatency", 0);
    if (avcodec_open2(enc, codec, nullptr) < 0) {
        avcodec_free_context(&enc);
        return out;
    }
    AVFrame* f = av_frame_alloc();
    f->format = AV_PIX_FMT_YUV420P;
    f->width = W;
    f->height = H;
    av_frame_get_buffer(f, 0);
    AVPacket* pkt = av_packet_alloc();
    for (int i = 0; i < n; ++i) {
        av_frame_make_writable(f);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) f->data[0][y * f->linesize[0] + x] = uint8_t((x * 2 + y + i * 7 + seed) & 0xFF);
        for (int y = 0; y < H / 2; ++y)
            for (int x = 0; x < W / 2; ++x) {
                f->data[1][y * f->linesize[1] + x] = uint8_t(128 + ((x + i * 3) & 63));
                f->data[2][y * f->linesize[2] + x] = uint8_t(128 - ((y + i) & 63));
            }
        f->pts = i;
        f->pict_type = i == 0 ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
        avcodec_send_frame(enc, f);
        while (avcodec_receive_packet(enc, pkt) == 0) {
            std::vector<std::vector<uint8_t>> pk;
            const bool key = pkt->flags & AV_PKT_FLAG_KEY;
            packetizeFrame(pkt->data, size_t(pkt->size), key, uint32_t(startId + i), uint32_t(platform::monotonicUs() / 1000),
                           7, 0, [&](const uint8_t* p, size_t sz) { pk.emplace_back(p, p + sz); });
            out.frames.push_back(std::move(pk));
            av_packet_unref(pkt);
        }
    }
    av_packet_free(&pkt);
    av_frame_free(&f);
    avcodec_free_context(&enc);
    return out;
}

void feed(StreamReceiver& rx, const Encoded& e, int frameGapMs) {
    for (const auto& fr : e.frames) {
        for (const auto& p : fr) rx.onPacket(p.data() + proto::kUdpHeaderSize, p.size() - proto::kUdpHeaderSize);
        rx.tick();
        if (frameGapMs) std::this_thread::sleep_for(std::chrono::milliseconds(frameGapMs));
    }
}

void pump(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// Provoke reuse of freed memory (so the buffer gets overwritten in a run without ASan)
void churnHeap() {
    std::vector<std::unique_ptr<uint8_t[]>> v;
    for (int i = 0; i < 64; ++i) {
        v.emplace_back(new uint8_t[size_t(640) * 360 * 3 / 2 + 4096]);
        std::memset(v.back().get(), 0xA5 ^ i, size_t(640) * 360 * 3 / 2 + 4096);
    }
}

struct Held {
    QVideoFrame f;
    uint64_t sum;
};

void scenarioHold(const Encoded& a, const Encoded& b) {
    std::printf("[hold]\n");
    auto sink = std::make_unique<QVideoSink>();
    std::vector<Held> held;
    QObject::connect(sink.get(), &QVideoSink::videoFrameChanged, sink.get(),
                     [&](const QVideoFrame& f) { held.push_back({f, frameSum(f)}); });
    {
        auto rx = std::make_unique<StreamReceiver>(7);
        rx->setVideoSink(sink.get());
        // the network thread feeds, the main thread processes events (the sink gets the latest frame, intermediates may be skipped)
        std::thread na([&] { feed(*rx, a, 15); });
        pump(int(a.frames.size()) * 15 + 200);
        na.join();
        pump(100);
        const size_t afterA = held.size();
        std::thread nb([&] { feed(*rx, b, 15); });   // resolution change: the pool is rebuilt
        pump(int(b.frames.size()) * 15 + 200);
        nb.join();
        pump(100);
        std::printf("  received frames: %zu (%dx%d) + %zu (%dx%d)\n", afterA, held.empty() ? 0 : held.front().f.width(),
                    held.empty() ? 0 : held.front().f.height(), held.size() - afterA,
                    held.empty() ? 0 : held.back().f.width(), held.empty() ? 0 : held.back().f.height());
        check(afterA >= 10 && held.size() - afterA >= 10, "frames presented at both resolutions");
        rx.reset();   // decoder and pool close; frames still held
    }
    churnHeap();
    pump(50);
    int bad = 0, zero = 0;
    for (auto& h : held) {
        const uint64_t s = frameSum(h.f);
        if (s == 0) ++zero;
        else if (s != h.sum) ++bad;
    }
    std::printf("  %zu frames verified after destruction: changed %d, unmatched %d\n", held.size(), bad, zero);
    check(bad == 0 && zero == 0, "held frames not corrupted after receiver/decoder/pool destruction");
    held.clear();   // last references: the pool is freed now
    sink.reset();
}

void scenarioRender(const Encoded& a, const Encoded& b) {
    std::printf("[render]\n");
    auto sink = std::make_unique<QVideoSink>();
    std::mutex m;
    std::condition_variable cv;
    std::deque<Held> slot;   // render'a giden son kareler (en fazla 3)
    std::atomic<bool> run{true};
    std::atomic<int> reads{0}, bad{0};
    QObject::connect(sink.get(), &QVideoSink::videoFrameChanged, sink.get(), [&](const QVideoFrame& f) {
        Held h{f, frameSum(f)};
        std::lock_guard lk(m);
        slot.push_back(std::move(h));
        while (slot.size() > 3) slot.pop_front();
        cv.notify_one();
    });
    std::thread render([&] {
        while (run.load()) {
            std::deque<Held> local;
            {
                std::unique_lock lk(m);
                cv.wait_for(lk, std::chrono::milliseconds(5));
                local = slot;   // QVideoFrame copies: the reference count rises
            }
            for (auto& h : local) {
                if (frameSum(h.f) != h.sum) bad.fetch_add(1);
                reads.fetch_add(1);
            }
        }
    });
    auto rx = std::make_unique<StreamReceiver>(7);
    rx->setVideoSink(sink.get());
    std::thread net([&] {
        feed(*rx, a, 5);
        feed(*rx, b, 5);
    });
    pump(a.frames.size() * 5 + 100);
    net.join();
    pump(100);
    // With ASan + cold start (freshly linked binary) the render thread may stay slow (34 reads seen):
    // wait for the threshold number of reads before destroying (at most 5 s); threshold and corruption check unchanged
    for (int w = 0; w < 50 && reads.load() <= 50; ++w) pump(100);
    rx.reset();   // the receiver is destroyed while the render thread reads frames
    pump(150);
    run = false;
    cv.notify_all();
    render.join();
    std::printf("  render reads %d, inconsistent %d\n", reads.load(), bad.load());
    check(reads.load() > 50 && bad.load() == 0, "frame content did not change during concurrent reads");
    slot.clear();
    sink.reset();
}

void scenarioWindow(const Encoded& a) {
    std::printf("[window]\n");
    auto sink = std::make_unique<QVideoSink>();
    std::deque<Held> win;
    int released = 0, bad = 0;
    QObject::connect(sink.get(), &QVideoSink::videoFrameChanged, sink.get(), [&](const QVideoFrame& f) {
        win.push_back({f, frameSum(f)});
        while (win.size() > 3) {
            if (frameSum(win.front().f) != win.front().sum) ++bad;
            ++released;
            win.pop_front();
        }
    });
    // NEW frame numbers every round (16.3 H1): the receiver drops the same/older number than already delivered as "late/repeat"
    // (StreamReceiver::onPacket); feeding the same sequence again meant rounds 2 and 3 never counted.
    std::vector<Encoded> reps;
    reps.push_back(a);
    for (int rep = 1; rep < 3; ++rep) reps.push_back(encodeSeq(640, 360, int(a.frames.size()), 1 + rep * 1000, rep * 7));
    auto rx = std::make_unique<StreamReceiver>(7);
    rx->setVideoSink(sink.get());
    // Frames fed before decoder setup finishes are dropped (the product asks for a keyframe; in the test nobody answers). Under
    // ASan D3D11VA setup took longer than the 45 frame round at 8 ms spacing and dropped the whole round (16.3 H1 root cause):
    // like the probe in main, first wait until the decoder is ready (at most 5 s).
    for (int i = 0; i < 250 && rx->stats()["decoder"].toString().isEmpty(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    int delivered = 0;
    QObject::connect(sink.get(), &QVideoSink::videoFrameChanged, sink.get(), [&](const QVideoFrame&) { ++delivered; });
    for (int rep = 0; rep < 3; ++rep) {   // pool buffers cycle many times
        const int before = delivered;
        const auto c0 = rx->counters();
        std::thread net([&] { feed(*rx, reps[size_t(rep)], 8); });
        pump(int(reps[size_t(rep)].frames.size()) * 8 + 50);
        net.join();
        pump(50);
        const auto c1 = rx->counters();
        std::printf("  round %d: presented %d, decoded %llu, lost %llu, keyframe requests %llu\n", rep, delivered - before,
                    (unsigned long long)(c1.framesDecoded - c0.framesDecoded), (unsigned long long)(c1.framesLost - c0.framesLost),
                    (unsigned long long)(c1.keyRequests - c0.keyRequests));
    }
    rx.reset();
    for (auto& h : win)
        if (frameSum(h.f) != h.sum) ++bad;
    std::printf("  %d frames released, %d changed while held\n", released, bad);
    check(released > 15 && bad == 0,   // pool ~4-5 buffers: >15 releases = every buffer cycled several times
          "a pool buffer was not reused while held");
    win.clear();
    sink.reset();
}

void scenarioTeardown(const Encoded& a) {
    std::printf("[teardown]\n");
    int ok = 0;
    for (int i = 0; i < 20; ++i) {
        auto sink = std::make_unique<QVideoSink>();
        auto rx = std::make_unique<StreamReceiver>(7);
        rx->setVideoSink(sink.get());
        feed(*rx, a, 0);   // queue full, while frames are being decoded
        if (i % 3 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(15));   // pending flushToSink calls pile up
        if (i % 2 == 0) sink.reset();   // window closed: the sink goes before the receiver
        rx.reset();                     // destroy without running the event loop
        QCoreApplication::processEvents();
        sink.reset();
        ++ok;
    }
    pump(50);
    check(ok == 20, "20 destructions (pending frames, sink first) completed without a crash");
}

// 17.6: 80 cycle combined receiver lifecycle (watch/leave, fast stream switching, resolution change, broadcaster drop
// mid GOP, recovery with a keyframe after packet loss, mixed destroy order of several receivers).
// Meters: RSS, threads, handles (Windows), received/dropped frames, recovery time. SYNTHETIC (libx264, no real GPU).
#ifdef _WIN32
int handleCount() { DWORD n = 0; GetProcessHandleCount(GetCurrentProcess(), &n); return int(n); }
int threadCount() {
    int n = 0;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (h == INVALID_HANDLE_VALUE) return -1;
    THREADENTRY32 te{sizeof te};
    for (BOOL ok = Thread32First(h, &te); ok; ok = Thread32Next(h, &te)) if (te.th32OwnerProcessID == GetCurrentProcessId()) ++n;
    CloseHandle(h);
    return n;
}
double workingSetMiB() { PROCESS_MEMORY_COUNTERS pmc{}; GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc); return double(pmc.WorkingSetSize) / 1048576.0; }
#else
int handleCount() { return -1; }
int threadCount() { return -1; }
double workingSetMiB() { return 0; }
#endif

void scenarioLoop(const Encoded& a, const Encoded& b, bool swDecode) {
    const int kCycles = qEnvironmentVariableIntValue("TELSIZ_LOOP_CYCLES") > 0 ? qEnvironmentVariableIntValue("TELSIZ_LOOP_CYCLES") : 80;
    std::atomic<int> frames{0};
    auto mk = [&](std::unique_ptr<QVideoSink>& sink, std::unique_ptr<StreamReceiver>& rx, uint32_t id) {
        sink = std::make_unique<QVideoSink>();
        QObject::connect(sink.get(), &QVideoSink::videoFrameChanged, [&frames](const QVideoFrame&) { ++frames; });
        rx = std::make_unique<StreamReceiver>(id);
        rx->setVideoSink(sink.get());
    };
    // warm-up (first decoder/pool setup must not enter the measurement)
    for (int w = 0; w < 5; ++w) {
        std::unique_ptr<QVideoSink> sink; std::unique_ptr<StreamReceiver> rx;
        mk(sink, rx, 7); feed(*rx, a, 0); pump(20); rx.reset(); sink.reset(); pump(10);
    }
    const int thr0 = threadCount(), h0 = handleCount();
    const double rss0 = workingSetMiB();
    double rssMid = 0;
    int thrMid = 0;
    int got = 0, expectedMin = 0;
    double recoverMsMax = 0;
    for (int i = 0; i < kCycles; ++i) {
        std::unique_ptr<QVideoSink> sink; std::unique_ptr<StreamReceiver> rx;
        mk(sink, rx, 7);
        const int f0 = frames.load();
        switch (i % 5) {
        case 0: feed(*rx, a, 0); pump(120); expectedMin += 1; break;               // watch, leave
        case 1: feed(*rx, a, 0); feed(*rx, b, 0); pump(120); expectedMin += 2; break;   // resolution change
        case 2: {                                                                   // broadcaster dropped mid GOP
            Encoded half; half.frames.assign(a.frames.begin(), a.frames.begin() + a.frames.size() / 2);
            feed(*rx, half, 0);
            break;
        }
        case 3: {                                                                   // loss: one P frame never arrives -> recovery
            Encoded gap = a;
            gap.frames.erase(gap.frames.begin() + 10);
            feed(*rx, gap, 4);                                                      // realistic frame interval (accelerated)
            const auto t0 = std::chrono::steady_clock::now();
            const int before = frames.load();
            feed(*rx, b, 4);                                                        // stream with a new keyframe
            for (int w = 0; w < 200 && frames.load() == before; ++w) { pump(5); }
            const double rm = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            recoverMsMax = std::max(recoverMsMax, rm);
            expectedMin += 1;
            break;
        }
        default: {                                                                  // fast stream switching: 3 receivers, mixed destroy
            std::unique_ptr<QVideoSink> s2, s3; std::unique_ptr<StreamReceiver> r2, r3;
            mk(s2, r2, 8); mk(s3, r3, 9);
            feed(*rx, a, 0); feed(*r2, b, 0); feed(*r3, a, 0);
            if (i % 2) { r2.reset(); rx.reset(); r3.reset(); s3.reset(); s2.reset(); }
            else { rx.reset(); sink.reset(); r3.reset(); r2.reset(); s2.reset(); s3.reset(); }
            break;
        }
        }
        pump(5);
        got += frames.load() - f0;
        rx.reset();
        sink.reset();
        QCoreApplication::processEvents();
        if (i == kCycles / 2) { rssMid = workingSetMiB(); thrMid = threadCount(); }
    }
    pump(500);   // let GPU decoder threads close
    const int thr1 = threadCount(), h1 = handleCount();
    const double rss1 = workingSetMiB();
    std::printf("  %d cycles: received frames %d; threads %d -> %d (mid %d); handles %d -> %d; RSS %.1f -> %.1f -> %.1f MiB; recovery at most %.0f ms\n",
                kCycles, got, thr0, thr1, thrMid, h0, h1, rss0, rssMid, rss1, recoverMsMax);
    // software decoder is deterministic: at least one frame per cycle. GPU decoder is asynchronous and drops frames on fast destroy: only > 0
    check(swDecode ? got >= expectedMin : got > 0, swDecode ? "at least the expected number of frames presented in the cycles" : "frames presented with the GPU decoder");
    // With the GPU decoder a CONSTANT +2 driver threads was seen (same final value at 80 and 240 cycles: does not
    // grow with cycle count). Leak criterion: at most +3 over start. Cycle count raised with TELSIZ_LOOP_CYCLES to check growth.
    check(thr0 < 0 || thr1 <= thr0 + 3, "no thread leak (at most +3 over the start)");
    check(h0 < 0 || h1 <= h0 + 8, "no handle leak");
    check(rss1 - rssMid < 40.0, "no continuous memory growth in the second half (<40 MiB)");
    check(recoverMsMax < 2000, "recovery with a new stream after loss < 2 s");
}

} // namespace

int main(int argc, char** argv) {
    // Unbuffered output: so the last step stays in the log when CTest kills the process on timeout (16.3 H1 diagnosis)
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    platform::initialize();
    const std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "asancontrol") {
        // Negative control (manual): the FFmpeg pool buffer is read after release. The ASan variant
        // must report heap-use-after-free; if it does not, ASan does not see this kind of memory.
        AVBufferPool* pool = av_buffer_pool_init(4096, av_buffer_alloc);
        AVBufferRef* r = av_buffer_pool_get(pool);
        volatile uint8_t* p = r->data;
        av_buffer_unref(&r);
        av_buffer_pool_uninit(&pool);   // last reference gone: buffer free
        std::printf("okunan: %d\n", int(p[10]));
        return 0;
    }
    const Encoded a = encodeSeq(640, 360, 45, 1, 0);
    const Encoded b = encodeSeq(320, 180, 45, 46, 5);
    if (a.frames.empty() || b.frames.empty()) {
        std::puts("no libx264");
        return 2;
    }
    for (const char* dec : {"hw", "sw"}) {
        if (mode != "all" && mode != dec) continue;
        if (std::strcmp(dec, "sw") == 0) qputenv("TELSIZ_VIDEO_SWDECODE", "1");
        else qunsetenv("TELSIZ_VIDEO_SWDECODE");
        {
            StreamReceiver probe(1);
            for (int i = 0; i < 100 && probe.stats()["decoder"].toString().isEmpty(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            std::printf("=== decoder: %s\n", probe.stats()["decoder"].toString().toUtf8().constData());
        }
        scenarioHold(a, b);
        scenarioRender(a, b);
        scenarioWindow(a);
        scenarioTeardown(a);
    }
    // 17.6 cycle scenario last: must not affect the state of the earlier (existing) scenarios
    for (const char* dec : {"hw", "sw"}) {
        if (mode != "all" && mode != "loop") continue;
        const bool sw = std::strcmp(dec, "sw") == 0;
        if (sw) qputenv("TELSIZ_VIDEO_SWDECODE", "1"); else qunsetenv("TELSIZ_VIDEO_SWDECODE");
        std::printf("=== cycle scenario: %s\n", dec);
        scenarioLoop(a, b, sw);
    }
    platform::shutdown();
    std::printf(g_fail ? "RESULT: %d ERRORS\n" : "RESULT: ALL LIFETIME TESTS PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
