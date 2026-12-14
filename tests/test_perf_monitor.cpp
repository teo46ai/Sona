// Performance Monitor core: unit tests without Qt (delta, reset, history limit, health, concurrency)
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

#include "perf/PerfCollector.h"
#include "perf/PerfHealth.h"
#include "perf/PerfSnapshot.h"
#include "perf/UiMeter.h"

using namespace perf;

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

static void testMVal() {
    MVal u;
    CHECK(u.s == MState::Unmeasured && !u.valid());
    MVal v = MVal::ok(5, 1000);
    CHECK(v.valid());
    CHECK(v.aged(1500, 1000).valid());
    CHECK(v.aged(5000, 1000).s == MState::Stale);                    // an old value must not look fresh
    CHECK(MVal::with(MState::Inactive).aged(1u << 30, 1).s == MState::Inactive);  // pasif bayat olmaz
    CHECK(MVal::with(MState::Unsupported).s != MState::Valid);
}

static void testDelta() {
    Delta64 d;
    auto r = d.step(100);
    CHECK(!r.primed && !r.ok());                 // first sample: warm-up
    r = d.step(150);
    CHECK(r.ok() && r.delta == 50);
    r = d.step(10);                              // reset
    CHECK(r.primed && r.reset && !r.ok() && r.delta == 10);
    r = d.step(30);
    CHECK(r.ok() && r.delta == 20);
    // uint64 limit: large values that do not go back
    Delta64 e;
    e.step(UINT64_MAX - 5);
    r = e.step(UINT64_MAX);
    CHECK(r.ok() && r.delta == 5);
    r = e.step(3);                               // overflow ≈ reset
    CHECK(r.reset);
    d.forget();
    CHECK(!d.step(7).primed);
}

static void testHistDelta() {
    audiometrics::Histogram h;
    HistDelta hd;
    auto r = hd.step(h);
    CHECK(!r.primed);
    for (int i = 0; i < 100; ++i) h.record(1000);
    h.record(100000);
    r = hd.step(h);
    CHECK(r.ok() && r.s.count == 101);
    CHECK(r.s.p50 >= 1000 && r.s.p50 < 1200);
    CHECK(r.s.max >= 100000 * 0.85);
    r = hd.step(h);                              // no new sample
    CHECK(r.ok() && r.s.count == 0);
    h.reset();                                   // source was reset
    r = hd.step(h);
    CHECK(r.primed && r.reset);
    h.record(500);
    r = hd.step(h);                              // healthy again after reset
    CHECK(r.ok() && r.s.count == 1);
}

static void testHistory() {
    PerfHistory<120, 2> hist;
    for (int i = 0; i < 10000; ++i) hist.push(uint64_t(i) * 2'000'000'000ull, {float(i), PerfHistory<120, 2>::kNaN});
    CHECK(hist.size() == 120);                   // bounded
    // 120 samples, 2 s interval → span 238 s (not 120): from real timestamps
    CHECK(std::fabs(hist.spanMs() - 238000.0) < 1.0);
    CHECK(hist.valueAt(119, 0) == 9999.0f && hist.valueAt(0, 0) == 9880.0f);
    CHECK(std::isnan(hist.valueAt(5, 1)));
    // slope: i value +1 every 2 s → 0.5/s
    CHECK(std::fabs(slopePerSec(hist, 0, 60'000'000'000ull) - 0.5) < 1e-6);
    CHECK(std::isnan(slopePerSec(hist, 1, 60'000'000'000ull)));  // all NaN → unmeasurable
    PerfHistory<8, 1> small;
    small.push(0, {1.f});
    CHECK(std::isnan(slopePerSec(small, 0, 1'000'000'000ull)));  // az nokta
}

static void feed(HealthTracker& t, Level l, int n) {
    for (int i = 0; i < n; ++i) t.push(l);
}

static void testHealth() {
    HealthTracker t;
    CHECK(t.state() == Health::Unmeasured);
    feed(t, Level::Unmeasured, 20);
    CHECK(t.state() == Health::Unmeasured);      // unmeasured is never Normal
    feed(t, Level::Inactive, 1);
    CHECK(t.state() == Health::Inactive);        // passive is never Normal

    HealthTracker a;
    feed(a, Level::Ok, 10);
    CHECK(a.state() == Health::Normal);
    a.push(Level::Bad);                          // single spike
    CHECK(a.state() == Health::Normal);
    feed(a, Level::Bad, 8);                      // sustained
    CHECK(a.state() == Health::Problem);
    feed(a, Level::Ok, 3);                       // not clean yet
    CHECK(a.state() == Health::Problem);
    feed(a, Level::Ok, 10);
    CHECK(a.state() == Health::Normal);          // drops after hysteresis

    HealthTracker b;                              // Busy
    feed(b, Level::Ok, 3);
    feed(b, Level::Busy, 7);
    CHECK(b.state() == Health::Busy);

    HealthTracker c;                              // not enough valid samples
    feed(c, Level::Ok, 4);
    CHECK(c.state() == Health::Unmeasured);

    // levelHigh / worst
    CHECK(levelHigh(MVal::with(MState::Unsupported), 1, 2) == Level::Unmeasured);
    CHECK(levelHigh(MVal::with(MState::Warmup), 1, 2) == Level::Unmeasured);
    CHECK(levelHigh(MVal::with(MState::Stale), 1, 2) == Level::Unmeasured);
    CHECK(levelHigh(MVal::with(MState::Inactive), 1, 2) == Level::Inactive);
    CHECK(levelHigh(MVal::ok(0, 1), 1, 2) == Level::Ok);
    CHECK(levelHigh(MVal::ok(1.5, 1), 1, 2) == Level::Busy);
    CHECK(levelHigh(MVal::ok(2, 1), 1, 2) == Level::Bad);
    Level l1[] = {Level::Unmeasured, Level::Ok, Level::Busy};
    CHECK(worst(l1, 3) == Level::Busy);
    Level l2[] = {Level::Unmeasured, Level::Inactive};
    CHECK(worst(l2, 2) == Level::Inactive);
    Level l3[] = {Level::Unmeasured, Level::Unmeasured};
    CHECK(worst(l3, 2) == Level::Unmeasured);
}

static void testSustained() {
    SustainedFlag f;
    for (int i = 0; i < 4; ++i) f.push(true, true, 100 + i);
    CHECK(!f.on());
    f.push(true, true, 200);
    CHECK(f.on() && f.sinceNs() == 200);
    for (int i = 0; i < 10; ++i) f.push(false, false, 300);  // unknown: does not change the state
    CHECK(f.on());
    for (int i = 0; i < 5; ++i) f.push(true, false, 400);
    CHECK(!f.on() && f.sinceNs() == 0);
    SustainedFlag g;                                          // intermittent condition → does not open
    for (int i = 0; i < 50; ++i) g.push(true, i % 2 == 0, 1);
    CHECK(!g.on());
}

// Reader runs HistDelta/Delta64 while writers write histogram/counters: counters monotonic, no crash/race (under TSan too)
static void testConcurrent() {
    audiometrics::Histogram h;
    std::atomic<uint64_t> cnt{0};
    std::atomic<bool> stop{false};
    std::thread w([&] {
        uint64_t v = 1;
        while (!stop.load(std::memory_order_relaxed)) {
            h.record(v % 5000);
            ++v;
            cnt.store(v, std::memory_order_relaxed);
        }
    });
    HistDelta hd;
    Delta64 dd;
    uint64_t total = 0;
    bool monotone = true;
    for (int i = 0; i < 2000; ++i) {
        auto r = hd.step(h);
        if (r.ok()) total += r.s.count;
        auto d = dd.step(cnt.load(std::memory_order_relaxed));
        if (d.primed && d.reset) monotone = false;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    stop = true;
    w.join();
    CHECK(monotone);
    CHECK(total > 0);
}


// ============================================================ PerfCollector
static constexpr uint64_t kSec = 1'000'000'000ull;

static PerfInputs baseInputs(uint64_t tSec) {
    PerfInputs in;
    in.nowNs = tSec * kSec;
    in.wallMs = int64_t(tSec) * 1000;
    in.core.procCpuPct = MVal::ok(3, in.nowNs);
    in.core.sysCpuPct = MVal::ok(10, in.nowNs);
    in.core.workingSetMB = MVal::ok(90, in.nowNs);
    in.core.privateMB = MVal::ok(60, in.nowNs);
    in.core.sysRamUsedPct = MVal::ok(40, in.nowNs);
    return in;
}

static void testCollectorInactive() {
    PerfCollector c;
    for (int i = 1; i <= 20; ++i) c.process(baseInputs(uint64_t(i)));
    const auto& s = c.latest();
    CHECK(s.net.rttMs.s == MState::Unmeasured || s.net.rttMs.s == MState::Inactive);
    CHECK(s.net.rttMs.s == MState::Inactive);            // no transport → passive (not 0)
    CHECK(s.audio.glitchPerS.s == MState::Inactive);
    CHECK(s.vtx.fpsActual.s == MState::Inactive);
    CHECK(s.ui.frameP95Ms.s == MState::Unmeasured);      // window not attached yet
    const auto& h = c.health();
    CHECK(h.domain[size_t(Domain::System)] == Health::Normal);   // really measured
    CHECK(h.domain[size_t(Domain::Network)] == Health::Unmeasured);  // connState unknown → NOT Normal
    CHECK(h.domain[size_t(Domain::Audio)] == Health::Inactive);
    CHECK(h.domain[size_t(Domain::Video)] == Health::Inactive);
    CHECK(h.domain[size_t(Domain::Ui)] == Health::Unmeasured);
    CHECK(h.active == 0);
}

static void testCollectorRates() {
    PerfCollector c;
    PerfInputs a = baseInputs(1);
    a.net.haveTransport = true;
    a.net.udpConfirmed = true;
    a.net.connState = 2;
    a.net.rttMs = 40;
    a.net.pingLossPct = 0;
    a.net.udpTx = 1'000'000;
    c.process(a);
    CHECK(c.latest().net.udpTxKbps.s == MState::Warmup);   // first sample
    PerfInputs b = baseInputs(3);                           // after 2 s (real interval)
    b.net = a.net;
    b.net.udpTx = 1'000'000 + 500'000;
    c.process(b);
    CHECK(c.latest().net.udpTxKbps.valid());
    CHECK(std::fabs(c.latest().net.udpTxKbps.v - 2000.0) < 1e-6);  // 500000 B * 8 / 1000 / 2 sn
    CHECK(c.latest().intervalNs == 2 * kSec);
    PerfInputs r = baseInputs(4);                           // counter went back
    r.net = b.net;
    r.net.udpTx = 10;
    c.process(r);
    CHECK(c.latest().net.udpTxKbps.s == MState::Warmup);   // no negative/made up rate
    PerfInputs n = baseInputs(5);
    n.net = r.net;
    n.net.udpTx = 10 + 125'000;
    c.process(n);
    CHECK(c.latest().net.udpTxKbps.valid() && std::fabs(c.latest().net.udpTxKbps.v - 1000.0) < 1e-6);
}

static void testCollectorHistAudio() {
    PerfCollector c;
    audiometrics::Histogram cap;
    for (int i = 0; i < 100; ++i) cap.record(1'000'000);   // 1 ms
    PerfInputs a = baseInputs(1);
    a.audio.haveEngine = a.audio.inVoice = true;
    a.audio.cap = HistDelta::Raw::take(cap);
    c.process(a);
    for (int i = 0; i < 100; ++i) cap.record(2'000'000);   // 2 ms in this interval
    PerfInputs b = baseInputs(2);
    b.audio = a.audio;
    b.audio.cap = HistDelta::Raw::take(cap);
    c.process(b);
    const auto& s = c.latest().audio;
    CHECK(s.capP95Us.valid());
    CHECK(s.capP95Us.v >= 1900 && s.capP95Us.v <= 2300);   // interval only: 1 ms samples do not mix in
    PerfInputs d = baseInputs(3);                          // no sample → unmeasured, not 0
    d.audio = b.audio;
    c.process(d);
    CHECK(c.latest().audio.capP95Us.s == MState::Unmeasured);
    PerfInputs e = baseInputs(4);                          // leaving the channel → passive
    e.audio.haveEngine = true;
    c.process(e);
    CHECK(c.latest().audio.capP95Us.s == MState::Inactive);
}

static void testCollectorHealthNet() {
    PerfCollector c;
    uint64_t t = 1;
    auto net = [&](double rtt) {
        PerfInputs in = baseInputs(t++);
        in.net.haveTransport = in.net.udpConfirmed = true;
        in.net.connState = 2;
        in.net.rttMs = rtt;
        in.net.pingLossPct = 0;
        return in;
    };
    for (int i = 0; i < 10; ++i) c.process(net(30));
    CHECK(c.health().domain[size_t(Domain::Network)] == Health::Normal);
    c.process(net(500));                                   // single spike
    CHECK(c.health().domain[size_t(Domain::Network)] == Health::Normal);
    for (int i = 0; i < 9; ++i) c.process(net(350));       // persistent
    CHECK(c.health().domain[size_t(Domain::Network)] == Health::Problem);
    const int nev = c.eventCount();
    CHECK(nev >= 1);
    // reconnecting state
    PerfInputs in = baseInputs(t++);
    in.net.connState = 3;
    for (int i = 0; i < 12; ++i) {
        in = baseInputs(t++);
        in.net.connState = 3;
        c.process(in);
    }
    CHECK(c.health().active & SigNetworkDown);
}

static void testCollectorRxStall() {
    PerfCollector c;
    int dummy1 = 0, dummy2 = 0;
    uint64_t t = 1;
    auto mk = [&](uint64_t bytes, uint64_t complete, uint64_t decoded, const void* p) {
        PerfInputs in = baseInputs(t++);
        in.rxCount = 1;
        in.rx[0].ptr = p;
        in.rx[0].key = 7;
        in.rx[0].bytesRx = bytes;
        in.rx[0].framesComplete = complete;
        in.rx[0].framesDecoded = decoded;
        in.rx[0].width = 1920;
        in.rx[0].height = 1080;
        return in;
    };
    // healthy flow
    for (int i = 0; i < 10; ++i) c.process(mk(uint64_t(i) * 100000, uint64_t(i) * 30, uint64_t(i) * 30, &dummy1));
    CHECK(c.latest().vrx[0].fps.valid() && std::fabs(c.latest().vrx[0].fps.v - 30.0) < 1e-6);
    CHECK(!(c.health().active & SigDecoderStalled));
    // idle desktop: no data → NOT a fault
    for (int i = 0; i < 12; ++i) c.process(mk(900000, 270, 270, &dummy1));
    CHECK(!(c.health().active & SigDecoderStalled));
    CHECK(c.latest().vrx[0].stalled.valid() && c.latest().vrx[0].stalled.v < 0.5);
    // data arrives but is not decoded
    for (int i = 0; i < 8; ++i) c.process(mk(900000 + uint64_t(i + 1) * 100000, 270 + uint64_t(i + 1) * 30, 270, &dummy1));
    CHECK(c.health().active & SigDecoderStalled);
    CHECK(c.health().domain[size_t(Domain::Video)] == Health::Problem);
    // NEW receiver with the same id: baseline reset (counters went back → no false rate)
    c.process(mk(5, 1, 1, &dummy2));
    CHECK(c.latest().vrx[0].fps.s == MState::Warmup);
    // stream removed: the slot is released; many add/removes stay bounded
    for (int k = 0; k < 1000; ++k) {
        PerfInputs in = baseInputs(t++);
        in.rxCount = 1;
        in.rx[0].ptr = reinterpret_cast<const void*>(uintptr_t(0x1000 + k));
        in.rx[0].key = uint32_t(k);
        c.process(in);
        PerfInputs none = baseInputs(t++);
        c.process(none);
    }
    CHECK(c.latest().vrxOverflow == 0);
}

static void testCollectorHistoryAndStale() {
    PerfCollector c;
    for (int i = 0; i < 500; ++i) c.process(baseInputs(uint64_t(1 + 2 * i)));   // 2 s interval
    CHECK(c.history().size() == 120);
    CHECK(std::fabs(c.history().spanMs() - 238000.0) < 1.0);                   // 120 samples ≠ 120 s
    // an old GPU value must not look fresh
    PerfInputs in = baseInputs(2000);
    in.gpu.procEng[kEng3D] = MVal::ok(50, 1 * kSec);   // measured 1999 s ago
    in.gpu.sysEng[kEng3D] = MVal::ok(50, 2000 * kSec);
    c.process(in);
    CHECK(c.latest().sys.gpuProc[kEng3D].s == MState::Stale);
    CHECK(c.latest().sys.gpuSys[kEng3D].valid());
    // no GPU subscription: stays Inactive
    in = baseInputs(2002);
    in.gpu.procEng[kEng3D] = MVal::with(MState::Inactive, 2002 * kSec);
    c.process(in);
    CHECK(c.latest().sys.gpuProc[kEng3D].s == MState::Inactive);
}

static void testCollectorUiHidden() {
    PerfCollector c;
    PerfInputs a = baseInputs(1);
    a.ui.haveWindow = true;
    a.ui.visible = false;
    a.ui.mainBusyMaxMs = 3;
    for (int i = 0; i < 12; ++i) {
        a.nowNs = uint64_t(1 + i) * kSec;
        c.process(a);
    }
    CHECK(c.latest().ui.frameP95Ms.s == MState::Inactive);   // hidden: no frame measurement, not 0
    CHECK(c.latest().ui.mainBusyMaxMs.valid());
    CHECK(c.health().domain[size_t(Domain::Ui)] == Health::Inactive);
}

// ---------------------------------------------------------------- iteration 8.1: interface health (idle ≠ freeze)
// Drives UiMeter with SYNTHETIC timestamps (same code as production), feeds PerfCollector.
namespace {
struct UiSim {
    PerfCollector c;
    UiMeter m;
    uint64_t t = 0;   // sn
    std::vector<Health> states;
    // One second of interface activity. frames: swap times (ms offset in the second); renderMs: sync->swap cost;
    // blockMs: the main thread is busy this long in this second (0 = none).
    void second(const std::vector<double>& swapOffsetsMs, double renderMs = 1.5, double blockMs = 0, bool visible = true) {
        const uint64_t base = t * kSec;
        if (blockMs > 0) {
            m.onAwake(base + 10'000'000ull);
            m.onAboutToBlock(base + 10'000'000ull + uint64_t(blockMs * 1e6));
        } else {
            m.onAwake(base + 10'000'000ull);
            m.onAboutToBlock(base + 12'000'000ull);   // 2 ms ordinary busy time
        }
        for (double off : swapOffsetsMs) {
            const uint64_t at = base + uint64_t(off * 1e6);
            m.onBeforeSync(at > uint64_t(renderMs * 1e6) ? at - uint64_t(renderMs * 1e6) : at);
            m.onFrameSwapped(at);
        }
        ++t;
        PerfInputs in = baseInputs(t);
        m.fill(in.ui, true, visible);
        c.process(in);
        states.push_back(c.health().domain[size_t(Domain::Ui)]);
    }
    Health ui() const { return c.health().domain[size_t(Domain::Ui)]; }
};
std::vector<double> fps60() {
    std::vector<double> v;
    for (int i = 0; i < 60; ++i) v.push_back(1000.0 * i / 60.0);
    return v;
}
}  // namespace

// A + real report: visible but idle interface. Real JSON: uiFrameP50 1,535 ms, uiFps ≈2, uiLongFrames ≈1/s,
// uiRenderP95 1,5 ms, uiBusyMax 2,8 ms → a pair of swaps per second (1,5 ms apart) + ~1 s gap. The old code saw p95 = 1048,575 ms
// and said "Sorunlu".
static void testUiIdleNoFalseProblem() {
    UiSim s;
    for (int i = 0; i < 60; ++i) s.second({0.0, 1.5});   // gap ≈ 998,5 ms: idle wait
    for (Health h : s.states) CHECK(h != Health::Problem && h != Health::Busy);
    CHECK(s.ui() == Health::Normal);
    const auto& u = s.c.latest().ui;
    CHECK(u.idle.valid() && u.idle.v > 0.5);                  // idle
    CHECK(u.idleGapsPerS.valid() && u.idleGapsPerS.v > 0.5);  // gaps counted (not a freeze)
    CHECK(u.frameP95Ms.valid() && u.frameP95Ms.v < 5);        // active interval is only the 1,5 ms pair: NOT ~1048 ms
    CHECK(u.renderP95Ms.valid() && u.renderP95Ms.v < 5);
    CHECK(u.mainBusyMaxMs.valid() && u.mainBusyMaxMs.v < 5);
    CHECK(!(s.c.health().active & SigUiLongBlocks));
    // fully silent (no swap): no frame measurement, no problem either
    UiSim q;
    for (int i = 0; i < 30; ++i) q.second({});
    CHECK(q.ui() == Health::Normal);
    CHECK(q.c.latest().ui.frameP95Ms.s == MState::Unmeasured);   // not 0
}

// C: smooth active animation (60 fps) stays Normal and counts as active
static void testUiActiveSmooth() {
    UiSim s;
    for (int i = 0; i < 30; ++i) s.second(fps60(), 4.0);
    CHECK(s.ui() == Health::Normal);
    const auto& u = s.c.latest().ui;
    CHECK(u.idle.valid() && u.idle.v < 0.5);
    CHECK(u.activeFps.valid() && u.activeFps.v > 50);
    CHECK(u.frameP95Ms.valid() && u.frameP95Ms.v < 25);
}

// D: artificial main thread blocks are seen as a real problem (idle too); render/frame delay is seen when active
static void testUiRealBlocksDetected() {
    UiSim a;   // 150 ms blocks, idle interface: busy
    for (int i = 0; i < 20; ++i) a.second({0.0, 1.5}, 1.5, 150);
    CHECK(a.ui() == Health::Busy);
    CHECK(a.c.health().active & SigUiLongBlocks);
    UiSim b;   // 300 ms bloklar: Sorunlu
    for (int i = 0; i < 20; ++i) b.second({0.0, 1.5}, 1.5, 300);
    CHECK(b.ui() == Health::Problem);
    CHECK(b.c.health().active & SigUiLongBlocks);
    // 8.2: active but low frequency drawing (8 Hz, every frame 5 ms) is NEVER Sorunlu because of the frame interval; tested separately below
    UiSim d;   // expensive render (80 ms sync->swap) is Sorunlu whether active or idle
    for (int i = 0; i < 20; ++i) d.second({500.0}, 80.0);
    CHECK(d.ui() == Health::Problem);
}

// E: when the problem goes, after the hysteresis time it returns to Normal; no stale faulty state sticks
static void testUiRecovery() {
    UiSim s;
    for (int i = 0; i < 15; ++i) s.second({0.0, 1.5}, 1.5, 300);
    CHECK(s.ui() == Health::Problem);
    int back = -1;
    for (int i = 1; i <= 20; ++i) {
        s.second({0.0, 1.5});   // problem over: idle interface
        if (s.ui() == Health::Normal && back < 0) back = i;
    }
    CHECK(back > 0);                              // recovered
    CHECK(back <= HealthTracker::kClean + 1);     // hysteresis: after at most kClean (+1) clean samples
    CHECK(back >= HealthTracker::kClean);         // and not at once (no momentary flapping)
}

// F: few samples, hidden window, no window / stale data give no wrong decision
static void testUiLowSampleAndUnmeasured() {
    UiSim s;
    for (int i = 0; i < 3; ++i) s.second({0.0, 1.5}, 1.5, 300);   // 3 samples: no decision (at least 5 valid samples)
    CHECK(s.ui() == Health::Unmeasured);
    // window never attached: unmeasurable, not Normal/Sorunlu
    PerfCollector c;
    for (int i = 1; i <= 15; ++i) c.process(baseInputs(uint64_t(i)));
    CHECK(c.health().domain[size_t(Domain::Ui)] == Health::Unmeasured);
    // hidden → Passive, frame values Inactive not 0
    UiSim h;
    for (int i = 0; i < 12; ++i) h.second(fps60(), 4.0, 0, false);
    CHECK(h.ui() == Health::Inactive);
    CHECK(h.c.latest().ui.idle.s == MState::Inactive);
    CHECK(h.c.latest().ui.frameP95Ms.s == MState::Inactive);
    // hidden then visible: no activity decision on the warm-up sample (Warmup), frame interval does not enter the decision
    h.second(fps60(), 4.0, 0, true);
    CHECK(h.c.latest().ui.idle.s == MState::Warmup);
}

// Flag 2048 in real use: not UI, bit 11 = MemoryGrowth. After a one-off large allocation (start of a 4K stream)
// ends the flag must drop (slope of the last 40 s); with continuing growth it must stay.
static void testMemoryGrowthFlag() {
    PerfCollector c;
    uint64_t t = 0;
    double mb = 60;
    for (int i = 0; i < 70; ++i) { PerfInputs in = baseInputs(++t); in.core.privateMB = MVal::ok(mb, in.nowNs); c.process(in); }
    CHECK(!(c.health().active & SigMemoryGrowth));
    for (int i = 0; i < 5; ++i) { mb += 120; PerfInputs in = baseInputs(++t); in.core.privateMB = MVal::ok(mb, in.nowNs); c.process(in); }  // +600 MB step
    for (int i = 0; i < 100; ++i) { PerfInputs in = baseInputs(++t); in.core.privateMB = MVal::ok(mb, in.nowNs); c.process(in); }
    CHECK(!(c.health().active & SigMemoryGrowth));     // step over → flag dropped
    PerfCollector d;   // continuous growth (1 MB/s)
    t = 0; mb = 60;
    for (int i = 0; i < 150; ++i) { PerfInputs in = baseInputs(++t); mb += 1.0; in.core.privateMB = MVal::ok(mb, in.nowNs); d.process(in); }
    CHECK(d.health().active & SigMemoryGrowth);
}

// ---------------------------------------------------------------- iteration 8.2: frame interval does not enter the health decision
// On demand render: hz frames per second, evenly spaced, each costing renderMs.
static std::vector<double> hzFrames(double hz) {
    std::vector<double> v;
    const double step = 1000.0 / hz;
    for (double t = 0; t < 1000.0; t += step) v.push_back(t);
    return v;
}

static void testUiLowFrequencyOnDemand() {
    for (double hz : {1.0, 5.0, 8.7, 12.0, 15.0}) {
        UiSim s;
        for (int i = 0; i < 80; ++i) s.second(hzFrames(hz), 0.6);
        for (Health h : s.states) CHECK(h != Health::Problem && h != Health::Busy);
        CHECK(s.ui() == Health::Normal);
    }
    // irregular, cheap updates
    UiSim q;
    uint32_t seed = 7;
    for (int i = 0; i < 80; ++i) {
        std::vector<double> v;
        double t = 0;
        for (;;) {
            seed = seed * 1664525u + 1013904223u;
            t += 20.0 + double(seed >> 16) / 65536.0 * 400.0;   // random interval 20–420 ms
            if (t >= 1000.0) break;
            v.push_back(t);
        }
        q.second(v, 0.8);
    }
    for (Health h : q.states) CHECK(h != Health::Problem && h != Health::Busy);
}

// Real report 1 (8.1): p95 ≈1048 ms, render 1,5 ms, block 2,8 ms. Real report 2 (8.2): 12 fps / interval ≈114,7 ms, render 0,575 ms,
// block 2,68 ms, uiIdle=0, signals=0, but the old rule said "problem".
static void testUiRealReports() {
    UiSim a;
    for (int i = 0; i < 60; ++i) a.second({0.0, 1.5}, 1.5);
    CHECK(a.ui() == Health::Normal);
    UiSim b;
    for (int i = 0; i < 60; ++i) {
        std::vector<double> v;
        for (int k = 0; k < 9; ++k) v.push_back(k * 114.687);   // ≈8,7 Hz
        b.second(v, 0.575);
    }
    for (Health h : b.states) CHECK(h != Health::Problem && h != Health::Busy);
    const auto& u = b.c.latest().ui;
    CHECK(u.idle.valid() && u.idle.v < 0.5);                   // counts as active (≥5 frames/s)
    CHECK(u.frameP95Ms.valid() && u.frameP95Ms.v > 100);       // the diagnostic value is kept ...
    CHECK(b.ui() == Health::Normal);                           // ... but produces no decision
    CHECK(b.c.health().active == 0);
}

// Real GUI blocks (50/100/200/500 ms) — detected independent of drawing frequency
static void testUiBlockLadder() {
    struct C { double ms; Health expect; } cases[] = {{50, Health::Normal}, {100, Health::Busy}, {200, Health::Busy}, {500, Health::Problem}};
    for (auto c : cases) {
        for (double hz : {1.0, 12.0, 60.0}) {
            UiSim s;
            for (int i = 0; i < 20; ++i) s.second(hzFrames(hz), 0.6, c.ms);
            CHECK(s.ui() == c.expect);
        }
    }
}

// Sustained high render cost (at low frequency too) is detected; the reason is recorded in the event
static void testUiRenderCostAndReason() {
    UiSim s;
    for (int i = 0; i < 20; ++i) s.second(hzFrames(5), 80.0);
    CHECK(s.ui() == Health::Problem);
    bool found = false;
    for (int i = 0; i < s.c.eventCount(); ++i) {
        const EventRec& e = s.c.eventAt(i);
        if (e.ev == Ev::HealthProblem && e.domain == Domain::Ui) {
            found = true;
            CHECK(e.metric == UmRenderP95);
            CHECK(e.measured >= 66.0 && e.threshold == 66.0);
            CHECK(e.validSamples >= HealthTracker::kMinValid && e.elevatedSamples * 10 >= e.validSamples * 7);
            CHECK(e.sustainedSec >= 4);
        }
    }
    CHECK(found);
    for (int i = 0; i < 12; ++i) s.second(hzFrames(5), 0.6);   // toparlanma
    CHECK(s.ui() == Health::Normal);
}

// idle → active → idle, minimise/restore, insufficient/stale/unsupported data: no wrong decision
static void testUiTransitionsAndUnmeasured() {
    UiSim s;
    for (int i = 0; i < 15; ++i) s.second({0.0, 1.5});
    for (int i = 0; i < 15; ++i) s.second(fps60(), 4.0);
    for (int i = 0; i < 15; ++i) s.second({0.0, 1.5});
    for (Health h : s.states) CHECK(h != Health::Problem && h != Health::Busy);
    for (int i = 0; i < 6; ++i) s.second(fps60(), 4.0, 0, false);   // minimize
    CHECK(s.ui() == Health::Inactive);
    for (int i = 0; i < 12; ++i) s.second(hzFrames(10), 0.6);        // restore
    CHECK(s.ui() == Health::Normal);
    // not enough samples: 4 consecutive bad samples do not decide
    UiSim u;
    for (int i = 0; i < 4; ++i) u.second(hzFrames(5), 90.0, 600);
    CHECK(u.ui() == Health::Unmeasured);
    // stale/unsupported: ui blocks are not in the decision while Stale
    PerfCollector c;
    for (int i = 1; i <= 15; ++i) {
        PerfInputs in = baseInputs(uint64_t(i));
        in.ui.haveWindow = true;
        in.ui.visible = true;
        in.ui.mainBusyMaxMs = 0;
        c.process(in);
    }
    CHECK(c.health().domain[size_t(Domain::Ui)] == Health::Normal);   // no frame/render → blocks only: measured 0 ms = Normal
}

int main() {
    testMVal();
    testDelta();
    testHistDelta();
    testHistory();
    testHealth();
    testSustained();
    testConcurrent();
    testCollectorInactive();
    testCollectorRates();
    testCollectorHistAudio();
    testCollectorHealthNet();
    testCollectorRxStall();
    testCollectorHistoryAndStale();
    testCollectorUiHidden();
    testUiIdleNoFalseProblem();
    testUiActiveSmooth();
    testUiRealBlocksDetected();
    testUiRecovery();
    testUiLowSampleAndUnmeasured();
    testMemoryGrowthFlag();
    testUiLowFrequencyOnDemand();
    testUiRealReports();
    testUiBlockLadder();
    testUiRenderCostAndReason();
    testUiTransitionsAndUnmeasured();
    if (g_fail) {
        std::printf("test_perf_monitor: %d FAILED\n", g_fail);
        return 1;
    }
    std::printf("test_perf_monitor: ALL PASSED\n");
    return 0;
}
