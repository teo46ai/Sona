// RuntimeCoordinator (iteration 12 / E1): no Qt, fake Host + fake clock.
// Aim: the Adaptive/Self-Healing/Resource orchestration tested outside the application for the first time.
//  - In Shadow/Off NO intervention action goes to the host (common contract, iterations 9-11)
//  - In Active exactly one action per trigger; an action that cannot be applied is reported to the policy
//  - GPU subscription lifecycle, ceiling not applied on generation mismatch, recoveryHold handover, call order, HC-1
#include <cstdio>
#include <string>
#include <vector>

#include "runtime/RuntimeCoordinator.h"

using namespace runtime;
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

// Counting fake host: every intervention action is counted
struct FakeHost final : Host {
    // ---- girdi durumu (test ayarlar)
    uint64_t now = 1000 * S;
    uint32_t gen = 1, epoch = 0;
    bool streamingOn = false;
    int connState = 2, watched = 0;
    bool havePerf = true;
    perf::PerfSnapshot snap;
    healing::Input healIn;       // collectHealing copies this into in (nowNs/gen/mode/perf derived values are the coordinator's)
    bool collectBumpsGen = false;   // the generation changes during collectAdaptive (race imitation)
    bool dropControlOk = true, rewatchOk = true;

    // ---- observation
    int gpuOn = 0, gpuOff = 0, ceilCalls = 0, ceilNonZero = 0, audioRec = 0, dropCtl = 0, grant = 0, revoke = 0,
        rewatchCalls = 0, hidden = 0, hiddenTrue = 0, quietCalls = 0, quietTrue = 0;
    int lastCeilKbps = 0, lastCeilFps = 0;
    bool lastAdaptiveHold = false;
    mutable std::vector<std::string> order;
    std::vector<std::string> logs;

    uint64_t nowNs() const override { return now; }
    const perf::PerfSnapshot* perfLatest() const override { return havePerf ? &snap : nullptr; }
    uint32_t generation() const override { return gen; }
    uint32_t audioEpoch() const override { return epoch; }
    bool streaming() const override { return streamingOn; }
    int connectionState() const override { return connState; }
    int watchedStreams() const override { order.push_back("resource"); return watched; }
    void collectHealing(healing::Input& in) override {
        order.push_back("healing");
        // keep the fields the coordinator filled
        const uint64_t n = in.nowNs;
        const uint32_t g = in.gen, e = in.audioEpoch;
        const healing::Mode m = in.mode;
        in = healIn;
        in.nowNs = n;
        in.gen = g;
        in.audioEpoch = e;
        in.mode = m;
    }
    void collectAdaptive(adaptive::Input& in) override {
        order.push_back("adaptive");
        lastAdaptiveHold = in.recoveryHold;
        in.userKbps = 20000;
        in.userFps = 60;
        in.senderCeilKbps = lastCeilKbps;   // the sender reads back the applied ceiling (Active verification)
        in.senderCeilFps = lastCeilFps;
        if (collectBumpsGen) ++gen;
    }
    void gpuSubscribe(bool on) override { on ? ++gpuOn : ++gpuOff; }
    void setPolicyCeiling(int kbps, int fps) override {
        ++ceilCalls;
        lastCeilKbps = kbps;
        lastCeilFps = fps;
        if (kbps != 0 || fps != 0) ++ceilNonZero;
    }
    void requestAudioRecovery() override { ++audioRec; }
    bool dropControlForRecovery() override { ++dropCtl; return dropControlOk; }
    void grantEncoderToken() override { ++grant; healIn.encTokens = 1; }   // AppController: sender jetonu verir
    void revokeEncoderToken() override { ++revoke; }
    bool rewatch(uint32_t) override { ++rewatchCalls; return rewatchOk; }
    void applyReceiverHidden(bool h, bool) override { ++hidden; if (h) ++hiddenTrue; }
    void setUiQuiet(bool q) override { ++quietCalls; if (q) ++quietTrue; }
    void log(const char* line) override { logs.push_back(line); }

    // total of intervention actions (must be 0 in Shadow/Off); setPolicyCeiling(0,0) clears the ceiling so only non zero ones count
    int interventions() const { return audioRec + dropCtl + grant + rewatchCalls + hiddenTrue + quietTrue + ceilNonZero; }

    FakeHost() {
        healIn.audioUp = healIn.devUsable = healIn.capOpen = healIn.playOpen = true;
        healIn.capAgeMs = healIn.playAgeMs = 8;
        healIn.connected = healIn.udpOk = true;
        healIn.udpRxPps = healIn.udpTxPps = 20;
    }
    // every second: the clock advances, the perf sample is renewed (seq, tNs)
    void advance(int sec = 1) {
        now += uint64_t(sec) * S;
        ++snap.seq;
        snap.tNs = now;
        snap.net.udpRxPps = MVal::ok(healIn.udpRxPps, now);
        snap.net.udpTxPps = MVal::ok(healIn.udpTxPps, now);
        // stream metrics: healthy default
        const double budget = 1e6 / 60;
        snap.vtx.active = MVal::ok(1, now);
        snap.vtx.fpsTarget = MVal::ok(60, now);
        snap.vtx.encodeP95Us = MVal::ok(overload ? budget * 0.95 : budget * 0.25, now);
        snap.vtx.droppedPerS = MVal::ok(overload ? 8 : 0, now);
        snap.vtx.c2sP95Us = MVal::ok(overload ? budget * 3 : budget * 0.4, now);
        snap.vtx.paceDelayP95Us = MVal::ok(overload ? budget * 0.5 : budget * 0.05, now);
    }
    bool overload = false;
};

static runtime::Config cfg(int a, int h, int r) {
    Config c;
    c.adaptiveMode = a;
    c.healingMode = h;
    c.resourceMode = r;
    return c;
}

// 1 s step: coordinator tick + counter
static void run(Coordinator& c, FakeHost& h, int secs) {
    for (int i = 0; i < secs; ++i) {
        h.advance(1);
        c.tick(h);
    }
}


// ---------------------------------------------------------------- fault drivers (same conditions as the RecoveryPolicy tests)
enum class F { Audio, Udp, Encoder, Decoder };

static void rxTick(FakeHost& h, bool data, bool decode, bool keyReq) {
    auto& x = h.healIn.rx[0];
    x.used = x.valid = true;
    if (data) { x.bytes += 5000; x.complete += 1; }
    if (decode) x.decoded += 1;
    if (keyReq) { x.keyReq += 1; x.waitKey += 1; }
    h.healIn.nRx = 1;
}

static void drive(F f, Coordinator& c, FakeHost& h) {
    switch (f) {
    case F::Audio:
        run(c, h, 4);
        h.healIn.devUsable = false;
        run(c, h, 14);
        break;
    case F::Udp:
        run(c, h, 4);
        h.healIn.udpRxPps = 0;
        run(c, h, 40);
        break;
    case F::Encoder:
        h.streamingOn = true;
        h.healIn.streaming = true;
        h.healIn.txValid = true;
        run(c, h, 8);
        break;
    case F::Decoder:
        h.healIn.rx[0].key = 7;
        h.healIn.rx[0].id = 1;
        run(c, h, 2);
        for (int i = 0; i < 4; ++i) { rxTick(h, true, true, false); run(c, h, 1); }
        for (int i = 0; i < 16; ++i) { rxTick(h, true, false, true); run(c, h, 1); }
        break;
    }
}

static int actionsFor(F f, const FakeHost& h) {
    switch (f) {
    case F::Audio: return h.audioRec;
    case F::Udp: return h.dropCtl;
    case F::Encoder: return h.grant;
    case F::Decoder: return h.rewatchCalls;
    }
    return -1;
}

// Shadow: detects and records (wouldAct) but NO action call goes to the host; Active: exactly one action
static void testHealingShadowVsActive() {
    for (F f : {F::Audio, F::Udp, F::Encoder, F::Decoder}) {
        {
            Coordinator c;
            c.configure(cfg(0, 1, 0));
            FakeHost h;
            drive(f, c, h);
            CHECK(actionsFor(f, h) == 0);
            CHECK(h.interventions() == 0);
            CHECK(c.healing().counters().acted == 0);
            if (f != F::Encoder)   // preparing a token (Encoder) counts as 'armed'; not prepared in Shadow
                CHECK(c.healing().counters().wouldAct >= 1);   // Shadow really detected (the test is meaningful)
            CHECK(!c.healingHold());
        }
        {
            Coordinator c;
            c.configure(cfg(0, 2, 0));
            FakeHost h;
            drive(f, c, h);
            CHECK(actionsFor(f, h) == 1);   // exactly one action per trigger
            if (f == F::Encoder) CHECK(c.healing().counters().armed >= 1);
            else CHECK(c.healing().counters().acted >= 1);
        }
    }
}

// ---------------------------------------------------------------- Shadow: no intervention
static void testShadowNeverIntervenes() {
    Coordinator c;
    c.configure(cfg(1, 1, 1));
    FakeHost h;
    // triggering conditions for all three engines together: overload + stream, audio device unusable, hidden window + viewer
    h.streamingOn = true;
    h.watched = 2;
    h.overload = true;
    h.healIn.streaming = true;
    h.healIn.txValid = true;
    c.setWindowState(3 /*Hidden*/, h);
    c.setStageVisible(false, h);
    run(c, h, 4);
    h.healIn.devUsable = false;
    h.healIn.udpRxPps = 0;
    for (int i = 0; i < 90; ++i) {
        h.healIn.encErrTotal += 5;
        rxTick(h, true, false, true);
        run(c, h, 1);
    }
    CHECK(h.interventions() == 0);
    CHECK(h.gpuOn >= 1);   // GPU measurement is for observation (stream + engine on)
    CHECK(c.healing().counters().wouldAct > 0);
    CHECK(c.adaptive().counters().levelDowns > 0);   // Adaptive decided in shadow but no ceiling applied
    CHECK(c.resource().counters().changes > 0);
    CHECK(c.resourceApplied().flags == 0);
    CHECK(!c.healingHold());
}

// ---------------------------------------------------------------- Off: the engines do no work
static void testOffDoesNothing() {
    Coordinator c;
    c.configure(cfg(0, 0, 0));
    FakeHost h;
    h.streamingOn = true;
    h.watched = 1;
    h.overload = true;
    h.healIn.devUsable = false;
    c.setWindowState(3, h);
    run(c, h, 60);
    CHECK(h.interventions() == 0);
    CHECK(h.gpuOn == 0 && h.gpuOff == 0);
    CHECK(h.hidden == 0 && h.quietCalls == 0);
    CHECK(h.order.empty() || h.order.front() != "healing");   // no healing input is collected when off
}

// ---------------------------------------------------------------- Aktif healing: uygulanamayan eylem politikaya bildirilir
static void testHealingApplyFailureReported() {
    Coordinator c;
    c.configure(cfg(0, 2, 0));
    FakeHost h;
    h.dropControlOk = false;
    drive(F::Udp, c, h);
    CHECK(h.dropCtl >= 1);
    CHECK(c.healing().counters().failed >= 1);

    Coordinator c2;
    c2.configure(cfg(0, 2, 0));
    FakeHost h2;
    h2.rewatchOk = false;
    drive(F::Decoder, c2, h2);
    CHECK(h2.rewatchCalls >= 1);
    CHECK(c2.healing().counters().failed >= 1);
}

// ---------------------------------------------------------------- Active resource: exactly one apply + exactly one undo
static void testResourceActive() {
    Coordinator c;
    c.configure(cfg(0, 0, 2));
    FakeHost h;
    h.watched = 2;
    run(c, h, 3);
    CHECK(h.hidden == 0 && h.quietCalls == 0);   // no change while visible
    c.setWindowState(3 /*Hidden*/, h);
    CHECK(h.hidden == 1 && h.hiddenTrue == 1);
    CHECK(h.quietTrue == 1);
    CHECK(c.resourceApplied().has(resource::kPauseHiddenPresentation));
    CHECK(c.resourceApplied().has(resource::kQuietHiddenUi));
    run(c, h, 5);                                  // state unchanged: no re-apply
    CHECK(h.hidden == 1);
    c.setWindowState(0 /*Visible*/, h);
    CHECK(h.hidden == 2 && h.hiddenTrue == 1);     // geri alma
    CHECK(c.resourceApplied().flags == 0);
}

// ---------------------------------------------------------------- Active resource, the applied state is cleared when mode drops to Shadow
static void testResourceModeDowngradeClears() {
    Coordinator c;
    c.configure(cfg(0, 0, 2));
    FakeHost h;
    h.watched = 1;
    c.setWindowState(2 /*Minimized*/, h);
    CHECK(c.resourceApplied().flags != 0);
    CHECK(c.setResourceMode(1));
    c.runResource(h);
    CHECK(c.resourceApplied().flags == 0);
    CHECK(h.hidden == 2 && h.hiddenTrue == 1);     // undone
}

// ---------------------------------------------------------------- GPU subscription lifecycle
static void testGpuLifecycle() {
    Coordinator c;
    c.configure(cfg(1, 0, 0));
    FakeHost h;
    run(c, h, 3);
    CHECK(h.gpuOn == 0);                           // no stream: no subscription
    h.streamingOn = true;
    run(c, h, 3);
    CHECK(h.gpuOn == 1 && h.gpuOff == 0);
    run(c, h, 5);
    CHECK(h.gpuOn == 1);                           // no duplicate subscription
    h.streamingOn = false;
    run(c, h, 2);
    CHECK(h.gpuOff == 1);
    h.streamingOn = true;
    run(c, h, 2);
    CHECK(h.gpuOn == 2);
    c.shutdown(h);                                 // the subscription is released at shutdown (once)
    CHECK(h.gpuOff == 2);
    c.shutdown(h);
    CHECK(h.gpuOff == 2);
}

// ---------------------------------------------------------------- adaptive does no work without PerfMonitor
static void testNoPerfNoAdaptive() {
    Coordinator c;
    c.configure(cfg(2, 0, 0));
    FakeHost h;
    h.havePerf = false;
    h.streamingOn = true;
    run(c, h, 30);
    CHECK(h.gpuOn == 0 && h.ceilCalls == 0);
}

// ---------------------------------------------------------------- ceiling not applied on generation mismatch
static void testGenerationMismatchSkipsCeiling() {
    Coordinator c;
    c.configure(cfg(2, 0, 0));
    FakeHost h;
    h.streamingOn = true;
    h.overload = true;
    // warm-up + load: at least one ceiling applied under stable conditions (Active)
    run(c, h, 40);
    CHECK(h.ceilCalls > 0);
    const int before = h.ceilCalls;
    h.collectBumpsGen = true;   // the generation rises during collectAdaptive on every step
    run(c, h, 5);
    CHECK(h.ceilCalls == before);   // applied on no step
}

// ---------------------------------------------------------------- Adaptive Active: ceiling only in Active
static void testAdaptiveActiveApplies() {
    Coordinator c;
    c.configure(cfg(2, 0, 0));
    FakeHost h;
    h.streamingOn = true;
    h.overload = true;
    run(c, h, 60);
    CHECK(h.ceilNonZero >= 1);
    CHECK(h.lastCeilKbps > 0 && h.lastCeilKbps < 20000);
}

// ---------------------------------------------------------------- recoveryHold passes to the adaptive input
static void testRecoveryHoldReachesAdaptive() {
    Coordinator c;
    c.configure(cfg(1, 2, 0));
    FakeHost h;
    h.streamingOn = true;
    h.healIn.streaming = true;
    h.healIn.txValid = true;
    run(c, h, 4);                    // token prepared (grantEncoderToken makes healIn.encTokens=1)
    CHECK(h.grant == 1);
    h.lastAdaptiveHold = false;
    h.healIn.fatalRecTotal = 1;      // encoder reopened: hold while verification runs
    h.healIn.encTokens = 0;
    run(c, h, 1);
    CHECK(c.healingHold());
    CHECK(h.lastAdaptiveHold);       // healing -> adaptive in the same tick: recoveryHold passed to the adaptive input
    h.healIn.framesEncTotal += 30;   // real progress: verified; hold drops when the 5 s post action wait ends
    run(c, h, 8);
    CHECK(!c.healingHold());
    CHECK(c.healing().counters().success >= 1);
}

// ---------------------------------------------------------------- call order: healing -> adaptive -> resource
static void testTickOrder() {
    Coordinator c;
    c.configure(cfg(1, 1, 1));
    FakeHost h;
    h.streamingOn = true;
    h.watched = 1;
    run(c, h, 3);
    int iH = -1, iA = -1, iR = -1;
    // order of the last tick: the first three different labels
    h.order.clear();
    run(c, h, 1);
    for (size_t i = 0; i < h.order.size(); ++i) {
        if (h.order[i] == "healing" && iH < 0) iH = int(i);
        if (h.order[i] == "adaptive" && iA < 0) iA = int(i);
        if (h.order[i] == "resource" && iR < 0) iR = int(i);
    }
    CHECK(iH >= 0 && iA >= 0 && iR >= 0);
    CHECK(iH < iA && iA < iR);
}

// ---------------------------------------------------------------- mode settings
static void testModeSetters() {
    {   // unchanged if pinned by environment variable
        Coordinator c;
        Config k = cfg(1, 1, 1);
        k.adaptiveForced = k.healingForced = k.resourceForced = true;
        c.configure(k);
        FakeHost h;
        CHECK(!c.setAdaptiveMode(2));
        CHECK(!c.setHealingMode(2, h));
        CHECK(!c.setResourceMode(2));
        CHECK(c.adaptiveMode() == adaptive::Mode::Shadow);
        CHECK(c.healingMode() == healing::Mode::Shadow);
        CHECK(c.resourceMode() == resource::Mode::Shadow);
    }
    {   // same mode/out of range value
        Coordinator c;
        c.configure(cfg(1, 1, 1));
        FakeHost h;
        CHECK(!c.setAdaptiveMode(1));
        CHECK(c.setAdaptiveMode(99));   // 2'ye kenetlenir
        CHECK(c.adaptiveMode() == adaptive::Mode::Active);
        CHECK(c.setAdaptiveMode(-5));   // 0'a kenetlenir
        CHECK(c.adaptiveMode() == adaptive::Mode::Off);
    }
    {   // HC-1: token revoked on leaving Active, not on entering Active
        Coordinator c;
        c.configure(cfg(1, 1, 1));
        FakeHost h;
        CHECK(c.setHealingMode(2, h));
        CHECK(h.revoke == 0);
        CHECK(c.setHealingMode(1, h));
        CHECK(h.revoke == 1);
        CHECK(c.setHealingMode(2, h));
        CHECK(c.setHealingMode(0, h));
        CHECK(h.revoke == 2);
    }
    {   // configure: out of range is clamped
        Coordinator c;
        c.configure(cfg(7, -1, 3));
        CHECK(c.adaptiveMode() == adaptive::Mode::Active);
        CHECK(c.healingMode() == healing::Mode::Off);
        CHECK(c.resourceMode() == resource::Mode::Active);
    }
}

// ---------------------------------------------------------------- log: no line produced when off, formatted when on
static void testLogging() {
    {
        Coordinator c;
        c.configure(cfg(1, 1, 1));
        FakeHost h;
        h.watched = 1;
        c.setWindowState(3, h);
        run(c, h, 30);
        CHECK(h.logs.empty());
    }
    {
        Coordinator c;
        Config k = cfg(1, 1, 1);
        k.healingLog = k.resourceLog = true;
        c.configure(k);
        FakeHost h;
        h.watched = 1;
        c.setWindowState(3, h);
        run(c, h, 30);
        bool res = false, stat = false;
        for (const auto& l : h.logs) {
            if (l.rfind("RESOURCE mode=1", 0) == 0) res = true;
            if (l.rfind("HEALING_STATUS mode=1 conn=2", 0) == 0) stat = true;
        }
        CHECK(res && stat);
    }
}

int main() {
    testShadowNeverIntervenes();
    testOffDoesNothing();
    testHealingShadowVsActive();
    testHealingApplyFailureReported();
    testResourceActive();
    testResourceModeDowngradeClears();
    testGpuLifecycle();
    testNoPerfNoAdaptive();
    testGenerationMismatchSkipsCeiling();
    testAdaptiveActiveApplies();
    testRecoveryHoldReachesAdaptive();
    testTickOrder();
    testModeSetters();
    testLogging();
    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL RUNTIME COORDINATOR TESTS PASSED\n");
    return 0;
}
