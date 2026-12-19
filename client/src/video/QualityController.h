#pragma once
// Stream quality controller: the bitrate decision of StreamSender::adaptTick. PURE logic (no Qt/FFmpeg):
// time is passed in, testable. adaptTick stays the ONLY owner of the bitrate/FPS decision; this class only
// answers "what should the target kbps be". Adaptive Engine ceiling and FPS decision are applied in adaptTick.
//
// Why it changed (docs/MEDIA_QUALITY_EXPERIENCE_PLAN.md §A): the old rule cut ×0.70/×0.85 on the worst SINGLE feedback sample,
// increased only +6%/s after 6 s, had a floor of 700 kbps; the viewer's real receive rate was not used.
// Fake signals (rare frames, the sender's own pacer wait, a single loss event) could drop the stream to the floor.
//
// Modes:
//   QualityFirst (default): drop = PERSISTENCE (≥3 of the last 5 samples bad) + CAPACITY EVIDENCE (the viewer's receive rate
//       clearly below what is sent, or rising delay). The target drops to the measured receive rate (×0.9); floor 25% of the user's
//       target, 700 kbps if evidence lasts ≥10 s. Recovery: after 3 clean samples jump to the last good value, then +15%/s.
//   Fixed: the target NEVER drops (FEC/NACK/pacer/queue protections work outside); inadequacy is only reported.
//   Balanced: the old multiplicative algorithm (with valid samples only).
#include <algorithm>
#include <cstdint>
#include <vector>

namespace quality {

enum class Mode : int { QualityFirst = 0, Fixed = 1, Balanced = 2 };

// Reason of the limit (Performance Monitor + toast text)
enum class Reason : int { None = 0, NetworkLoss = 1, NetworkDelay = 2, ViewerCapacity = 3 };

struct Sample {
    uint32_t viewer = 0;
    int lossPermille = 0;     // persistent loss (‰); 0 = no evidence
    int rxKbps = 0;           // receive rate of the viewer in the last window
    int rawPermille = 0;
    int queueDelayMs = 0;     // delay with the sender's own pacer wait REMOVED
    int64_t ageMs = 0;        // sample age
};

struct Input {
    int64_t nowMs = 0;
    int userKbps = 0;         // the target the user chose
    int sentKbps = 0;         // actual encoder output (last window); 0 = unknown
    std::vector<Sample> samples;
};

struct Output {
    int targetKbps = 0;
    Reason reason = Reason::None;   // reason of the current limit (None = no limit)
    bool insufficient = false;      // In Fixed mode: the link does not carry the target (target not lowered)
    int validViewers = 0;           // number of samples of valid age
    int weakViewers = 0;
};

class Controller {
public:
    static constexpr int kHardFloorKbps = 700;
    static constexpr int64_t kMaxAgeMs = 3000;       // older samples are ignored
    static constexpr int kWindow = 5;                // persistence window (ticks)
    static constexpr int kNeedBad = 3;               // minimum bad ticks in the window
    static constexpr int kHeavyLossPermille = 50;    // loss above this, sustained, cuts without other evidence
    static constexpr int kCleanToRecover = 3;
    static constexpr int kSoftFloorPct = 25;
    static constexpr int kHardFloorAfterTicks = 10;  // allow the hard floor if evidence lasts at the soft floor

    void reset(int userKbps) {
        target_ = userKbps;
        window_ = 0;
        heavyWindow_ = 0;
        windowN_ = 0;
        clean_ = 0;
        lastGood_ = 0;
        floorTicks_ = 0;
        lastDecreaseMs_ = INT64_MIN / 2;
        reason_ = Reason::None;
    }
    // A target applied outside (e.g. after the Adaptive Engine ceiling) becomes the decision base
    void sync(int appliedKbps) { if (appliedKbps > 0) target_ = appliedKbps; }
    void setMode(Mode m) { mode_ = m; }
    Mode mode() const { return mode_; }
    int target() const { return target_; }
    Reason reason() const { return reason_; }

    Output step(const Input& in) {
        Output o;
        if (in.userKbps != user_) { user_ = in.userKbps; if (target_ > user_ || target_ == 0) target_ = user_; }
        // valid samples
        std::vector<const Sample*> v;
        for (const auto& s : in.samples)
            if (s.ageMs <= kMaxAgeMs) v.push_back(&s);
        o.validViewers = int(v.size());

        // bad/severe/evidence per viewer
        int bad = 0, severe = 0, evidence = 0, delayBad = 0, heavy = 0;
        const bool sentKnown = in.sentKbps > 0;
        // static content: the encoder produces far below the target -> little data is NOT capacity evidence
        const bool sparse = sentKnown && in.sentKbps < target_ * 40 / 100;
        for (const Sample* s : v) {
            const bool lossBad = s->lossPermille > 25;
            const bool dBad = s->queueDelayMs > 70;
            const bool lossSev = s->lossPermille > 80, dSev = s->queueDelayMs > 200;
            const bool rxShort = sentKnown && !sparse && s->rxKbps > 0 && s->rxKbps < in.sentKbps * 80 / 100;
            if (lossBad || dBad) ++bad;
            if (lossSev || dSev) ++severe;
            if (dBad) ++delayBad;
            if (s->lossPermille > kHeavyLossPermille && !sparse) ++heavy;
            // capacity evidence: the viewer receives clearly less than sent OR (loss+delay together, not sparse)
            if ((lossBad || dBad) && (rxShort || (lossBad && dBad && !sparse))) ++evidence;
        }
        o.weakViewers = bad;
        const bool anyBad = bad > 0;

        if (mode_ == Mode::Balanced) return stepBalanced(in, o, v);

        // persistence window (bit mask, last kWindow ticks)
        window_ = ((window_ << 1) | (anyBad && evidence > 0 ? 1u : 0u)) & ((1u << kWindow) - 1);
        if (windowN_ < kWindow) ++windowN_;
        const int badTicks = popcount(window_);
        const bool persistent = badTicks >= kNeedBad;
        // severe collapse: two CONSECUTIVE bad samples with evidence suffice (a stray fake spike does not cut)
        const bool sevPersist = severe > 0 && evidence > 0 && (window_ & 3u) == 3u;
        // Sustained heavy loss is reason enough on its own: a link losing 10% still delivers 90% of what is sent, so the
        // reception-rate evidence above never appears. Such a cut stops at the soft floor (random loss does not shrink with rate).
        heavyWindow_ = ((heavyWindow_ << 1) | (heavy > 0 ? 1u : 0u)) & ((1u << kWindow) - 1);
        const bool capacityCut = anyBad && evidence > 0 && (persistent || sevPersist);
        const bool lossCut = heavy > 0 && popcount(heavyWindow_) >= kNeedBad;

        const int userK = std::max(in.userKbps, kHardFloorKbps);
        const int softFloor = std::max(kHardFloorKbps, userK * kSoftFloorPct / 100);
        int floorK = softFloor;
        // with a healthy viewer present a single weak viewer cannot lower the stream by more than half
        if (o.validViewers > bad && bad > 0) floorK = std::max(floorK, userK / 2);

        if (capacityCut || lossCut) {
            clean_ = 0;
            // measured receive rate (weakest viewer with evidence)
            int rxMin = 0;
            for (const Sample* s : v)
                if (s->rxKbps > 0 && (s->lossPermille > 25 || s->queueDelayMs > 70)) rxMin = rxMin ? std::min(rxMin, s->rxKbps) : s->rxKbps;
            o.reason = severe > 0 && delayBad == 0 ? Reason::NetworkLoss
                       : delayBad > 0 ? Reason::NetworkDelay : Reason::ViewerCapacity;
            if (!capacityCut && delayBad == 0) o.reason = Reason::NetworkLoss;
            if (rxMin > 0 && in.sentKbps > 0 && rxMin < in.sentKbps * 80 / 100) o.reason = Reason::ViewerCapacity;
            if (mode_ == Mode::Fixed) {
                o.insufficient = true;
                reason_ = o.reason;
                o.targetKbps = target_;
                return o;
            }
            if (in.nowMs - lastDecreaseMs_ >= 1500) {
                int t = target_ * (severe > 0 ? 70 : 85) / 100;
                if (rxMin > 0) t = std::min(t, std::max(rxMin * 9 / 10, 1));
                // no hard floor while a healthy viewer exists (a weak viewer cannot pull everyone to the floor)
                const bool shielded = o.validViewers > bad;
                const int lim = (capacityCut && !shielded && floorTicks_ >= kHardFloorAfterTicks) ? kHardFloorKbps : floorK;
                if (t <= lim) { t = lim; ++floorTicks_; } else floorTicks_ = 0;
                if (rxMin > 0) lastGood_ = std::max(lastGood_, std::min(userK, rxMin * 95 / 100));
                target_ = std::max(std::min(t, target_), kHardFloorKbps);
                lastDecreaseMs_ = in.nowMs;
            }
            reason_ = o.reason;
        } else if (!anyBad) {
            ++clean_;
            floorTicks_ = 0;
            if (target_ < userK) {
                if (clean_ >= kCleanToRecover && in.nowMs - lastDecreaseMs_ >= 3000) {
                    if (lastGood_ > target_) { target_ = std::min(userK, lastGood_); lastGood_ = 0; }
                    else target_ = std::min(userK, std::max(target_ + 200, target_ * 115 / 100));
                }
            }
            if (target_ >= userK) { target_ = userK; reason_ = Reason::None; }
        } else {
            clean_ = 0;   // bad but without evidence/persistence: wait, do not cut
        }
        o.targetKbps = target_;
        if (o.reason == Reason::None) o.reason = target_ < userK ? reason_ : Reason::None;
        return o;
    }

private:
    static int popcount(unsigned x) { int c = 0; while (x) { c += int(x & 1u); x >>= 1; } return c; }

    // Old algorithm (with valid samples only). Thresholds unchanged.
    Output stepBalanced(const Input& in, Output o, const std::vector<const Sample*>& v) {
        int worst = 0, worstDelay = 0;
        for (const Sample* s : v) { worst = std::max(worst, s->lossPermille); worstDelay = std::max(worstDelay, s->queueDelayMs); }
        const bool recentDecrease = in.nowMs - lastDecreaseMs_ < 1500;
        int t = target_;
        if (worst > 80 || worstDelay > 200) {
            if (!recentDecrease) { t = t * 70 / 100; lastDecreaseMs_ = in.nowMs; o.reason = worstDelay > 200 ? Reason::NetworkDelay : Reason::NetworkLoss; }
        } else if (worst > 25 || worstDelay > 70) {
            if (!recentDecrease) { t = t * 85 / 100; lastDecreaseMs_ = in.nowMs; o.reason = worstDelay > 70 ? Reason::NetworkDelay : Reason::NetworkLoss; }
        } else if (worst < 8 && worstDelay < 25 && in.nowMs - lastDecreaseMs_ > 6000) {
            t = t * 106 / 100;
        }
        const int userK = std::max(in.userKbps, kHardFloorKbps);
        target_ = std::clamp(t, std::min(kHardFloorKbps, userK), userK);
        if (o.reason != Reason::None) reason_ = o.reason;
        if (target_ >= userK) reason_ = Reason::None;
        o.targetKbps = target_;
        if (o.reason == Reason::None && target_ < userK) o.reason = reason_;
        return o;
    }

    Mode mode_ = Mode::QualityFirst;
    int user_ = 0;
    int target_ = 0;
    unsigned window_ = 0;
    unsigned heavyWindow_ = 0;
    int windowN_ = 0;
    int clean_ = 0;
    int lastGood_ = 0;
    int floorTicks_ = 0;
    int64_t lastDecreaseMs_ = INT64_MIN / 2;
    Reason reason_ = Reason::None;
};

}  // namespace quality
