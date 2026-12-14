// Self-Healing H1/H2 + REAL AudioEngine (miniaudio null backend: real device path, no sound card; does not touch microphone/speaker).
// Proofs: a device that cannot open (H1) and callbacks stopping without notice (H2) are fixed through the existing A-08 path and verified by REAL flow
// progress; 0 actions when healthy/muted/chosen microphone absent; no action in Shadow.
#include <chrono>
#include <cstdio>
#include <thread>

#include "audio/AudioEngine.h"
#include "audio/AudioMetrics.h"
#include "healing/RecoveryPolicy.h"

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

// same order as onSlowTick: first recoverDevices (A-08/A-12), then Self-Healing
struct Loop {
    AudioEngine& e;
    State st;
    Mode mode;
    int acts = 0;
    uint32_t epoch = 0;
    Loop(AudioEngine& eng, Mode m) : e(eng), mode(m) {}
    void tick() {
        e.recoverDevices();
        const auto h = e.deviceHealth();
        Input in;
        in.nowNs = audiometrics::nowNs();
        in.mode = mode;
        in.gen = 1;
        in.audioEpoch = epoch;
        in.audioUp = h.up;
        in.devUsable = h.usable;
        in.devLost = h.lost;
        in.capOpen = h.capOpen;
        in.playOpen = h.playOpen;
        in.capAgeMs = h.capAgeMs;
        in.playAgeMs = h.playAgeMs;
        const StepResult r = st.step(in);
        if (r.act.kind == ActKind::RequestAudioRecovery) {
            ++acts;
            e.requestDeviceRecovery();
        }
    }
    void run(int seconds, bool (*until)(Loop&) = nullptr) {
        for (int i = 0; i < seconds; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            tick();
            if (until && until(*this)) break;
        }
    }
};

static AudioEngine::Config baseCfg() {
    AudioEngine::Config c;
    c.echoCancel = false;
    c.noiseSuppression = false;
    c.inputDevice.clear();
    return c;
}

int main() {
    AudioEngine::useNullBackendForTesting(true);

    // H1: the microphone that should open did not, A-08 not involved → Active: one action, verified by real flow
    {
        AudioEngine e;
        e.failOpensForTesting(1);   // only microphone opening fails
        std::string err;
        CHECK(e.start(baseCfg(), &err), "could not start: %s", err.c_str());
        auto h = e.deviceHealth();
        CHECK(h.up && !h.usable && !h.lost && !h.capOpen && h.playOpen, "initial state not as expected");
        Loop lp(e, Mode::Active);
        lp.run(20, [](Loop& l) { return l.st.counters().success >= 1; });
        h = e.deviceHealth();
        CHECK(lp.acts == 1, "intervention count %d", lp.acts);
        CHECK(lp.st.counters().success == 1 && lp.st.counters().failed == 0, "success %llu failed %llu",
              (unsigned long long)lp.st.counters().success, (unsigned long long)lp.st.counters().failed);
        CHECK(h.usable && h.capOpen && h.capAgeMs >= 0 && h.capAgeMs < 500, "capture does not advance after recovery (age %lld)", (long long)h.capAgeMs);
        e.resetMetrics();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(e.metrics().capture.count > 5, "no callback from the recovered microphone");
        e.stop();
    }
    // H1 Shadow: same fault, NO action (only a "would have done" record)
    {
        AudioEngine e;
        e.failOpensForTesting(1);
        CHECK(e.start(baseCfg(), nullptr), "could not start");
        Loop lp(e, Mode::Shadow);
        lp.run(8);
        CHECK(lp.acts == 0, "intervention in Shadow mode");
        CHECK(lp.st.counters().wouldAct >= 1, "no Shadow record");
        CHECK(!e.deviceHealth().usable, "Shadow changed the device");
        e.stop();
    }
    // H2: device open, callbacks stopped without notice → the A-08 path reopens (test: reopening removes the stall)
    {
        AudioEngine e;
        CHECK(e.start(baseCfg(), nullptr), "could not start");
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        Loop lp(e, Mode::Active);
        lp.run(3);
        CHECK(lp.acts == 0, "intervention on a healthy engine");
        e.stallCallbacksForTesting(true);
        lp.run(25, [](Loop& l) { return l.st.counters().success >= 1; });
        const auto h = e.deviceHealth();
        CHECK(lp.acts == 1 && lp.st.counters().successBy[size_t(Fault::AudioStall)] == 1, "H2 intervention %d success %llu", lp.acts,
              (unsigned long long)lp.st.counters().successBy[size_t(Fault::AudioStall)]);
        CHECK(h.usable && h.capAgeMs < 500 && h.playAgeMs < 500, "no flow after recovery (%lld/%lld)", (long long)h.capAgeMs, (long long)h.playAgeMs);
        e.stop();
    }
    // False positive: a muted microphone / silence does not stop device callbacks → 0 actions
    {
        AudioEngine e;
        CHECK(e.start(baseCfg(), nullptr), "could not start");
        e.setMuted(true);
        Loop lp(e, Mode::Active);
        lp.run(12);
        CHECK(lp.acts == 0 && lp.st.counters().suspected == 0, "intervention/suspicion on a muted engine");
        e.stop();
    }
    // False positive: the microphone chosen by name is unplugged (capture deliberately off) → not H1, no other microphone is opened either
    {
        const auto names = AudioEngine::inputDevices();
        if (!names.empty()) {
            AudioEngine::hideNamedDevicesForTesting(true);
            AudioEngine e;
            auto c = baseCfg();
            c.inputDevice = names.front();
            CHECK(e.start(c, nullptr), "could not start");
            const auto h0 = e.deviceHealth();
            CHECK(!h0.capOpen && h0.fallbackIn && h0.usable, "state not as expected while the selected microphone is missing");
            Loop lp(e, Mode::Active);
            lp.run(10);
            CHECK(lp.acts == 0 && lp.st.counters().suspected == 0, "intervention/suspicion while the selected microphone is missing");
            CHECK(!e.deviceHealth().capOpen, "another microphone was opened");
            e.stop();
            AudioEngine::hideNamedDevicesForTesting(false);
        } else {
            std::printf("  (no named device on the null backend: selected-microphone-missing scenario skipped)\n");
        }
    }

    AudioEngine::useNullBackendForTesting(false);
    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL SELF-HEALING AUDIO INTEGRATION TESTS PASSED\n");
    return 0;
}
