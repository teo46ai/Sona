#pragma once
// =============================================================================
//  RecoveryPolicy - decision algorithm of the Self-Healing Engine (no Qt, pure, deterministic, allocation free)
//
//  - An escalation layer ON TOP of the existing recovery paths; it does not replace them or add a second backoff.
//  - Only CERTAIN, measurable faults (H1..H5, see docs/SELF_HEALING_ENGINE_PLAN.md §2). General health
//    bits, silence, mute/PTT, static screen, low fps/bitrate, CPU/GPU, RTT, a stream without viewers are NOT inputs.
//  - Time: Input::nowNs (monotonic, steady). The wall clock is not used.
//  - An invalid input (valid=false) means "no evidence": neither fault nor healthy, the counter does not advance.
//  - Applying actions is the job of AppController::runHealing; this class only proposes.
//  - Verification is by real progress (callback age, UDP receive, encoded frames, decoded frames).
// =============================================================================

#include <array>
#include <cstddef>
#include <cstdint>

namespace healing {

constexpr int kMaxRx = 8;   // same as perf::kMaxRx (AppController checks with static_assert)

enum class Mode : uint8_t { Off = 0, Shadow = 1, Active = 2 };

enum class Phase : uint8_t { Inactive = 0, Healthy, Suspected, Verifying, Cooldown, Blocked };

enum class Fault : uint8_t { None = 0, AudioUnusable, AudioStall, UdpDead, EncoderFatal, DecoderStuck };
constexpr int kFaultCount = 6;

// Event kinds (no free text; the interface translates)
enum class Ev : uint8_t {
    None = 0, Suspected, Cleared, WouldAct, Acted, Success, Failed, Cancelled, Deferred, Blocked, Renewed, ModeChanged
};
enum class BlockWhy : uint8_t { None = 0, FailLimit, Budget, UserAction };

enum class ActKind : uint8_t {
    None = 0,
    RequestAudioRecovery,   // AudioEngine::requestDeviceRecovery → mevcut A-08 yolu
    ReconnectControl,       // ControlClient hata yolu → mevcut scheduleReconnect
    ArmEncoderToken,        // StreamSender::grantFatalReopen (used by the encoding thread only on a fatal error)
    Rewatch                 // dropWatch + watchStream (that stream only)
};

struct Action {
    ActKind kind = ActKind::None;
    Fault fault = Fault::None;
    uint32_t key = 0;   // Rewatch: user id of the broadcaster
};

struct RxIn {
    bool used = false, valid = false;
    uint32_t key = 0;    // watched broadcaster
    uint64_t id = 0;     // receiver object id (new receiver → delta bases reset)
    uint64_t bytes = 0, complete = 0, decoded = 0, keyReq = 0, decodeErr = 0, waitKey = 0;   // cumulative
};

struct Input {
    uint64_t nowNs = 0;
    uint64_t perfSeq = 0;      // PerfSnapshot::seq: the same seq does not count as a new sample (for perf derived fields)
    uint32_t gen = 0;          // adaptGen_: connection/stream session generation
    uint32_t audioEpoch = 0;   // increases when the user changes a device/setting (budget renewal)
    Mode mode = Mode::Shadow;

    // Audio (live, GUI thread; certain state)
    bool audioUp = false;                 // engine running ∧ context open
    bool devUsable = true, devLost = false, capOpen = false, playOpen = false;
    int64_t capAgeMs = -1, playAgeMs = -1;   // since the last callback; -1 unknown

    // Network (perf)
    bool netValid = false;
    bool connected = false, udpOk = false, userDisc = false, ownStream = false;
    bool udpRxValid = false, udpTxValid = false;
    double udpRxPps = 0, udpTxPps = 0;

    // Sender (perf + live)
    bool streaming = false, txValid = false;
    uint64_t encErrTotal = 0, framesEncTotal = 0, fatalRecTotal = 0;
    int encTokens = 0;

    // Receivers (perf)
    int nRx = 0;
    std::array<RxIn, kMaxRx> rx{};
};

// Event record (fixed size POD; no IP/user name/device name)
struct Event {
    uint64_t tNs = 0;
    Fault fault = Fault::None;
    Ev ev = Ev::None;
    BlockWhy why = BlockWhy::None;
    uint8_t attempt = 0;
    uint8_t slot = 0;          // receiver slot (H5); not an identity
    float measured = 0, threshold = 0;
    uint32_t durationMs = 0;   // Success/Failed: time from action to result
};

template <int N>
struct EventRing {
    std::array<Event, N> d{};
    int head = 0, n = 0;
    void push(const Event& x) { d[size_t(head)] = x; head = (head + 1) % N; if (n < N) ++n; }
    const Event& at(int i) const { return d[size_t((head - n + i + N * 2) % N)]; }   // 0 = oldest
};

struct Counters {
    uint64_t suspected = 0, cleared = 0, wouldAct = 0, acted = 0, success = 0, failed = 0, cancelled = 0,
             deferred = 0, blocked = 0, armed = 0, evals = 0;
    std::array<uint64_t, kFaultCount> actedBy{}, successBy{}, failedBy{};
};

struct Tuning {
    // Detection: only with new samples, at least span time and min samples
    uint64_t audioSpanNs = 2'000'000'000ull; int audioMinSamples = 3;
    int64_t stallAgeMs = 2000, healthyAgeMs = 500;
    uint64_t udpSpanNs = 15'000'000'000ull; int udpMinSamples = 4;
    uint64_t encSpanNs = 4'000'000'000ull; int encMinSamples = 3;
    uint64_t decSpanNs = 6'000'000'000ull; int decMinSamples = 3;
    // Verification windows
    uint64_t audioVerifyNs = 5'000'000'000ull, udpVerifyNs = 20'000'000'000ull,
             encVerifyNs = 3'000'000'000ull, decVerifyNs = 8'000'000'000ull;
    // Evidence gap: without a Bad for this long the suspicion drops
    uint64_t liveGapNs = 3'000'000'000ull, perfGapNs = 7'000'000'000ull;
    uint64_t stepGapNs = 3'000'000'000ull;   // if two steps are further apart than this (sleep/GUI freeze) durations reset
    // Stepped waiting / circuit breaker
    uint64_t cooldownBaseNs = 10'000'000'000ull;     // 10 s after success; ×3^failures after failure
    uint64_t shadowCooldownNs = 60'000'000'000ull;   // limit on repeating the same "would have" record in Shadow
    int failLimit = 2;
    uint64_t renewNs = 600'000'000'000ull;           // 10 min stable → budget renews
    int budgetMax = 3;                               // at most 3 actions in the renewNs window (all tracks)
};

struct StepResult {
    Action act;          // at most ONE action per step
    bool hold = false;   // The Adaptive Engine should not decide (while / right after H4 verification)
};

class State {
public:
    // Call on every slow tick (even without a new perf sample). The same perfSeq does not count for perf derived fields.
    StepResult step(const Input& in);

    // Call if the action could not be applied (API refused): counts as failure.
    void reportApplyFailed(Fault f, uint32_t key, uint64_t nowNs);

    Mode mode() const { return mode_; }
    Phase phase(Fault f) const { return tr_[size_t(f)].phase; }
    Phase rxPhase(int slot) const { return rxTr_[size_t(slot)].phase; }
    bool userActionRequired() const;
    uint64_t cooldownLeftNs(Fault f, uint64_t nowNs) const;
    const EventRing<32>& ring() const { return ring_; }
    const Counters& counters() const { return cnt_; }
    const Event& last() const { return last_; }
    const Tuning& tuning() const { return tune_; }
    void setTuning(const Tuning& t) { tune_ = t; }

private:
    enum class Cond : uint8_t { Skip = 0, Unknown, Ok, Bad, Defer };
    struct Track {
        Phase phase = Phase::Healthy;
        uint64_t sinceNs = 0, lastBadNs = 0, actionNs = 0, untilNs = 0, lastFailNs = 0, okSinceNs = 0;
        int samples = 0, failures = 0;
        bool expectGen = false;
        bool havePrev = false;
        uint32_t key = 0;
        uint64_t id = 0;
        std::array<uint64_t, 6> prev{};
        std::array<uint64_t, 2> base{};
        float lastMeasured = 0;
    };
    struct Spec {
        uint64_t spanNs, verifyNs, gapNs;
        int minSamples;
        bool useGen, useEpoch;
        bool canAct;          // false: like Shadow (record only) — the H4 Active path uses its own logic
        BlockWhy cannotWhy;   // Blocked reason when no action can be given (None = can)
    };

    void resetAll();
    Track* trackFor(Fault f, uint32_t key, int* slot);
    void failTrack(Track& t, Fault f, int slot, uint64_t now);
    void deactivate(Track& t, Fault f, int slot, uint64_t now);
    void record(Fault f, int slot, Ev ev, const Track& t, float measured, float thr, uint32_t durMs, BlockWhy why, uint64_t now);
    bool budgetOk(uint64_t now) const;
    void budgetUse(uint64_t now);
    void toCooldown(Track& t, uint64_t until) { t.phase = Phase::Cooldown; t.untilNs = until; }
    bool advance(Track& t, Fault f, int slot, Cond c, float measured, float thr, const Spec& sp, const Input& in,
                 bool gap, bool genChg, bool epochChg);
    void evalAudio(const Input& in, StepResult& r, bool gap, bool epochChg);
    void evalUdp(const Input& in, StepResult& r, bool newPerf, bool gap, bool genChg);
    void evalEncoder(const Input& in, StepResult& r, bool newPerf, bool gap, bool genChg);
    void evalDecoders(const Input& in, StepResult& r, bool newPerf, bool gap, bool genChg);

    Tuning tune_;
    Mode mode_ = Mode::Off;
    bool haveStep_ = false, havePerf_ = false, haveGen_ = false, haveEpoch_ = false;
    uint64_t lastStepNs_ = 0, lastSeq_ = 0, holdUntilNs_ = 0;
    uint32_t gen_ = 0, epoch_ = 0;
    std::array<Track, kFaultCount> tr_{};
    std::array<Track, kMaxRx> rxTr_{};
    std::array<uint64_t, 3> budget_{};   // last action times (0 = empty)
    EventRing<32> ring_;
    Counters cnt_;
    Event last_;
};

}  // namespace healing
