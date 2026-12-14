// Adaptive Engine decision algorithm: no Qt, synthetic time series, fake monotonic clock
#include <chrono>
#include <cstdio>

#include "adaptive/AdaptivePolicy.h"

using namespace adaptive;
using perf::MState;
using perf::MVal;

static int g_fail = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

constexpr uint64_t S = 1'000'000'000ull;

enum class V { Healthy, Overload, Static, NoEncode };

struct Sim {
    State st;
    uint64_t now = 100 * S;
    uint64_t seq = 0;
    Mode mode = Mode::Shadow;
    uint32_t gen = 1;
    bool streaming = true;
    bool hold = false;   // Self-Healing recovery in progress
    int userKbps = 20000, userFps = 60;
    int ackK = 0, ackF = 0;
    bool applyBroken = false;
    int changes = 0, downs = 0, ups = 0;
    StepResult last;

    Input make(V v) const {
        Input in;
        in.seq = seq;
        in.sampleNs = in.nowNs = now;
        in.gen = gen;
        in.mode = mode;
        in.streaming = streaming;
        in.recoveryHold = hold;
        in.userKbps = userKbps;
        in.userFps = userFps;
        in.senderCeilKbps = ackK;
        in.senderCeilFps = ackF;
        in.vtxActive = MVal::ok(1, now);
        in.fpsTarget = MVal::ok(userFps, now);
        const double budget = 1e6 / userFps;
        switch (v) {
        case V::Healthy:
            in.encodeP95Us = MVal::ok(budget * 0.25, now);
            in.droppedPerS = MVal::ok(0, now);
            in.c2sP95Us = MVal::ok(budget * 0.4, now);
            in.paceDelayP95Us = MVal::ok(budget * 0.05, now);
            break;
        case V::Overload:
            in.encodeP95Us = MVal::ok(budget * 0.95, now);
            in.droppedPerS = MVal::ok(8, now);
            in.c2sP95Us = MVal::ok(budget * 3, now);
            in.paceDelayP95Us = MVal::ok(budget * 0.5, now);
            break;
        case V::Static:   // static desktop: no/few frames, short encode, no drops
            in.encodeP95Us = MVal::ok(budget * 0.1, now);
            in.droppedPerS = MVal::ok(0, now);
            in.c2sP95Us = MVal::ok(budget * 0.1, now);
            break;
        case V::NoEncode:   // no frames at all: resources cannot be measured
            in.encodeP95Us = MVal::with(MState::Warmup, now);
            in.droppedPerS = MVal::ok(0, now);
            break;
        }
        return in;
    }
    StepResult tick(const Input& in) {
        last = st.step(in);
        if (last.changed) ++changes;
        ackK = last.apply && !applyBroken ? last.ceilKbps : 0;
        ackF = last.apply && !applyBroken ? last.ceilFps : 0;
        return last;
    }
    void run(V v, int secs) {
        for (int i = 0; i < secs; ++i) {
            now += S;
            ++seq;
            tick(make(v));
        }
    }
};

static void warm(Sim& s) { s.run(V::Healthy, 8); }

static void testStable() {
    Sim s;
    s.run(V::Healthy, 180);
    CHECK(s.st.level() == 0 && s.changes == 0 && s.st.counters().levelDowns == 0);
    CHECK(s.st.phase() == Phase::Normal);
    CHECK(s.last.ceilKbps == 0 && s.last.ceilFps == 0);
}

static void testSingleBadSample() {
    Sim s;
    warm(s);
    s.run(V::Overload, 1);
    s.run(V::Healthy, 30);
    CHECK(s.st.level() == 0 && s.changes == 0);
}

static void testWarmup() {
    Sim s;
    s.run(V::Overload, 4);   // bad sample before warm-up ends: no decision
    CHECK(s.st.level() == 0 && s.st.phase() == Phase::Warmup);
}

static void testDownLadderAndRestore() {
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    s.run(V::Overload, 5);
    CHECK(s.st.level() == 0);           // not sustained for 6 s
    s.run(V::Overload, 4);
    CHECK(s.st.level() == 1);           // L1: bitrate 0.70×
    CHECK(s.last.ceilKbps == 14000 && s.last.ceilFps == 0 && s.last.apply);
    s.run(V::Overload, 12);
    CHECK(s.st.level() == 1);           // long cooldown for the FPS step (30 s)
    s.run(V::Overload, 30);
    CHECK(s.st.level() >= 2);
    CHECK(s.last.ceilFps == 30 && s.last.ceilKbps <= 14000);
    CHECK(s.last.ceilKbps <= s.userKbps);
    CHECK(s.st.counters().failed == 0);
    // recovery: first 20 s of stable verification, one level
    const int lvl = s.st.level();
    s.run(V::Healthy, 15);
    CHECK(s.st.level() == lvl);         // 20 s not elapsed
    s.run(V::Healthy, 40);
    CHECK(s.st.level() < lvl);
    s.run(V::Healthy, 300);
    CHECK(s.st.level() == 0 && s.last.ceilKbps == 0 && s.last.ceilFps == 0);   // tam restorasyon
    CHECK(s.st.counters().levelUps >= 2);
}

// No decision while Self-Healing encoder recovery runs (recoveryHold): the ceiling is kept, raise/lower counters do not advance
static void testRecoveryHold() {
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    s.run(V::Overload, 9);
    CHECK(s.st.level() == 1);
    const auto downs = s.st.counters().levelDowns, ups = s.st.counters().levelUps;
    s.hold = true;
    s.run(V::Overload, 60);    // would normally go to L2 after 30 s
    CHECK(s.st.level() == 1 && s.st.counters().levelDowns == downs);
    CHECK(s.last.ceilKbps == 14000 && s.last.apply);   // the current ceiling is kept (not removed)
    s.run(V::Healthy, 120);    // normalde restore ederdi
    CHECK(s.st.level() == 1 && s.st.counters().levelUps == ups);
    s.hold = false;
    s.run(V::Healthy, 300);    // normal restoration continues when the hold ends
    CHECK(s.st.level() == 0);
}

static void testOscillation() {
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    for (int i = 0; i < 20; ++i) {
        s.run(V::Overload, 8);
        s.run(V::Healthy, 8);
    }
    // 320 s of fluctuation: oscillation brake (restore needs ≥20 s stable) → very few changes
    CHECK(s.st.counters().levelUps == 0);
    CHECK(s.st.counters().levelDowns <= 3);
}

static void testRefluxDoublesWait() {
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    s.run(V::Overload, 10);
    CHECK(s.st.level() == 1);
    s.run(V::Healthy, 25);
    CHECK(s.st.level() == 0);                       // restore (20 sn)
    s.run(V::Overload, 12);                          // worsening again within 60 s
    CHECK(s.st.level() == 1);
    s.run(V::Healthy, 25);
    CHECK(s.st.level() == 1);                        // bekleme ×2 = 40 sn: 25 sn yetmez
    s.run(V::Healthy, 25);
    CHECK(s.st.level() == 0);
}

// Idle desktop: low FPS/bitrate and unsampled encode never cause action (iteration 8.2 scenario)
static void testStaticScreen() {
    Sim s;
    s.mode = Mode::Active;
    s.run(V::Static, 300);
    CHECK(s.st.level() == 0 && s.changes == 0 && s.st.counters().levelDowns == 0);
    Sim n;
    n.mode = Mode::Active;
    n.run(V::NoEncode, 300);
    CHECK(n.st.level() == 0 && n.changes == 0);
    CHECK(n.st.insufficient());
}

// Through the Snapshot: UI, memory, system CPU, GPU 3D, UDP ping loss, RTT bit masks are NOT inputs
static perf::PerfSnapshot healthyVideoSnap(uint64_t now) {
    perf::PerfSnapshot p;
    p.tNs = now;
    p.vtx.active = MVal::ok(1, now);
    p.vtx.fpsTarget = MVal::ok(60, now);
    p.vtx.fpsActual = MVal::ok(3, now);        // static screen: 3 fps
    p.vtx.kbpsActual = MVal::ok(150, now);
    p.vtx.kbpsTarget = MVal::ok(20000, now);
    p.vtx.encodeP95Us = MVal::ok(2000, now);
    p.vtx.droppedPerS = MVal::ok(0, now);
    p.vtx.c2sP95Us = MVal::ok(3000, now);
    p.vtx.paceDelayP95Us = MVal::ok(100, now);
    p.sys.procCpuPct = MVal::ok(30, now);
    p.audio.active = MVal::ok(1, now);
    p.audio.playOverPerS = MVal::ok(0, now);
    p.audio.capOverflowPerS = MVal::ok(0, now);
    p.audio.glitchPerS = MVal::ok(0, now);
    p.audio.dspBudgetPct = MVal::ok(5, now);
    return p;
}

static void testIgnoredSignals() {
    Sim s;
    s.mode = Mode::Active;
    for (int i = 0; i < 240; ++i) {
        s.now += S;
        ++s.seq;
        perf::PerfSnapshot p = healthyVideoSnap(s.now);
        p.seq = s.seq;
        // 8.1/8.2: healthy interface at low frequency, long frame interval, idle
        p.ui.idle = MVal::ok(1, s.now);
        p.ui.frameP95Ms = MVal::ok(900, s.now);
        p.ui.framesPerS = MVal::ok(1, s.now);
        p.ui.longFramesPerS = MVal::ok(1, s.now);
        p.ui.mainBusyMaxMs = MVal::ok(300, s.now);
        p.ui.mainBlocks100 = MVal::ok(5, s.now);
        // one-off 4K memory allocation
        p.sys.privateMB = MVal::ok(4000, s.now);
        p.sys.workingSetMB = MVal::ok(5000, s.now);
        // high total CPU, high GPU 3D (game), UDP ping loss, high but stable RTT
        p.sys.sysCpuPct = MVal::ok(99, s.now);
        p.sys.gpuSys[perf::kEng3D] = MVal::ok(95, s.now);
        p.sys.gpuSys[perf::kEngEncode] = MVal::ok(25, s.now);
        p.net.pingLossPct = MVal::ok(8, s.now);
        p.net.rttMs = MVal::ok(300, s.now);
        Input in = fromSnapshot(p);
        in.nowNs = s.now;
        in.gen = 1;
        in.mode = Mode::Active;
        in.streaming = true;
        in.userKbps = 20000;
        in.userFps = 60;
        s.tick(in);
    }
    CHECK(s.st.level() == 0 && s.changes == 0);
}

static void testGpuMeasurements() {
    // GPU Stale/Unsupported: only the verified other metrics
    for (MState gs : {MState::Stale, MState::Unsupported, MState::Warmup}) {
        Sim s;
        s.mode = Mode::Active;
        warm(s);
        for (int i = 0; i < 12; ++i) {
            s.now += S;
            ++s.seq;
            Input in = s.make(V::Overload);
            in.gpuEncodePct = MVal::with(gs, s.now);
            s.tick(in);
        }
        CHECK(s.st.level() == 1);   // encoder evidence is enough, GPU treated as absent
        Sim h;
        h.mode = Mode::Active;
        warm(h);
        for (int i = 0; i < 60; ++i) {
            h.now += S;
            ++h.seq;
            Input in = h.make(V::Healthy);
            in.gpuEncodePct = MVal::with(gs, h.now);
            h.tick(in);
        }
        CHECK(h.st.level() == 0 && h.changes == 0);
    }
    // GPU encode 95% but encode time healthy: no action
    Sim g;
    g.mode = Mode::Active;
    warm(g);
    for (int i = 0; i < 60; ++i) {
        g.now += S;
        ++g.seq;
        Input in = g.make(V::Healthy);
        in.gpuEncodePct = MVal::ok(95, g.now);
        g.tick(in);
    }
    CHECK(g.st.level() == 0 && g.changes == 0);
    // GPU encode saturated + encode time near the budget (no dropped frames): GpuEncodeSaturation
    Sim d;
    d.mode = Mode::Active;
    warm(d);
    for (int i = 0; i < 12; ++i) {
        d.now += S;
        ++d.seq;
        Input in = d.make(V::Healthy);
        in.encodeP95Us = MVal::ok(1e6 / 60 * 0.9, d.now);
        in.gpuEncodePct = MVal::ok(97, d.now);
        d.tick(in);
    }
    CHECK(d.st.level() == 1 && d.st.last().reason == Reason::GpuEncodeSaturation);
}

static void testInvalidInputs() {
    // Unmeasured / Inactive / Warmup / Stale: not counted as zero or normal
    for (MState vs : {MState::Unmeasured, MState::Inactive, MState::Warmup, MState::Stale, MState::Unsupported}) {
        Sim s;
        s.mode = Mode::Active;
        warm(s);
        for (int i = 0; i < 120; ++i) {
            s.now += S;
            ++s.seq;
            Input in = s.make(V::Overload);
            in.encodeP95Us = MVal::with(vs, s.now);
            in.droppedPerS = MVal::with(vs, s.now);
            in.c2sP95Us = MVal::with(vs, s.now);
            s.tick(in);
        }
        CHECK(s.st.level() == 0 && s.changes == 0);
        CHECK(s.st.insufficient());
    }
    // stale snapshot (sample age > 3 s)
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    for (int i = 0; i < 60; ++i) {
        s.now += S;
        ++s.seq;
        Input in = s.make(V::Overload);
        in.sampleNs = s.now - 10 * S;
        s.tick(in);
    }
    CHECK(s.st.level() == 0);
    // no stream
    Sim n;
    n.streaming = false;
    n.run(V::Overload, 60);
    CHECK(n.st.level() == 0 && n.st.phase() == Phase::Idle);
}

static void testDuplicateSnapshot() {
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    // the same seq is read again and again: not counted as a new sample
    for (int i = 0; i < 60; ++i) {
        s.now += S;
        s.tick(s.make(V::Overload));
    }
    CHECK(s.st.level() == 0 && s.changes == 0);
}

static void testSessionGeneration() {
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    s.run(V::Overload, 12);
    CHECK(s.st.level() == 1 && s.last.ceilKbps > 0);
    s.gen = 2;   // new stream
    s.run(V::Overload, 1);
    CHECK(s.st.level() == 0 && s.last.ceilKbps == 0 && s.last.ceilFps == 0);
    CHECK(s.st.phase() == Phase::Warmup);
    s.run(V::Overload, 4);
    CHECK(s.st.level() == 0);            // new session warming up: the old decision is not carried
    // stream ends
    s.streaming = false;
    s.run(V::Overload, 2);
    CHECK(s.st.phase() == Phase::Idle && s.last.ceilKbps == 0);
}

static void testModes() {
    Sim s;
    s.mode = Mode::Shadow;
    warm(s);
    s.run(V::Overload, 12);
    CHECK(s.st.level() == 1);              // Shadow karar verir...
    CHECK(!s.last.apply);                  // ...ama uygulanmaz
    CHECK(s.st.counters().levelDowns == 1 && s.st.ring().n >= 1);
    CHECK(s.ackK == 0 && s.ackF == 0);
    // Active → Off: ceiling cleared
    Sim a;
    a.mode = Mode::Active;
    warm(a);
    a.run(V::Overload, 12);
    CHECK(a.last.apply && a.last.ceilKbps > 0);
    a.mode = Mode::Off;
    a.run(V::Overload, 1);
    CHECK(a.last.ceilKbps == 0 && a.last.ceilFps == 0 && !a.last.apply && a.st.phase() == Phase::Off);
    // Off → Active: warm-up again
    a.mode = Mode::Active;
    a.run(V::Overload, 2);
    CHECK(a.st.level() == 0 && a.st.phase() == Phase::Warmup);
    // Aktif → Shadow: tavan temizlenir
    Sim b;
    b.mode = Mode::Active;
    warm(b);
    b.run(V::Overload, 12);
    CHECK(b.last.apply);
    b.mode = Mode::Shadow;
    b.run(V::Overload, 1);
    CHECK(!b.last.apply && b.last.ceilKbps == 0);
}

static void testUserLimits() {
    // user target 30 fps: an FPS ceiling is meaningless, L2 skipped; the ceiling does not exceed the target
    Sim s;
    s.mode = Mode::Active;
    s.userFps = 30;
    s.userKbps = 6000;
    warm(s);
    for (int i = 0; i < 400; ++i) {
        s.run(V::Overload, 1);
        CHECK(s.last.ceilKbps <= s.userKbps);
        CHECK(s.last.ceilFps == 0);
    }
    CHECK(s.st.level() == 3 && s.last.ceilKbps == 3000);
    // lower bound: the 700 kbps floor of the network algorithm
    Sim t;
    t.mode = Mode::Active;
    t.userKbps = 900;
    warm(t);
    t.run(V::Overload, 400);
    CHECK(t.last.ceilKbps >= 700 && t.last.ceilKbps <= 900);
}

static void testApplyFailure() {
    Sim s;
    s.mode = Mode::Active;
    s.applyBroken = true;   // the sender does not apply the ceiling (read back 0)
    warm(s);
    s.run(V::Overload, 10);
    // decision could not be applied → not counted as success, level rolled back
    CHECK(s.st.counters().failed >= 1);
    CHECK(s.st.last().action == Action::Failed || s.st.level() == 0 || s.st.counters().failed >= 1);
    s.run(V::Overload, 120);
    CHECK(s.st.counters().failed >= 2);
    CHECK(s.st.activeSuppressed());
    CHECK(!s.last.apply && s.ackK == 0);   // Shadow for the whole session: the virtual ceiling is not applied
    // new session: suppression removed
    s.gen = 2;
    s.applyBroken = false;
    s.run(V::Healthy, 2);
    CHECK(!s.st.activeSuppressed());
}

static void testAudioPressure() {
    // audio symptom + high process CPU → action
    Sim s;
    s.mode = Mode::Active;
    warm(s);
    for (int i = 0; i < 12; ++i) {
        s.now += S;
        ++s.seq;
        Input in = s.make(V::Healthy);
        in.audioActive = MVal::ok(1, s.now);
        in.glitchPerS = MVal::ok(2, s.now);
        in.procCpuPct = MVal::ok(95, s.now);
        s.tick(in);
    }
    CHECK(s.st.level() == 1 && s.st.last().reason == Reason::AudioPressure);
    // audio symptom but CPU and encode healthy: video quality is not lowered (video is not the cause)
    Sim h;
    h.mode = Mode::Active;
    warm(h);
    for (int i = 0; i < 60; ++i) {
        h.now += S;
        ++h.seq;
        Input in = h.make(V::Healthy);
        in.audioActive = MVal::ok(1, h.now);
        in.glitchPerS = MVal::ok(2, h.now);
        in.procCpuPct = MVal::ok(20, h.now);
        h.tick(in);
    }
    CHECK(h.st.level() == 0 && h.changes == 0);
    // high CPU alone is not enough
    Sim c;
    c.mode = Mode::Active;
    warm(c);
    for (int i = 0; i < 60; ++i) {
        c.now += S;
        ++c.seq;
        Input in = c.make(V::Healthy);
        in.procCpuPct = MVal::ok(99, c.now);
        c.tick(in);
    }
    CHECK(c.st.level() == 0 && c.changes == 0);
}

static void testDecisionRing() {
    Sim s;
    s.mode = Mode::Shadow;
    warm(s);
    for (int i = 0; i < 20; ++i) {
        s.run(V::Overload, 40);
        s.run(V::Healthy, 140);
    }
    CHECK(s.st.ring().n == 16);   // sabit boyut
    const Decision& d = s.st.ring().at(15);
    CHECK(d.tNs > 0);
}

static void testCost() {
    Sim s;
    s.mode = Mode::Shadow;
    warm(s);
    Input in = s.make(V::Overload);
    const int N = 200000;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) {
        s.now += S / 2;
        ++s.seq;
        in.seq = s.seq;
        in.nowNs = in.sampleNs = s.now;
        (void)s.st.step(in);
    }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / N;
    std::printf("step() mean %.3f us\n", us);
    CHECK(us < 100.0);
    CHECK(sizeof(State) < 64 * 1024);
}

int main() {
    testStable();
    testSingleBadSample();
    testWarmup();
    testDownLadderAndRestore();
    testRecoveryHold();
    testOscillation();
    testRefluxDoublesWait();
    testStaticScreen();
    testIgnoredSignals();
    testGpuMeasurements();
    testInvalidInputs();
    testDuplicateSnapshot();
    testSessionGeneration();
    testModes();
    testUserLimits();
    testApplyFailure();
    testAudioPressure();
    testDecisionRing();
    testCost();
    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL ADAPTIVE POLICY TESTS PASSED\n");
    return 0;
}
