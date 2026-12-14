#pragma once
// =============================================================================
//  AdaptivePolicy - decision algorithm of the Adaptive Engine (no Qt, pure, deterministic, allocation free)
//
//  - Only proposes a TEMPORARY ceiling (bitrate kbps + FPS). StreamSender::adaptTick applies it; this class
//    touches no media parameter. The user's target is never exceeded, persistent settings do not change.
//  - Time: Input::nowNs (monotonic, steady). The wall clock is not used.
//  - Input validity: an MVal that is not Valid means "no evidence" (not counted as 0/normal).
//  - No action on a single bad sample; degrading needs ≥6 s of sustained evidence, upgrading ≥20 s of stable recovery.
//  - Ignored (deliberately NOT inputs): UI frame interval/FPS, UI stalls, memory trend, total system CPU,
//    GPU 3D, RTT, UDP ping loss, HealthSignals bits. See docs/ADAPTIVE_ENGINE_PLAN.md §4.
//  - Network congestion is adaptTick's job; the engine does not manage the network.
// =============================================================================

#include <array>
#include <cstdint>

#include "perf/PerfCollector.h"

namespace adaptive {

enum class Mode : uint8_t { Off = 0, Shadow = 1, Active = 2 };

enum class Phase : uint8_t { Off = 0, Idle, Warmup, Normal, Suspect, Limited, Probation };

// Reason codes (no free text; the interface translates)
enum class Reason : uint8_t {
    None = 0, Warmup, Insufficient, EncoderOverload, AudioPressure, GpuEncodeSaturation,
    Recovered, ApplyFailed, NewSession, ModeChanged
};

// Class of bottleneck evidence (per sample)
enum class Evidence : uint8_t { Unknown = 0, Good, Neutral, Bad };

enum class Action : uint8_t { None = 0, LevelDown, LevelUp, Failed, Reset, InsufficientOn, InsufficientOff };

// Level: 0 none · 1 bitrate 0.70× · 2 +FPS≤30 · 3 bitrate 0.50× + FPS≤30
constexpr int kMaxLevel = 3;

// Selected, Qt-free input. fromSnapshot() fills it from a PerfSnapshot.
struct Input {
    uint64_t seq = 0;       // snapshot order: the same seq does not count as a new sample
    uint64_t sampleNs = 0;  // snapshot time (PerfSnapshot::tNs)
    uint64_t nowNs = 0;     // now (steady ns)
    uint32_t gen = 0;       // session generation (stream + connection); all state resets when it changes
    Mode mode = Mode::Shadow;
    bool streaming = false;
    bool recoveryHold = false;   // Self-Healing recovery running: make no decision, keep the current ceiling
    int userKbps = 0, userFps = 0;     // user target (maxKbps_, cfg.fps)
    int senderCeilKbps = 0, senderCeilFps = 0;   // sender read-back (verification in Active mode)

    perf::MVal vtxActive, fpsTarget, encodeP95Us, droppedPerS, c2sP95Us, paceDelayP95Us;
    perf::MVal procCpuPct;     // Sona process, % of one core
    perf::MVal gpuEncodePct;   // sistem geneli GPU Encode motoru %
    perf::MVal audioActive, playOverPerS, capOverflowPerS, glitchPerS, dspBudgetPct;
};

// PerfSnapshot → Input (decision inputs only; UI/memory/RTT/ping loss are not taken)
inline Input fromSnapshot(const perf::PerfSnapshot& s) {
    Input in;
    in.seq = s.seq;
    in.sampleNs = s.tNs;
    in.vtxActive = s.vtx.active;
    in.fpsTarget = s.vtx.fpsTarget;
    in.encodeP95Us = s.vtx.encodeP95Us;
    in.droppedPerS = s.vtx.droppedPerS;
    in.c2sP95Us = s.vtx.c2sP95Us;
    in.paceDelayP95Us = s.vtx.paceDelayP95Us;
    in.procCpuPct = s.sys.procCpuPct;
    in.gpuEncodePct = s.sys.gpuSys[perf::kEngEncode];
    in.audioActive = s.audio.active;
    in.playOverPerS = s.audio.playOverPerS;
    in.capOverflowPerS = s.audio.capOverflowPerS;
    in.glitchPerS = s.audio.glitchPerS;
    in.dspBudgetPct = s.audio.dspBudgetPct;
    return in;
}

// Decision record (fixed size POD)
struct Decision {
    uint64_t tNs = 0;
    Action action = Action::None;
    Reason reason = Reason::None;
    uint8_t fromLevel = 0, toLevel = 0;
    uint8_t metric = 0;          // Metric
    float measured = 0, threshold = 0;
    uint16_t sustainedSec = 0;
    int ceilKbps = 0, ceilFps = 0;
};
enum Metric : uint8_t { MNone = 0, MEncodeP95, MDropped, MC2s, MPace, MGpuEnc, MAudioOver, MAudioGlitch, MAudioDsp };

template <int N>
struct DecisionRing {
    std::array<Decision, N> d{};
    int head = 0, n = 0;
    void push(const Decision& x) { d[size_t(head)] = x; head = (head + 1) % N; if (n < N) ++n; }
    const Decision& at(int i) const { return d[size_t((head - n + i + N * 2) % N)]; }   // 0 = oldest
};

struct Counters {
    uint64_t evals = 0, levelDowns = 0, levelUps = 0, failed = 0, insufficient = 0;
};

// Thresholds (degrade / upgrade SEPARATE: the upgrade threshold is 25% lower)
struct Tuning {
    double encodeBusyFrac = 0.85;    // encodeP95 / frame budget
    double hysteresis = 0.75;        // factor to count as good
    double dropFrac = 0.05;          // dropped frames/s / target fps
    double c2sFrac = 2.0;            // c2sP95 / budget
    double paceFrac = 1.0;           // paceDelayP95 / budget
    double gpuEncBusy = 90;          // %
    double procCpuHigh = 85;         // % (of one core); not enough by itself
    double dspHigh = 70;             // %
    uint64_t warmupNs = 5'000'000'000ull;
    int warmupSamples = 3;
    uint64_t downWindowNs = 8'000'000'000ull, downSpanNs = 6'000'000'000ull;
    int downMinSamples = 3;
    double downBadFrac = 0.8;
    uint64_t upBaseNs = 20'000'000'000ull, upMaxNs = 120'000'000'000ull;
    int upMinSamples = 8;
    double upGoodFrac = 0.8;
    uint64_t bitrateCooldownNs = 10'000'000'000ull, fpsCooldownNs = 30'000'000'000ull;
    uint64_t refluxNs = 60'000'000'000ull;       // a new drop within this time after a restore ⇒ restore wait ×2
    uint64_t maxSampleAgeNs = 3'000'000'000ull;
    double lvl1 = 0.70, lvl3 = 0.50;
    int fpsCap = 30;
    int failLimit = 2;
};

struct StepResult {
    bool changed = false;       // ceiling/level changed
    int ceilKbps = 0, ceilFps = 0;   // proposed ceiling (0 = none). NOT applied in Shadow.
    bool apply = false;         // Active and in effect: apply the ceiling to the sender
};

class State {
public:
    static constexpr int kWin = 128;   // enough for a 120 s restore wait at 1 Hz (~2 KB)

    // Call once per measurement/tick. The same seq again → not added to the window.
    StepResult step(const Input& in);

    Phase phase() const { return phase_; }
    int level() const { return level_; }
    int ceilKbps() const { return ceilKbps_; }
    int ceilFps() const { return ceilFps_; }
    bool insufficient() const { return insufficient_; }
    bool restorePending() const { return level_ > 0 && goodSinceNs_ != 0; }
    bool activeSuppressed() const { return suppressed_; }
    const DecisionRing<16>& ring() const { return ring_; }
    const Counters& counters() const { return cnt_; }
    const Decision& last() const { return last_; }
    const Tuning& tuning() const { return tune_; }
    void setTuning(const Tuning& t) { tune_ = t; }

    static Evidence classify(const Input& in, const Tuning& t, Reason* why, uint8_t* metric, float* measured, float* thr);

private:
    struct Sample { uint64_t tNs = 0; Evidence ev = Evidence::Unknown; };
    void reset(Reason why, const Input& in);
    void pushSample(uint64_t tNs, Evidence e);
    void setLevel(int to, Action a, Reason r, const Input& in, uint8_t metric, float measured, float thr, uint16_t sustainedSec);
    void computeCeil(const Input& in, int& kbps, int& fps) const;
    bool wantDown(const Input& in, uint64_t& sustainedNs) const;
    bool wantUp(const Input& in, uint64_t waitNs) const;

    Tuning tune_;
    Phase phase_ = Phase::Idle;
    Mode mode_ = Mode::Off;
    uint32_t gen_ = 0;
    bool haveGen_ = false;
    uint64_t lastSeq_ = 0, warmStartNs_ = 0;
    int warmSamples_ = 0;
    int level_ = 0, ceilKbps_ = 0, ceilFps_ = 0;
    uint64_t lastChangeNs_ = 0, lastRestoreNs_ = 0, goodSinceNs_ = 0, restoreWaitNs_ = 0;
    bool insufficient_ = false, suppressed_ = false;
    int failCount_ = 0, unknownRun_ = 0;
    // Active verification: waiting for the applied ceiling to be read back
    bool pendingVerify_ = false;
    uint64_t verifyAtNs_ = 0;
    int wantKbps_ = 0, wantFps_ = 0, prevLevelForVerify_ = 0;

    std::array<Sample, kWin> win_{};
    int wHead_ = 0, wN_ = 0;
    Reason lastReason_ = Reason::None;
    uint8_t lastMetric_ = 0;
    float lastMeasured_ = 0, lastThr_ = 0;
    DecisionRing<16> ring_;
    Counters cnt_;
    Decision last_;
};

}  // namespace adaptive
