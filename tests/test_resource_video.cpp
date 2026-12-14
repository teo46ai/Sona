// Resource management E1/E2 + REAL StreamSender -> StreamReceiver path (synthetic source, x264; HARDWARE decoder if possible).
// Proofs (invisible stream): presentation stops but DECODING CONTINUES (frame counter advances); 0 keyframe requests / decode errors;
// 0 Self-Healing H5 false alarms; with hardware decoding GPU->CPU transfer thins (skip counter rises, transfer count bounded);
// on becoming visible the first frame comes fast; while the sender is stopped (static content) the held last frame is presented when visible.
// No screen/microphone/GPU driver settings; offscreen.
#include <QGuiApplication>
#include <QVideoSink>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "Protocol.h"
#include "healing/RecoveryPolicy.h"
#include "video/StreamReceiver.h"
#include "video/StreamSender.h"

static int g_fail = 0;
#define CHECK(c, ...)                                                       \
    do {                                                                    \
        if (!(c)) {                                                         \
            std::printf("FAILED %s:%d  %s", __FILE__, __LINE__, #c);  \
            std::printf(__VA_ARGS__);                                       \
            std::printf("\n");                                              \
            ++g_fail;                                                       \
        }                                                                   \
    } while (0)

using Clock = std::chrono::steady_clock;

static uint64_t nowNs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());
}

struct Pipe {
    std::mutex m;
    StreamReceiver* rx = nullptr;
    std::atomic<bool> run{true};
    std::thread ticker;
    Pipe() {
        ticker = std::thread([this] {
            while (run.load()) {
                {
                    std::lock_guard lk(m);
                    if (rx) rx->tick();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
    }
    ~Pipe() { run = false; ticker.join(); }
    void feed(const uint8_t* d, size_t n) {
        std::lock_guard lk(m);
        if (rx && n > proto::kUdpHeaderSize) rx->onPacket(d + proto::kUdpHeaderSize, n - proto::kUdpHeaderSize);
    }
};

static void pumpMs(int ms) {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    while (Clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

struct Snap {
    uint64_t decoded, presented, keyReq, decErr, skipped, xfers;
};
static Snap snapOf(const StreamReceiver& r) {
    const auto c = r.counters();
    const auto& m = r.metrics();
    uint64_t xf = 0;
    const auto hs = videometrics::snap(m.transferUs);
    for (auto b : hs.c) xf += b;
    return {c.framesDecoded, m.framesPresented.get(), c.keyRequests, m.decodeErrors.get(), m.transfersSkipped.get(), xf};
}

static healing::RxIn rxIn(const StreamReceiver& r) {
    const auto c = r.counters();
    const auto& m = r.metrics();
    healing::RxIn x;
    x.used = x.valid = true;
    x.key = 7;
    x.id = r.serial();
    x.bytes = c.bytesRx;
    x.complete = m.framesComplete.get();
    x.decoded = c.framesDecoded;
    x.keyReq = c.keyRequests;
    x.decodeErr = m.decodeErrors.get();
    x.waitKey = m.discardWaitKey.get();
    return x;
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    Pipe pipe;
    StreamSender tx;
    StreamSender::Config cfg;
    cfg.source = CaptureSource{};
    cfg.source.id = "synthetic:0:1280x720:motion:30";
    cfg.source.name = "sentetik";
    cfg.source.width = 1280;
    cfg.source.height = 720;
    cfg.targetHeight = 720;
    cfg.fps = 30;
    cfg.bitrateKbps = 4000;
    cfg.encoder = "x264";
    cfg.gpuEncode = false;
    std::string err;

    auto sink = std::make_unique<QVideoSink>();
    auto* rx = new StreamReceiver(7, nullptr);
    rx->setVideoSink(sink.get());
    QObject::connect(rx, &StreamReceiver::keyframeNeeded, rx, [&tx](quint32) { tx.requestKeyframe(); }, Qt::QueuedConnection);
    pipe.rx = rx;
    if (!tx.start(cfg, 7, [&pipe](const uint8_t* d, size_t n) { pipe.feed(d, n); }, [](const std::string&) {}, &err)) {
        std::printf("could not start the stream: %s\n", err.c_str());
        return 2;
    }
    tx.requestKeyframe();

    // 1) normal work (resource management never called): frames presented, no transfer skipped
    pumpMs(4000);
    const Snap s1 = snapOf(*rx);
    const bool hw = rx->counters().hwDecode == 1;
    std::printf("decoder: %s\n", hw ? "DONANIM" : "YAZILIM");
    CHECK(s1.decoded > 40 && s1.presented > 30, "normal: decoded %llu presented %llu", (unsigned long long)s1.decoded, (unsigned long long)s1.presented);
    CHECK(s1.skipped == 0, "transfers skipped without a request %llu", (unsigned long long)s1.skipped);

    // 2) invisible stream, 12 s, with Self-Healing Active: decoding continues, presentation stops, no false alarm
    healing::State st;
    uint64_t seq = 1;
    int tickN = 0, acts = 0;
    auto healStep = [&] {
        healing::Input in;
        in.nowNs = nowNs();
        in.mode = healing::Mode::Active;
        in.gen = 1;
        in.perfSeq = (++tickN % 2 == 0) ? ++seq : seq;
        std::lock_guard lk(pipe.m);
        in.rx[0] = rxIn(*rx);
        in.nRx = 1;
        in.streaming = true;
        in.txValid = true;
        const healing::StepResult r = st.step(in);
        if (r.act.kind == healing::ActKind::Rewatch) ++acts;
    };
    rx->setHiddenPaused(true, true);
    pumpMs(300);   // presentation waiting in the queue
    const Snap h0 = snapOf(*rx);
    for (int i = 0; i < 12; ++i) {
        pumpMs(1000);
        healStep();
    }
    const Snap h1 = snapOf(*rx);
    const uint64_t dDec = h1.decoded - h0.decoded, dPres = h1.presented - h0.presented, dKey = h1.keyReq - h0.keyReq;
    const uint64_t dErr = h1.decErr - h0.decErr, dSkip = h1.skipped - h0.skipped, dXfer = h1.xfers - h0.xfers;
    std::printf("hidden 12 s: decoded +%llu, presented +%llu, keyframe requests +%llu, errors +%llu, skipped transfers +%llu, transfers +%llu\n",
                (unsigned long long)dDec, (unsigned long long)dPres, (unsigned long long)dKey, (unsigned long long)dErr,
                (unsigned long long)dSkip, (unsigned long long)dXfer);
    CHECK(dDec > 200, "decoding must continue while hidden (30 fps x 12 s): +%llu", (unsigned long long)dDec);
    CHECK(dPres == 0, "presentation must stop while hidden: +%llu", (unsigned long long)dPres);
    CHECK(dKey == 0, "no keyframe request may occur while hidden: +%llu", (unsigned long long)dKey);
    CHECK(dErr == 0, "no decode error may occur while hidden (including pool exhaustion): +%llu", (unsigned long long)dErr);
    CHECK(acts == 0 && st.counters().suspected == 0, "Self-Healing H5 false alarm: actions %d suspicions %llu", acts,
          (unsigned long long)st.counters().suspected);
    if (hw) {
        CHECK(dSkip > 150, "transfers must be thinned with hardware decoding: skipped +%llu", (unsigned long long)dSkip);
        CHECK(dXfer <= 12 * 4 + 6, "transfers at most ~4/s: +%llu", (unsigned long long)dXfer);
    }

    // 3) on becoming visible: first current frame fast, no keyframe storm
    const Snap v0 = snapOf(*rx);
    const auto tv = Clock::now();
    rx->setHiddenPaused(false, false);
    double firstMs = -1;
    while (Clock::now() - tv < std::chrono::seconds(3)) {
        pumpMs(5);
        if (rx->metrics().framesPresented.get() > v0.presented) {
            firstMs = std::chrono::duration<double, std::milli>(Clock::now() - tv).count();
            break;
        }
    }
    std::printf("first presented frame after becoming visible: %.1f ms\n", firstMs);
    CHECK(firstMs >= 0 && firstMs < 500, "first frame delay %.1f ms", firstMs);
    pumpMs(2000);
    const Snap v1 = snapOf(*rx);
    CHECK(v1.keyReq - v0.keyReq == 0, "keyframe request after becoming visible: +%llu", (unsigned long long)(v1.keyReq - v0.keyReq));
    CHECK(v1.decErr - v0.decErr == 0, "decode error after becoming visible");
    CHECK(v1.presented - v0.presented > 30, "presentation must continue when visible: +%llu", (unsigned long long)(v1.presented - v0.presented));

    // 4) like static content: hide while the sender is stopped, last frames held; when visible the held frame is downloaded and presented
    rx->setHiddenPaused(true, true);
    pumpMs(600);
    tx.stop();   // no new frame; the last decoded frame(s) must be held
    pumpMs(800);
    const Snap d0 = snapOf(*rx);
    rx->setHiddenPaused(false, false);
    pumpMs(600);
    const Snap d1 = snapOf(*rx);
    std::printf("static: presented +%llu, transfers +%llu\n", (unsigned long long)(d1.presented - d0.presented),
                (unsigned long long)(d1.xfers - d0.xfers));
    CHECK(d1.presented > d0.presented, "presentation (held/last frame) must come when visible without new packets");
    if (hw) CHECK(d1.xfers > d0.xfers, "the held hardware frame must be downloaded and presented");

    tx.stop();
    {
        std::lock_guard lk(pipe.m);
        pipe.rx = nullptr;
    }
    delete rx;
    sink.reset();
    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL RESOURCE MANAGEMENT VIDEO INTEGRATION TESTS PASSED\n");
    return 0;
}
