// Self-Healing Engine decision algorithm: no Qt, synthetic time series, fake monotonic clock
#include <chrono>
#include <cstdio>

#include "healing/RecoveryPolicy.h"

using namespace healing;

static int g_fail = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

constexpr uint64_t S = 1'000'000'000ull;

struct Sim {
    State st;
    uint64_t now = 1000 * S, seq = 1;
    int tickN = 0;
    Input in;
    int acts[8] = {};
    bool hold = false;
    uint32_t rewatchKey = 0;

    explicit Sim(Mode m = Mode::Active) {
        in.mode = m;
        in.gen = 1;
        in.audioUp = in.devUsable = in.capOpen = in.playOpen = true;
        in.capAgeMs = in.playAgeMs = 8;
        in.netValid = in.connected = in.udpOk = in.udpRxValid = in.udpTxValid = true;
        in.udpRxPps = in.udpTxPps = 20;
        in.txValid = true;
    }
    StepResult tick(int dtMs = 1000) {
        now += uint64_t(dtMs) * 1'000'000ull;
        ++tickN;
        if (tickN % 2 == 0) ++seq;   // panel closed: a new perf sample every ~2 s
        in.nowNs = now;
        in.perfSeq = seq;
        const StepResult r = st.step(in);
        acts[int(r.act.kind)]++;
        hold = r.hold;
        if (r.act.kind == ActKind::Rewatch) rewatchKey = r.act.key;
        if (r.act.kind == ActKind::ArmEncoderToken) in.encTokens = 1;   // AppController uygular
        return r;
    }
    void run(int n) { for (int i = 0; i < n; ++i) tick(); }
    int count(ActKind k) const { return acts[int(k)]; }
    int total() const { int t = 0; for (int i = 1; i < 8; ++i) t += acts[i]; return t; }
    void audioOk() { in.devUsable = true; in.devLost = false; in.capAgeMs = in.playAgeMs = 8; }
    // viewer: counter increase in one tick
    void rxTick(bool data, bool decode, bool keyReq) {
        RxIn& x = in.rx[0];
        x.used = x.valid = true;
        if (data) { x.bytes += 5000; x.complete += 1; }
        if (decode) x.decoded += 1;
        if (keyReq) { x.keyReq += 1; x.waitKey += 1; }
        in.nRx = 1;
    }
};

static void testHealthyLong() {
    Sim s;
    s.in.streaming = true;
    s.in.encTokens = 1;
    s.in.nRx = 1;
    s.in.rx[0].key = 7; s.in.rx[0].id = 1;
    for (int i = 0; i < 3000; ++i) {
        s.in.framesEncTotal += 30;
        s.rxTick(true, true, false);
        s.tick();
    }
    CHECK(s.total() == 0);
    CHECK(s.st.counters().suspected == 0);
    CHECK(s.st.counters().acted == 0);
    CHECK(!s.st.userActionRequired());
}

static void testAudioUnusable() {
    {   // single transient sample
        Sim s;
        s.run(3);
        s.in.devUsable = false;
        s.tick();
        s.audioOk();
        s.run(10);
        CHECK(s.total() == 0);
        CHECK(s.st.counters().suspected == 1 && s.st.counters().cleared == 1);
    }
    {   // sustained: action + success with real progress
        Sim s;
        s.run(3);
        s.in.devUsable = false;
        s.run(2);
        CHECK(s.total() == 0);
        s.tick();
        CHECK(s.count(ActKind::RequestAudioRecovery) == 1);
        CHECK(s.st.phase(Fault::AudioUnusable) == Phase::Verifying);
        s.run(1);
        CHECK(s.st.phase(Fault::AudioUnusable) == Phase::Verifying);   // no progress yet
        s.audioOk();
        s.tick();
        CHECK(s.st.counters().success == 1);
        CHECK(s.st.phase(Fault::AudioUnusable) == Phase::Cooldown);
        CHECK(s.total() == 1);
    }
    {   // Shadow: no action, a "would have done" record
        Sim s(Mode::Shadow);
        s.run(3);
        s.in.devUsable = false;
        s.run(30);
        CHECK(s.total() == 0);
        CHECK(s.st.counters().wouldAct >= 1);
        CHECK(s.st.counters().acted == 0);
    }
    {   // A-08 already involved (devLost) → no action
        Sim s;
        s.run(3);
        s.in.devUsable = false; s.in.devLost = true;
        s.run(60);
        CHECK(s.total() == 0);
    }
    {   // continuous failure: at most 2 attempts, then Blocked; the circuit breaker stops only healing
        Sim s;
        s.run(3);
        s.in.devUsable = false;
        s.run(2000);
        CHECK(s.count(ActKind::RequestAudioRecovery) == 2);
        CHECK(s.st.phase(Fault::AudioUnusable) == Phase::Blocked);
        CHECK(s.st.userActionRequired());
        CHECK(s.st.counters().failed == 2 && s.st.counters().blocked == 1);
        // user changed the device (epoch) → budget renewed
        s.audioOk();
        s.in.audioEpoch++;
        s.tick();
        CHECK(s.st.phase(Fault::AudioUnusable) == Phase::Healthy);
        CHECK(!s.st.userActionRequired());
    }
    {   // engine off (by the user): no trace
        Sim s;
        s.run(3);
        s.in.audioUp = false; s.in.devUsable = false;
        s.run(60);
        CHECK(s.total() == 0 && s.st.counters().suspected == 0);
    }
}

static void testAudioStall() {
    {
        Sim s;
        s.run(3);
        s.in.playAgeMs = 5000;
        s.run(2);
        CHECK(s.total() == 0);
        s.tick();
        CHECK(s.count(ActKind::RequestAudioRecovery) == 1);
        s.audioOk();
        s.tick();
        CHECK(s.st.counters().successBy[size_t(Fault::AudioStall)] == 1);
    }
    {   // age under the threshold (1.9 s) → not a fault
        Sim s;
        s.run(3);
        s.in.capAgeMs = 1900; s.in.playAgeMs = 1900;
        s.run(60);
        CHECK(s.total() == 0 && s.st.counters().suspected == 0);
    }
    {   // chosen microphone absent (capOpen=false, fallbackIn) → capture age irrelevant, no action
        Sim s;
        s.run(3);
        s.in.capOpen = false; s.in.capAgeMs = 99999;
        s.run(60);
        CHECK(s.total() == 0);
    }
    {   // return from sleep: a long step gap resets suspicion
        Sim s;
        s.run(3);
        s.in.playAgeMs = 9000;
        s.run(2);
        s.tick(20000);   // 20 sn atlama
        s.audioOk();
        s.run(5);
        CHECK(s.total() == 0);
    }
}

static void testUdp() {
    {   // TCP alive, UDP dead
        Sim s;
        s.run(4);
        s.in.udpRxPps = 0;
        s.run(14);
        CHECK(s.total() == 0);
        s.run(8);
        CHECK(s.count(ActKind::ReconnectControl) == 1);
        // AppController: teardownSession → gen rises, connection drops, then returns
        s.in.gen++;
        s.in.connected = false; s.in.udpOk = false;
        s.run(4);
        s.in.connected = true; s.in.udpOk = true; s.in.udpRxPps = 18;
        s.run(4);
        CHECK(s.st.counters().successBy[size_t(Fault::UdpDead)] == 1);
        CHECK(s.st.counters().failed == 0);
        CHECK(s.count(ActKind::ReconnectControl) == 1);
    }
    {   // server unreachable: could not connect within verification time → Deferred, not a failure
        Sim s;
        s.run(4);
        s.in.udpRxPps = 0;
        s.run(22);
        CHECK(s.count(ActKind::ReconnectControl) == 1);
        s.in.gen++;
        s.in.connected = false; s.in.udpOk = false;
        s.run(40);
        CHECK(s.st.counters().deferred == 1);
        CHECK(s.st.counters().failed == 0);
        CHECK(s.count(ActKind::ReconnectControl) == 1);
    }
    {   // own stream active → no action, tell the user
        Sim s;
        s.in.ownStream = true;
        s.run(4);
        s.in.udpRxPps = 0;
        s.run(60);
        CHECK(s.total() == 0);
        CHECK(s.st.userActionRequired());
    }
    {   // user disconnected / not connected / UDP unconfirmed: nothing
        Sim s;
        s.in.userDisc = true;
        s.in.udpRxPps = 0;
        s.run(80);
        Sim s2;
        s2.in.connected = false; s2.in.udpRxPps = 0;
        s2.run(80);
        Sim s3;
        s3.in.udpOk = false; s3.in.udpRxPps = 0;
        s3.run(80);
        CHECK(s.total() == 0 && s2.total() == 0 && s3.total() == 0);
    }
    {   // invalid measurement / same seq repeated → no evidence
        Sim s;
        s.in.udpRxPps = 0;
        s.in.netValid = false;
        s.run(80);
        CHECK(s.total() == 0);
        Sim t;
        t.run(4);
        t.in.udpRxPps = 0;
        for (int i = 0; i < 80; ++i) {   // seq constant: no perf sample
            t.now += S; t.in.nowNs = t.now; t.in.perfSeq = t.seq;
            auto r = t.st.step(t.in);
            CHECK(r.act.kind == ActKind::None);
        }
    }
}

static void testEncoder() {
    {   // Active: the token is prepared, verified once consumed
        Sim s;
        s.in.streaming = true;
        s.run(2);
        CHECK(s.count(ActKind::ArmEncoderToken) == 1);
        s.in.encTokens = 1;
        s.run(5);
        CHECK(s.count(ActKind::ArmEncoderToken) == 1);   // no re-preparing
        s.in.fatalRecTotal = 1; s.in.encTokens = 0;
        s.tick();
        CHECK(s.st.phase(Fault::EncoderFatal) == Phase::Verifying);
        CHECK(s.hold);   // Adaptive beklemeli
        s.in.framesEncTotal += 30;
        s.tick();
        CHECK(s.st.counters().successBy[size_t(Fault::EncoderFatal)] == 1);
        s.run(15);
        CHECK(s.count(ActKind::ArmEncoderToken) == 2);   // ready again after cooldown
        CHECK(!s.hold);
    }
    {   // no progress → failure
        Sim s;
        s.in.streaming = true;
        s.run(2);
        s.in.encTokens = 1; s.in.fatalRecTotal = 1;
        s.run(6);
        CHECK(s.st.counters().failed == 1);
    }
    {   // stream ends / new stream generation → cancel, not counted as failure
        Sim s;
        s.in.streaming = true;
        s.run(2);
        s.in.fatalRecTotal = 1;
        s.tick();
        CHECK(s.st.phase(Fault::EncoderFatal) == Phase::Verifying);
        s.in.streaming = false;
        s.tick();
        CHECK(s.st.counters().cancelled == 1 && s.st.counters().failed == 0);
    }
    {   // Shadow: errors rise, no frames → record only; no token
        Sim s(Mode::Shadow);
        s.in.streaming = true;
        s.run(3);
        for (int i = 0; i < 20; ++i) { s.in.encErrTotal += 5; s.tick(); }
        CHECK(s.total() == 0);
        CHECK(s.st.counters().wouldAct >= 1);
    }
    {   // no stream → nothing
        Sim s;
        s.run(200);
        CHECK(s.count(ActKind::ArmEncoderToken) == 0);
    }
    {   // HC-3: if the stream ends after a successful recovery the post action wait (hold) does not leak into the new stream
        Sim s;
        s.in.streaming = true;
        s.run(2);
        s.in.encTokens = 1; s.in.fatalRecTotal = 1; s.in.encTokens = 0;
        s.tick();
        s.in.framesEncTotal += 30;
        s.tick();
        CHECK(s.st.counters().successBy[size_t(Fault::EncoderFatal)] == 1);
        CHECK(s.hold);   // 5 s wait in progress
        s.in.streaming = false;
        s.tick();
        CHECK(!s.hold);
    }
}

static void testDecoder() {
    {   // data arrives, no frames come out, decoder asks for IDR → re-watch
        Sim s;
        s.in.rx[0].key = 7; s.in.rx[0].id = 1;
        s.run(2);
        for (int i = 0; i < 4; ++i) { s.rxTick(true, true, false); s.tick(); }
        CHECK(s.total() == 0);
        for (int i = 0; i < 14; ++i) { s.rxTick(true, false, true); s.tick(); }
        CHECK(s.count(ActKind::Rewatch) == 1 && s.rewatchKey == 7);
        // new receiver object, frames come out
        RxIn& x = s.in.rx[0];
        x.id = 2; x.bytes = 0; x.complete = 0; x.decoded = 0; x.keyReq = 0; x.waitKey = 0;
        for (int i = 0; i < 6; ++i) { s.rxTick(true, true, false); s.tick(); }
        CHECK(s.st.counters().successBy[size_t(Fault::DecoderStuck)] == 1);
        CHECK(s.count(ActKind::Rewatch) == 1);
    }
    {   // healthy decoder without data / static screen
        Sim s;
        s.in.rx[0].key = 7; s.in.rx[0].id = 1;
        for (int i = 0; i < 200; ++i) { s.rxTick(false, false, false); s.tick(); }
        CHECK(s.total() == 0 && s.st.counters().suspected == 0);
    }
    {   // data arrives, no frames but no IDR request (keyReq 0) → not enough evidence
        Sim s;
        s.in.rx[0].key = 7; s.in.rx[0].id = 1;
        for (int i = 0; i < 100; ++i) { s.rxTick(true, false, false); s.tick(); }
        CHECK(s.total() == 0);
    }
    {   // Shadow: no action
        Sim s(Mode::Shadow);
        s.in.rx[0].key = 7; s.in.rx[0].id = 1;
        for (int i = 0; i < 40; ++i) { s.rxTick(true, false, true); s.tick(); }
        CHECK(s.total() == 0 && s.st.counters().wouldAct >= 1);
    }
    {   // stream no longer watched (no receiver) → cancel
        Sim s;
        s.in.rx[0].key = 7; s.in.rx[0].id = 1;
        for (int i = 0; i < 20 && s.count(ActKind::Rewatch) == 0; ++i) { s.rxTick(true, false, true); s.tick(); }
        CHECK(s.count(ActKind::Rewatch) == 1);
        s.in.nRx = 0;
        s.run(2);
        CHECK(s.st.counters().cancelled == 1 && s.st.counters().failed == 0);
    }
    {   // HC-2: starting/ending your own stream during verification (generation increase) does not cancel receiver verification
        Sim s;
        s.in.rx[0].key = 7; s.in.rx[0].id = 1;
        s.run(2);
        for (int i = 0; i < 20 && s.count(ActKind::Rewatch) == 0; ++i) { s.rxTick(true, false, true); s.tick(); }
        CHECK(s.count(ActKind::Rewatch) == 1);
        s.in.gen++;   // user started their own stream
        RxIn& x = s.in.rx[0];
        x.id = 2; x.bytes = 0; x.complete = 0; x.decoded = 0; x.keyReq = 0; x.waitKey = 0;
        for (int i = 0; i < 6; ++i) { s.rxTick(true, true, false); s.tick(); }
        CHECK(s.st.counters().successBy[size_t(Fault::DecoderStuck)] == 1);
        CHECK(s.st.counters().cancelled == 0 && s.st.counters().failed == 0);
    }
}

static void testBudgetAndModes() {
    {   // at most 3 actions in 10 min
        Sim s;
        s.run(3);
        int cycles = 0;
        for (; cycles < 6; ++cycles) {
            s.in.devUsable = false;
            s.run(4);
            s.audioOk();
            s.run(14);   // success + cooldown
        }
        CHECK(s.count(ActKind::RequestAudioRecovery) == 3);
        CHECK(s.st.phase(Fault::AudioUnusable) == Phase::Blocked);
        CHECK(s.st.last().why == BlockWhy::Budget || s.st.counters().blocked >= 1);
    }
    {   // mode: Off → no work
        Sim s(Mode::Off);
        s.in.devUsable = false; s.in.udpRxPps = 0; s.in.streaming = true;
        s.run(300);
        CHECK(s.total() == 0 && s.st.counters().suspected == 0);
    }
    {   // Active → Shadow resets the pending verification, then no action
        Sim s;
        s.run(3);
        s.in.devUsable = false;
        s.run(3);
        CHECK(s.count(ActKind::RequestAudioRecovery) == 1);
        s.in.mode = Mode::Shadow;
        s.run(30);
        CHECK(s.count(ActKind::RequestAudioRecovery) == 1);
        CHECK(s.st.phase(Fault::AudioUnusable) != Phase::Verifying);
    }
}

static void testCost() {
    Sim s;
    s.in.streaming = true;
    s.in.encTokens = 1;
    s.in.rx[0].key = 7; s.in.rx[0].id = 1;
    constexpr int N = 200000;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) {
        s.in.framesEncTotal += 30;
        s.rxTick(true, true, false);
        s.tick();
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double us = std::chrono::duration<double, std::micro>(t1 - t0).count() / N;
    std::printf("step() mean %.3f us (%zu bytes of state)\n", us, sizeof(State));
    CHECK(us < 100.0);
    CHECK(sizeof(State) < 16 * 1024);
    CHECK(s.total() == 0);
}

int main() {
    testHealthyLong();
    testAudioUnusable();
    testAudioStall();
    testUdp();
    testEncoder();
    testDecoder();
    testBudgetAndModes();
    testCost();
    if (g_fail == 0) std::printf("ALL RECOVERY POLICY TESTS PASSED\n");
    else std::printf("%d FAILURES\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
