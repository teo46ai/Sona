// Self-Healing H5 + REAL StreamSender -> StreamReceiver path (synthetic source, x264, SOFTWARE decoder; no screen/GPU/microphone).
// Proofs: if the decoder does not progress while receiving data (stallDecodeForTesting) the policy proposes Rewatch; recreating the receiver
// is verified by a REAL increase in decoded frames; 0 actions for a healthy receiver and for a healthy receiver without data (sender stopped).
#include <QCoreApplication>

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

using namespace healing;

static uint64_t nowNs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Sender -> (instead of the network thread) to the receiver under one lock; tick on a separate thread (like the production network thread)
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

static StreamReceiver* makeRx(StreamSender& tx) {
    auto* r = new StreamReceiver(7, nullptr);
    QObject::connect(r, &StreamReceiver::keyframeNeeded, r, [&tx](quint32) { tx.requestKeyframe(); }, Qt::QueuedConnection);
    return r;
}

static RxIn rxIn(const StreamReceiver& r) {
    const auto c = r.counters();
    const auto& m = r.metrics();
    RxIn x;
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
    qputenv("TELSIZ_VIDEO_SWDECODE", "1");   // deterministic: software decoder, no GPU
    QCoreApplication app(argc, argv);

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
    pipe.rx = makeRx(tx);
    if (!tx.start(cfg, 7, [&pipe](const uint8_t* d, size_t n) { pipe.feed(d, n); }, [](const std::string&) {}, &err)) {
        std::printf("could not start the stream: %s\n", err.c_str());
        return 2;
    }
    tx.requestKeyframe();

    State st;
    uint64_t seq = 1;
    int acts = 0, tickN = 0;
    auto step = [&](Mode mode) {
        Input in;
        in.nowNs = nowNs();
        in.mode = mode;
        in.gen = 1;
        in.perfSeq = (++tickN % 2 == 0) ? ++seq : seq;
        std::lock_guard lk(pipe.m);
        if (pipe.rx) { in.rx[0] = rxIn(*pipe.rx); in.nRx = 1; }
        const StepResult r = st.step(in);
        if (r.act.kind == ActKind::Rewatch) {
            ++acts;
            // equivalent of AppController::dropWatch + watchStream: drop the old receiver, create a new one, ask for an IDR
            StreamReceiver* old = pipe.rx;
            pipe.rx = makeRx(tx);
            delete old;
            tx.requestKeyframe();
        }
    };
    auto pump = [&](int seconds, Mode mode, bool (*until)(const State&) = nullptr) {
        for (int i = 0; i < seconds; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1000)) {
                app.processEvents(QEventLoop::AllEvents, 50);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            step(mode);
            if (until && until(st)) break;
        }
    };

    // 1) healthy receiver: frames are decoded, 0 actions
    pump(10, Mode::Active);
    {
        std::lock_guard lk(pipe.m);
        CHECK(pipe.rx->counters().framesDecoded > 20, "the healthy receiver decodes no frames (%llu)", (unsigned long long)pipe.rx->counters().framesDecoded);
    }
    CHECK(acts == 0 && st.counters().suspected == 0, "intervention/suspicion on a healthy receiver");

    // 2) decoder stuck (data arrives, no frames come out, IDR requested) → Rewatch + success with real progress
    {
        std::lock_guard lk(pipe.m);
        pipe.rx->stallDecodeForTesting(true);
    }
    pump(40, Mode::Active, [](const State& s) { return s.counters().success >= 1; });
    CHECK(acts == 1, "Rewatch count %d", acts);
    CHECK(st.counters().successBy[size_t(Fault::DecoderStuck)] == 1 && st.counters().failed == 0, "success %llu failed %llu",
          (unsigned long long)st.counters().successBy[size_t(Fault::DecoderStuck)], (unsigned long long)st.counters().failed);
    {
        std::lock_guard lk(pipe.m);
        CHECK(pipe.rx->counters().framesDecoded > 0, "the new receiver decodes no frames");
    }

    // 3) sender stopped: no data → healthy decoder, 0 actions (only no new suspicion/action)
    tx.stop();
    const uint64_t acted0 = st.counters().acted;
    pump(20, Mode::Active);
    CHECK(st.counters().acted == acted0, "intervention on a healthy decoder without data");

    // 4) Shadow: new stream, if the decoder sticks record only, no action
    {
        std::lock_guard lk(pipe.m);
        delete pipe.rx;
        pipe.rx = makeRx(tx);
        pipe.rx->stallDecodeForTesting(true);
    }
    State st2;
    st = st2;
    acts = 0;
    if (!tx.start(cfg, 7, [&pipe](const uint8_t* d, size_t n) { pipe.feed(d, n); }, [](const std::string&) {}, &err)) return 2;
    tx.requestKeyframe();
    pump(25, Mode::Shadow);
    CHECK(acts == 0, "Rewatch applied in Shadow mode");
    CHECK(st.counters().wouldAct >= 1, "no Shadow record");

    tx.stop();
    {
        std::lock_guard lk(pipe.m);
        delete pipe.rx;
        pipe.rx = nullptr;
    }
    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL SELF-HEALING VIDEO INTEGRATION TESTS PASSED\n");
    return 0;
}
