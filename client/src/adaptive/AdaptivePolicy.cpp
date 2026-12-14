#include "adaptive/AdaptivePolicy.h"

#include <algorithm>

namespace adaptive {

using perf::MState;
using perf::MVal;

namespace {
bool validPos(const MVal& m) { return m.valid() && m.v > 0; }
}  // namespace

// ---------------------------------------------------------------- evidence classification
Evidence State::classify(const Input& in, const Tuning& t, Reason* why, uint8_t* metric, float* measured, float* thr) {
    if (why) *why = Reason::None;
    if (metric) *metric = MNone;
    if (!in.streaming || !in.vtxActive.valid() || in.vtxActive.v < 0.5) return Evidence::Unknown;
    if (!validPos(in.fpsTarget) || !in.encodeP95Us.valid()) return Evidence::Unknown;   // no samples on a static screen ⇒ no evidence
    const double budget = 1e6 / in.fpsTarget.v;
    const double encFrac = in.encodeP95Us.v / budget;
    const double fps = in.fpsTarget.v;

    auto bad = [&](Reason r, Metric m, double meas, double th) {
        if (why) *why = r;
        if (metric) *metric = m;
        if (measured) *measured = float(meas);
        if (thr) *thr = float(th);
        return Evidence::Bad;
    };

    const bool encHigh = encFrac > t.encodeBusyFrac;
    // Encoder overload: high encode time + at least one second proof (dropped frame / local delay / pacer).
    // Low actual FPS or bitrate ALONE is not evidence (capture depends on content).
    if (encHigh) {
        if (in.droppedPerS.valid() && in.droppedPerS.v > t.dropFrac * fps)
            return bad(Reason::EncoderOverload, MDropped, in.droppedPerS.v, t.dropFrac * fps);
        if (in.c2sP95Us.valid() && in.c2sP95Us.v > t.c2sFrac * budget)
            return bad(Reason::EncoderOverload, MC2s, in.c2sP95Us.v / budget, t.c2sFrac);
        if (in.paceDelayP95Us.valid() && in.paceDelayP95Us.v > t.paceFrac * budget)
            return bad(Reason::EncoderOverload, MPace, in.paceDelayP95Us.v / budget, t.paceFrac);
        if (in.gpuEncodePct.valid() && in.gpuEncodePct.v > t.gpuEncBusy)
            return bad(Reason::GpuEncodeSaturation, MGpuEnc, in.gpuEncodePct.v, t.gpuEncBusy);
    }
    // Voice pressure: a voice symptom + (high process CPU | high encode). Network loss/PLC does not belong here.
    const bool audioOn = in.audioActive.valid() && in.audioActive.v > 0.5;
    bool audioSym = false;
    uint8_t am = MNone;
    double ameas = 0, ath = 0;
    if (audioOn) {
        if (validPos(in.playOverPerS)) { audioSym = true; am = MAudioOver; ameas = in.playOverPerS.v; ath = 0; }
        else if (validPos(in.capOverflowPerS)) { audioSym = true; am = MAudioOver; ameas = in.capOverflowPerS.v; ath = 0; }
        else if (validPos(in.glitchPerS)) { audioSym = true; am = MAudioGlitch; ameas = in.glitchPerS.v; ath = 0; }
        else if (in.dspBudgetPct.valid() && in.dspBudgetPct.v > t.dspHigh) { audioSym = true; am = MAudioDsp; ameas = in.dspBudgetPct.v; ath = t.dspHigh; }
    }
    const bool cpuHigh = in.procCpuPct.valid() && in.procCpuPct.v > t.procCpuHigh;
    if (audioSym && (cpuHigh || encHigh)) return bad(Reason::AudioPressure, Metric(am), ameas, ath);

    // Good: no lower threshold exceeded (the recovery threshold is 25% below the degrade one)
    const double h = t.hysteresis;
    bool good = encFrac < t.encodeBusyFrac * h;
    if (in.droppedPerS.valid() && in.droppedPerS.v > t.dropFrac * fps * h) good = false;
    if (in.c2sP95Us.valid() && in.c2sP95Us.v > t.c2sFrac * budget * h) good = false;
    if (in.paceDelayP95Us.valid() && in.paceDelayP95Us.v > t.paceFrac * budget * h) good = false;
    if (in.gpuEncodePct.valid() && in.gpuEncodePct.v > t.gpuEncBusy * h && encFrac >= t.encodeBusyFrac * h) good = false;
    if (audioSym) good = false;
    return good ? Evidence::Good : Evidence::Neutral;
}

// ---------------------------------------------------------------- helpers
void State::pushSample(uint64_t tNs, Evidence e) {
    win_[size_t(wHead_)] = {tNs, e};
    wHead_ = (wHead_ + 1) % kWin;
    if (wN_ < kWin) ++wN_;
}

void State::computeCeil(const Input& in, int& kbps, int& fps) const {
    kbps = 0;
    fps = 0;
    if (level_ <= 0 || in.userKbps <= 0) return;
    const double f = level_ >= 3 ? tune_.lvl3 : tune_.lvl1;
    kbps = std::clamp(int(in.userKbps * f), std::min(700, in.userKbps), in.userKbps);
    if (level_ >= 2 && in.userFps > tune_.fpsCap) fps = tune_.fpsCap;
}

void State::setLevel(int to, Action a, Reason r, const Input& in, uint8_t metric, float measured, float thr, uint16_t sustainedSec) {
    Decision d;
    d.tNs = in.nowNs;
    d.action = a;
    d.reason = r;
    d.fromLevel = uint8_t(level_);
    level_ = to;
    d.toLevel = uint8_t(to);
    d.metric = metric;
    d.measured = measured;
    d.threshold = thr;
    d.sustainedSec = sustainedSec;
    computeCeil(in, ceilKbps_, ceilFps_);
    d.ceilKbps = ceilKbps_;
    d.ceilFps = ceilFps_;
    ring_.push(d);
    last_ = d;
    lastChangeNs_ = in.nowNs;
    wN_ = 0;   // the effect of the previous intervention is observed with fresh evidence
    goodSinceNs_ = 0;
}

void State::reset(Reason why, const Input& in) {
    const bool hadLevel = level_ > 0;
    level_ = 0;
    ceilKbps_ = ceilFps_ = 0;
    wN_ = 0;
    wHead_ = 0;
    warmStartNs_ = 0;
    warmSamples_ = 0;
    lastChangeNs_ = lastRestoreNs_ = goodSinceNs_ = 0;
    restoreWaitNs_ = tune_.upBaseNs;
    pendingVerify_ = false;
    insufficient_ = false;
    unknownRun_ = 0;
    if (why == Reason::NewSession) {
        failCount_ = 0;
        suppressed_ = false;
        lastSeq_ = 0;
    }
    if (hadLevel || why == Reason::ModeChanged) {
        Decision d;
        d.tNs = in.nowNs;
        d.action = Action::Reset;
        d.reason = why;
        ring_.push(d);
        last_ = d;
    }
}

bool State::wantDown(const Input& in, uint64_t& sustainedNs) const {
    int valid = 0, bad = 0;
    uint64_t first = 0, newest = 0;
    for (int i = 0; i < wN_; ++i) {
        const Sample& s = win_[size_t((wHead_ - wN_ + i + kWin * 2) % kWin)];
        if (s.ev == Evidence::Unknown || in.nowNs - s.tNs > tune_.downWindowNs) continue;
        if (valid == 0) first = s.tNs;
        newest = s.tNs;
        ++valid;
        if (s.ev == Evidence::Bad) ++bad;
    }
    sustainedNs = valid ? newest - first : 0;
    return valid >= tune_.downMinSamples && double(bad) >= tune_.downBadFrac * valid && sustainedNs >= tune_.downSpanNs;
}

bool State::wantUp(const Input& in, uint64_t waitNs) const {
    int valid = 0, bad = 0, good = 0;
    uint64_t first = 0, newest = 0;
    for (int i = 0; i < wN_; ++i) {
        const Sample& s = win_[size_t((wHead_ - wN_ + i + kWin * 2) % kWin)];
        if (s.ev == Evidence::Unknown || in.nowNs - s.tNs > waitNs + 2'000'000'000ull) continue;
        if (valid == 0) first = s.tNs;
        newest = s.tNs;
        ++valid;
        if (s.ev == Evidence::Bad) ++bad;
        if (s.ev == Evidence::Good) ++good;
    }
    return valid >= tune_.upMinSamples && bad == 0 && double(good) >= tune_.upGoodFrac * valid && newest - first >= waitNs;
}

// ---------------------------------------------------------------- main step
StepResult State::step(const Input& in) {
    StepResult res;
    const int prevKbps = ceilKbps_, prevFps = ceilFps_;
    auto finish = [&]() {
        res.ceilKbps = ceilKbps_;
        res.ceilFps = ceilFps_;
        res.apply = mode_ == Mode::Active && !suppressed_ && phase_ != Phase::Off;
        res.changed = res.changed || prevKbps != ceilKbps_ || prevFps != ceilFps_;
        return res;
    };

    // --- mode / session handling
    if (in.mode == Mode::Off) {
        if (phase_ != Phase::Off || ceilKbps_ || ceilFps_) reset(Reason::ModeChanged, in);
        mode_ = Mode::Off;
        phase_ = Phase::Off;
        return finish();
    }
    if (!haveGen_ || in.gen != gen_) {
        reset(Reason::NewSession, in);
        gen_ = in.gen;
        haveGen_ = true;
        mode_ = in.mode;
        phase_ = Phase::Idle;
    } else if (mode_ != in.mode) {
        reset(Reason::ModeChanged, in);
        mode_ = in.mode;
        phase_ = Phase::Idle;
    }
    if (!in.streaming) {
        if (phase_ != Phase::Idle) reset(Reason::NewSession, in);
        phase_ = Phase::Idle;
        return finish();
    }
    // While encoder recovery (Self-Healing) runs, counter/delay jumps must not be misread: no sample enters the window,
    // the restore counter does not advance, the current ceiling is kept.
    if (in.recoveryHold) return finish();
    if (phase_ == Phase::Idle || phase_ == Phase::Off) phase_ = Phase::Warmup;

    // --- Active: read back the applied ceiling (a decision that cannot be applied does not count as success)
    if (pendingVerify_) {
        pendingVerify_ = false;
        if (in.senderCeilKbps != wantKbps_ || in.senderCeilFps != wantFps_) {
            ++failCount_;
            ++cnt_.failed;
            Decision d;
            d.tNs = in.nowNs;
            d.action = Action::Failed;
            d.reason = Reason::ApplyFailed;
            d.fromLevel = uint8_t(level_);
            d.toLevel = uint8_t(prevLevelForVerify_);
            level_ = prevLevelForVerify_;
            computeCeil(in, ceilKbps_, ceilFps_);
            d.ceilKbps = ceilKbps_;
            d.ceilFps = ceilFps_;
            ring_.push(d);
            last_ = d;
            lastChangeNs_ = in.nowNs;
            wN_ = 0;
            res.changed = true;
            if (failCount_ >= tune_.failLimit) {
                suppressed_ = true;   // drop to Shadow for the rest of the session; the ceiling is cleared
                level_ = 0;
                ceilKbps_ = ceilFps_ = 0;
            }
        }
    }

    // --- new sample? (re-reading the same snapshot adds nothing to the window)
    if (in.seq != 0 && in.seq == lastSeq_) return finish();
    lastSeq_ = in.seq;
    ++cnt_.evals;

    const bool stale = in.nowNs > in.sampleNs && in.nowNs - in.sampleNs > tune_.maxSampleAgeNs;

    // --- warm-up
    if (phase_ == Phase::Warmup) {
        if (warmStartNs_ == 0) warmStartNs_ = in.nowNs;
        if (!stale) ++warmSamples_;
        if (warmSamples_ >= tune_.warmupSamples && in.nowNs - warmStartNs_ >= tune_.warmupNs) phase_ = Phase::Normal;
        return finish();
    }

    Reason why = Reason::None;
    uint8_t metric = MNone;
    float meas = 0, thr = 0;
    const Evidence ev = stale ? Evidence::Unknown : classify(in, tune_, &why, &metric, &meas, &thr);
    pushSample(in.nowNs, ev);
    if (ev == Evidence::Bad) {
        lastReason_ = why;
        lastMetric_ = metric;
        lastMeasured_ = meas;
        lastThr_ = thr;
        goodSinceNs_ = 0;
    } else if (ev == Evidence::Good && goodSinceNs_ == 0) {
        goodSinceNs_ = in.nowNs;
    }

    // --- insufficient data indicator (no action; ceiling kept; restore counter does not advance)
    unknownRun_ = ev == Evidence::Unknown ? unknownRun_ + 1 : 0;
    const bool insuf = unknownRun_ >= 3;
    if (insuf != insufficient_) {
        insufficient_ = insuf;
        Decision d;
        d.tNs = in.nowNs;
        d.action = insuf ? Action::InsufficientOn : Action::InsufficientOff;
        d.reason = Reason::Insufficient;
        d.fromLevel = d.toLevel = uint8_t(level_);
        d.ceilKbps = ceilKbps_;
        d.ceilFps = ceilFps_;
        ring_.push(d);
        last_ = d;
        if (insuf) ++cnt_.insufficient;
    }

    const uint64_t sinceChange = lastChangeNs_ ? in.nowNs - lastChangeNs_ : ~0ull;

    // --- degrade
    uint64_t sustained = 0;
    if (level_ < kMaxLevel && wantDown(in, sustained)) {
        int next = level_ + 1;
        if (next == 2 && in.userFps <= tune_.fpsCap) next = 3;   // an FPS ceiling is meaningless: skip to the bitrate step
        const int save = level_;
        level_ = next;
        int nk, nf;
        computeCeil(in, nk, nf);
        level_ = save;
        const uint64_t cd = nf != ceilFps_ ? tune_.fpsCooldownNs : tune_.bitrateCooldownNs;
        if (sinceChange >= cd) {
            if (lastRestoreNs_ != 0 && in.nowNs - lastRestoreNs_ < tune_.refluxNs)
                restoreWaitNs_ = std::min(restoreWaitNs_ * 2, tune_.upMaxNs);   // oscillation brake
            else
                restoreWaitNs_ = tune_.upBaseNs;
            prevLevelForVerify_ = level_;
            setLevel(next, Action::LevelDown, lastReason_, in, lastMetric_, lastMeasured_, lastThr_, uint16_t(sustained / 1'000'000'000ull));
            ++cnt_.levelDowns;
            wantKbps_ = ceilKbps_;
            wantFps_ = ceilFps_;
            pendingVerify_ = mode_ == Mode::Active && !suppressed_;
            phase_ = Phase::Limited;
            res.changed = true;
            return finish();
        }
    } else if (level_ > 0 && !insufficient_ && wantUp(in, restoreWaitNs_)) {
        // --- upgrade (one level)
        int next = level_ - 1;
        if (next == 2 && in.userFps <= tune_.fpsCap) next = 1;
        const int save = level_;
        level_ = next;
        int nk, nf;
        computeCeil(in, nk, nf);
        level_ = save;
        const uint64_t cd = nf != ceilFps_ ? tune_.fpsCooldownNs : tune_.bitrateCooldownNs;
        if (sinceChange >= cd) {
            prevLevelForVerify_ = level_;
            setLevel(next, Action::LevelUp, Reason::Recovered, in, MNone, 0, 0, uint16_t(restoreWaitNs_ / 1'000'000'000ull));
            ++cnt_.levelUps;
            lastRestoreNs_ = in.nowNs;
            wantKbps_ = ceilKbps_;
            wantFps_ = ceilFps_;
            pendingVerify_ = mode_ == Mode::Active && !suppressed_;
            phase_ = level_ > 0 ? Phase::Probation : Phase::Normal;
            res.changed = true;
            return finish();
        }
    }

    // --- evre
    if (level_ > 0) phase_ = ev == Evidence::Good ? Phase::Probation : Phase::Limited;
    else phase_ = ev == Evidence::Bad ? Phase::Suspect : Phase::Normal;
    return finish();
}

}  // namespace adaptive
