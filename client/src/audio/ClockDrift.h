#pragma once
// =============================================================================
//  ClockDrift — microphone/speaker clock drift compensation for the AEC reference (A-09)
//
//  Problem: when microphone and speaker run on separate crystals (USB microphone + built-in speaker etc.)
//  capture and playback sample rates differ by ppm; the echo path the AEC sees keeps
//  shifting and SpeexDSP cannot adapt (ERLE 0 ppm 30 dB → ±100 ppm ~12.7 dB).
//
//  Solution (low cost, no new dependency):
//   1. RateEstimator: per device linear regression of timestamp / cumulative samples (exponential forgetting,
//      τ = 30 s). Input: the moment the callback RAN (steady_clock; not the hardware clock — miniaudio
//      gives no device position) and the sample count. Over the long term the average callback rate follows the device clock;
//      operating system scheduling jitter is suppressed by the long window regression (a wide band DLL
//      was unstable with ms level jitter — measured). Outliers are clipped with an adaptive Huber gate;
//      a gap over 200 ms, time going backwards or 50 consecutive outliers → reset
//      (return from sleep, device change). Single writer: the device callback concerned. Publishing: relaxed atomic.
//   2. EchoRefAligner: resamples the AEC reference ring fractionally to the capture clock
//      (16 tap Kaiser windowed sinc, 256 phases + linear interpolation; unit response at ratio 1 and
//      integer position). Step = R_playback / R_capture. Fill is tracked with a "delay" independent of the
//      sawtooth made by playback blocks: if the phase rotates a one-off delay increase below (target 540 samples), above
//      a slow servo of at most +20 ppm, ≤0.5% stretch on a 1-2 sample shortfall. The existing safety net (drop above
//      4 frames, zero fill on real starvation) is kept. DSP thread only; no allocation/lock.
//  The SpeexDSP resampler was NOT used: when the ratio passes 1 the filter length/mode changes and it reallocates.
// =============================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "RingBuffer.h"

namespace clockdrift {

static_assert(std::atomic<int64_t>::is_always_lock_free, "atomic<int64_t> kilitsiz değil");

constexpr double kNominalRate = 48000.0;
constexpr double kNominalPeriodNs = 1e9 / kNominalRate;   // ns per sample

class RateEstimator {
public:
    static constexpr double kConvergeSec = 20.0;      // the estimate is used after this time
    static constexpr double kTauSec = 30.0;           // regresyon unutma zaman sabiti
    static constexpr uint64_t kGapNs = 200'000'000;   // longer gap: reset (sleep, stall)
    static constexpr double kMaxPpm = 2000.0;
    static constexpr double kMinGateNs = 500'000.0;   // lower bound of the outlier gate 0.5 ms
    static constexpr double kClipAfterSec = 1.0;
    static constexpr int kMaxOutliers = 50;           // 0.5 s of consecutive outliers: permanent phase change

    // advanceByPrevious: playback callback k comes when the previous buffer (k-1) ends;
    // capture callback k comes when its own buffer fills.
    explicit RateEstimator(bool advanceByPrevious = false) : advPrev_(advanceByPrevious) {}

    // Any thread: the next update() starts from zero; the published value is invalidated at once.
    void requestReset() {
        converged_.store(false, std::memory_order_relaxed);
        ppb_.store(0, std::memory_order_relaxed);
        resetReq_.store(true, std::memory_order_release);
    }

    // Single writer (device callback). tNs: moment the callback started.
    // Model: t = a + P·S (S: cumulative samples). Weighted least squares with exponential forgetting; sums are
    // re-centred on the new point every step (numerical stability). The residual is clipped by an adaptive gate.
    void update(uint64_t tNs, uint32_t frames) {
        if (resetReq_.load(std::memory_order_relaxed) && resetReq_.exchange(false, std::memory_order_acquire))
            started_ = false;
        const uint32_t adv = advPrev_ ? lastFrames_ : frames;
        lastFrames_ = frames;
        if (!started_ || tNs < lastT_ || tNs - lastT_ > kGapNs) {
            if (started_) resets_.fetch_add(1, std::memory_order_relaxed);
            start(tNs);
            return;
        }
        if (adv == 0) {
            lastT_ = tNs;
            return;
        }
        const double dx = double(adv), dy = double(tNs - lastT_);
        lastT_ = tNs;
        // shift old points to the new origin: x' = x - dx, y' = y - dy
        const double sx = sx_, sy = sy_;
        sxx_ += -2.0 * dx * sx + dx * dx * w_;
        sxy_ += -dy * sx - dx * sy + dx * dy * w_;
        sx_ -= dx * w_;
        sy_ -= dy * w_;
        // unutma
        if (adv != lambdaAdv_) {
            lambdaAdv_ = adv;
            lambda_ = std::exp(-double(adv) / (kTauSec * kNominalRate));
        }
        w_ *= lambda_;
        sx_ *= lambda_;
        sy_ *= lambda_;
        sxx_ *= lambda_;
        sxy_ *= lambda_;
        elapsedNs_ += dy;
        // new point (0, 0): residual against the current line's estimate at x=0
        double y = 0.0;
        const double den = w_ * sxx_ - sx_ * sx_;
        if (w_ > 2.0 && den > 0.0) {
            const double slope = (w_ * sxy_ - sx_ * sy_) / den;
            const double icpt = (sy_ - slope * sx_) / w_;
            const double r = -icpt;
            if (elapsedNs_ * 1e-9 >= kClipAfterSec) {
                const double gate = std::max(4.0 * mad_, kMinGateNs);
                if (std::fabs(r) > gate) {
                    if (++outliers_ > kMaxOutliers) {
                        resets_.fetch_add(1, std::memory_order_relaxed);
                        start(tNs);
                        return;
                    }
                    y = icpt + (r > 0 ? gate : -gate);
                } else {
                    outliers_ = 0;
                }
                mad_ += 0.01 * (std::min(std::fabs(r), gate) - mad_);
            }
        }
        w_ += 1.0;
        sy_ += y;
        const double den2 = w_ * sxx_ - sx_ * sx_;
        if (w_ < 3.0 || !(den2 > 0.0)) return;
        const double period = (w_ * sxy_ - sx_ * sy_) / den2;   // ns / sample
        const double ppm = (kNominalPeriodNs / period - 1.0) * 1e6;
        if (!(std::fabs(ppm) <= kMaxPpm)) {   // NaN included: invalid device rate
            if (elapsedNs_ * 1e-9 >= kClipAfterSec) {
                resets_.fetch_add(1, std::memory_order_relaxed);
                start(tNs);
            }
            return;
        }
        ppb_.store(int64_t(std::llround(ppm * 1000.0)), std::memory_order_relaxed);
        // Standard error of the slope: σ_r / √Sxx (centred, weighted). σ_r ≈ 1.25 · mean |residual|
        // (mad_ is the mean absolute deviation). In ppm: SE / period. Used in the phase rotation decision.
        const double sxxc = den2 / w_;
        if (sxxc > 0.0) {
            const double se = 1.2533 * mad_ / std::sqrt(sxxc) / period * 1e6;
            uncPpb_.store(int64_t(std::llround(std::min(se, kMaxPpm) * 1000.0)), std::memory_order_relaxed);
        }
        converged_.store(elapsedNs_ * 1e-9 >= kConvergeSec, std::memory_order_relaxed);
    }

    // Any thread
    int64_t ppb() const { return ppb_.load(std::memory_order_relaxed); }   // relative to nominal 48 kHz
    bool converged() const { return converged_.load(std::memory_order_relaxed); }
    uint64_t resets() const { return resets_.load(std::memory_order_relaxed); }
    int64_t uncertaintyPpb() const { return uncPpb_.load(std::memory_order_relaxed); }   // 1σ

private:
    void start(uint64_t tNs) {
        started_ = true;
        lastT_ = tNs;
        w_ = 1.0;   // ilk nokta orijinde
        sx_ = sy_ = sxx_ = sxy_ = 0.0;
        elapsedNs_ = 0.0;
        mad_ = 1e6;
        outliers_ = 0;
        converged_.store(false, std::memory_order_relaxed);
        ppb_.store(0, std::memory_order_relaxed);
        uncPpb_.store(int64_t(kMaxPpm * 1000), std::memory_order_relaxed);
    }

    const bool advPrev_;
    bool started_ = false;
    uint32_t lastFrames_ = 0, lambdaAdv_ = 0;
    uint64_t lastT_ = 0;
    double lambda_ = 1.0;
    double w_ = 0, sx_ = 0, sy_ = 0, sxx_ = 0, sxy_ = 0;
    double elapsedNs_ = 0, mad_ = 1e6;
    int outliers_ = 0;
    std::atomic<bool> resetReq_{false};
    std::atomic<bool> converged_{false};
    std::atomic<int64_t> ppb_{0};
    std::atomic<int64_t> uncPpb_{int64_t(kMaxPpm * 1000)};
    std::atomic<uint64_t> resets_{0};
};

// Reference (playback) samples to consume per capture sample; false if either estimate is not ready.
// uncertainty (optional): 1σ uncertainty of the step (ratio, e.g. 2e-6 = 2 ppm).
inline bool driftStep(const RateEstimator& capture, const RateEstimator& playback, double* step,
                      double* uncertainty = nullptr) {
    if (!capture.converged() || !playback.converged()) return false;
    const double rc = 1.0 + double(capture.ppb()) * 1e-9;
    const double rp = 1.0 + double(playback.ppb()) * 1e-9;
    const double s = rp / rc;
    if (!(std::fabs(s - 1.0) <= 1e-3)) return false;
    *step = s;
    if (uncertainty) {
        const double uc = double(capture.uncertaintyPpb()) * 1e-9, up = double(playback.uncertaintyPpb()) * 1e-9;
        *uncertainty = std::sqrt(uc * uc + up * up);
    }
    return true;
}

// Old (iteration 5) reference read: exactly n samples per frame. Used when compensation is off.
inline void pullLegacy(SpscRing<float>& ring, float* out, int n, uint64_t* underrun, uint64_t* discard) {
    const size_t avail = ring.available();
    if (avail > size_t(n) * 4) {
        ring.discard(avail - size_t(n) * 2);
        *discard += avail - size_t(n) * 2;
    }
    const size_t got = ring.read(out, size_t(n));
    if (got < size_t(n)) *underrun += size_t(n) - got;
    for (size_t i = got; i < size_t(n); ++i) out[i] = 0.0f;
}

// Delay control parameters (A-09 candidate screening; defaults are the EchoRefAligner constants).
// Not QSettings: constructor / test only.
struct AlignerParams {
    double lagTarget = 540.0;        // delay reached first (and after starvation)
    double lagLow = 500.0;           // threshold of the percentile triggered increase (with starveRaise=false)
    // true: after the first decision increase ONLY on real starvation (flexible consumption not enough,
    // zero fill) +starveStep; a percentile biased low by jitter no longer triggers. Measured: each delay
    // jump makes Speex reconverge for ~10 s (42 samples: ERLE 39.7 → 1.0 dB).
    bool starveRaise = false;
    int starveStep = 48;
    int starveMinFrames = 100;       // minimum frames between two starvation increases
    double lagMax = 1e18;            // no increase above this delay (causality ceiling)
    double lagHigh = 1000.0;         // start of the downward servo
    double servoMaxPpm = 20.0;
    double servoPpmPerSample = 20.0 / 960.0;
    double lagDrop = 1500.0;         // permanent delay above this: step down to the target at once
};

class EchoRefAligner {
public:
    static constexpr int kTaps = 16, kHalf = 8, kPhases = 256, kHist = 1024;
    static constexpr double kEmaAlpha = 1.0 / 3000.0;   // ~30 s (10 ms frames)
    static constexpr double kServoMaxPpm = 20.0;
    static constexpr double kServoPpmPerSample = 20.0 / 960.0;
    static constexpr double kMaxStretch = 0.005;   // on a shortfall consume at most 0.5% less in one frame
    static constexpr double kLagLow = 500.0;       // lower threshold of the phase independent delay (samples; frame 480)
    static constexpr double kLagTarget = 540.0;    // delay reached when the lower threshold is crossed (frame + 1.25 ms)
    static constexpr double kRotateMin = 3e-6;     // below this rate difference the phase is not considered rotating
    static constexpr double kRotateSigma = 4.0;    // ... and below this multiple of the estimate uncertainty
    static constexpr double kLagHigh = 1000.0;     // start of the upper servo (raw fill ≤ ~2440 < 2880)
    static constexpr double kLagDrop = 1500.0;     // permanent delay above this: jump to target (after a stall)
    static constexpr uint64_t kLagBucket = 100;    // delay bucket (frames, ~1 s)
    static constexpr int kLagPctIdx = 5;      // rank inside the bucket: 5 → 5th percentile
    static constexpr double kKaiserBeta = 8.0;

    using Params = AlignerParams;

    EchoRefAligner() : EchoRefAligner(Params{}) {}
    explicit EchoRefAligner(const Params& p) : p_(p), coef_(size_t(kPhases + 1) * kTaps) {
        auto i0 = [](double x) {   // modified Bessel I0 (series)
            double s = 1, t = 1;
            for (int k = 1; k < 40; ++k) {
                t *= (x / (2 * k)) * (x / (2 * k));
                s += t;
            }
            return s;
        };
        const double norm = i0(kKaiserBeta);
        for (int p = 0; p <= kPhases; ++p) {
            const double f = double(p) / kPhases;
            double sum = 0;
            float* row = &coef_[size_t(p) * kTaps];
            for (int k = 0; k < kTaps; ++k) {
                const double dd = double(k - (kHalf - 1)) - f;   // distance of the sample from the output position
                const double x = 3.141592653589793 * dd;
                const double sn = std::fabs(dd) < 1e-12 ? 1.0 : std::sin(x) / x;
                const double r = dd / double(kHalf);
                const double w = std::fabs(r) >= 1.0 ? 0.0 : i0(kKaiserBeta * std::sqrt(1.0 - r * r)) / norm;
                row[k] = float(sn * w);
                sum += sn * w;
            }
            for (int k = 0; k < kTaps; ++k) row[k] = float(row[k] / sum);   // DC gain 1
        }
        reset();
    }

    // DSP thread only
    void reset() {
        hist_.fill(0.0f);
        resampling_ = false;
        len_ = kTaps - 1;   // 15 zeros: 7 history + 8 look-ahead (fixed 8 sample delay)
        pos_ = kHalf - 1;
        pendingHold_ = 0;
        lagInit_ = false;
        resetLagWindow();
        fillEma_ = -1;
        servoPpm_ = 0;
        active_ = false;
    }

    // Produces n (≤ 480) output samples. If the phase does not rotate, the old behaviour (no added delay); if it
    // does, fractional reading (resampler + fixed 8 sample delay).
    // Phase independent reference delay (samples): difference between the end of the processed capture frame and the
    // newest unconsumed sample in the reference ring. Playback and capture arrive in blocks, so the instantaneous
    // ring fill draws a sawtooth one block wide as the two devices' callback phase and the samples waiting on the
    // capture side shift; with these two terms removed it stays constant when the rates are equal.
    // Independent of when the DSP runs (only the timestamp difference of the two callbacks).
    //   refAvail: reference ring fill (before this frame is read)
    //   block: sample count of the last playback write
    //   capMinusWriteNs: last capture callback time − last playback write time
    //   capPending: samples still waiting (unprocessed) on the capture side after this frame
    static double refLag(size_t refAvail, int block, int64_t capMinusWriteNs, size_t capPending,
                         double samplesPerNs = 48e-6) {
        const double el = std::clamp(double(capMinusWriteNs) * samplesPerNs, -double(block), double(block));
        return double(refAvail) - double(block) + el - double(capPending);
    }

    // lagSamples: value of refLag(); NaN if unknown (inconsistent read) → that frame is left out of the delay decision.
    // rateUnc: 1σ uncertainty of the step estimate (ratio); for the phase rotation decision.
    void pull(SpscRing<float>& ring, float* out, int n, double rateStep, bool rateValid, double rateUnc,
              double lagSamples, uint64_t* underrun, uint64_t* discard) {
        size_t avail = ring.available();
        // Safety net. If the delay is not managed, the old behaviour: above 4 frames drop to 2 frames.
        // If managed, the raw fill carries delay + [0, 2 blocks) of sawtooth (target 540 → ≤ ~1980):
        // threshold 6 frames (60 ms, still bounded), dropping brings the delay down to the target.
        const bool managed = lagInit_ && std::isfinite(lagSamples);
        if (avail > size_t(n) * (managed ? 6 : 4)) {
            const size_t drop = managed ? size_t(std::clamp(lagSamples - p_.lagTarget, 0.0, double(avail)))
                                        : avail - size_t(n) * 2;
            ring.discard(drop);
            *discard += drop;
            avail -= drop;
            lagSamples -= double(drop);
            resetLagWindow();
            fillEma_ = -1;
        }
        fillEma_ = fillEma_ < 0 ? double(avail) : fillEma_ + (double(avail) - fillEma_) * kEmaAlpha;
        // Phase independent delay: playback writes in blocks, so the instantaneous fill draws a sawtooth in
        // [D, D+block] as the callback phase shifts (with drift its period is 1/(ppm·100) s). Deciding on the
        // instantaneous fill is wrong (measured: starvation after 58 s at 100 ppm). lagSamples =
        // fill - block + samples passed since the last playback write; constant when rates are equal.
        // Lower envelope (~1-2 s, low percentile): the low values are what determine starvation. If the DSP is late and
        // processes two frames back to back the first sees one block extra (the envelope filters it).
        // The first bucket after a reset/increase is discarded: the start transient (starvation before the first playback block)
        // and the delay rising during the increase make the lower envelope look falsely low (measured: a -4 sample value
        // at start led to a needless 604 sample increase, pushing the delay to the causality limit
        // and to ERLE 5 dB at +100 ppm).
        // A low percentile per bucket, not the absolute minimum (kLagPctIdx/kLagBucket): rare jitter extremes
        // raised the delay more than needed and used up the causality margin (measured: 3 ms jitter,
        // 20 ms echo, margin -131/-308 samples, ERLE 2 dB). Rare extremes are covered by flexible consumption / starvation.
        if (std::isfinite(lagSamples)) {
            lagBuf_[size_t(lagCount_ % kLagBucket)] = float(lagSamples);
            if (++lagCount_ % kLagBucket == 0) {
                std::nth_element(lagBuf_.begin(), lagBuf_.begin() + kLagPctIdx, lagBuf_.end());
                const double pc = lagBuf_[size_t(kLagPctIdx)];
                lagPctPrev2_ = lagPctPrev_;
                lagPctPrev_ = lagCount_ == kLagBucket ? 1e18 : pc;
                lagEst_ = lagCount_ >= 2 * kLagBucket ? std::min(lagPctPrev_, lagPctPrev2_) : std::nan("");
            }
        }
        double step = 1.0;
        servoPpm_ = 0;
        // After a stall/pile-up: if the delay (percentile, ~1-2 s) stays far above the target, step down to the target
        // at once (the managed counterpart of the old "drop above 4 frames" rule). Measured: after a 50 ms
        // stall the delay stayed at 2034, the slow servo could not recover, causality margin -1131 samples.
        if (lagInit_ && pendingHold_ == 0 && std::isfinite(lagEst_) && lagEst_ > p_.lagDrop) {
            const size_t drop = std::min(avail, size_t(lagEst_ - p_.lagTarget));
            ring.discard(drop);
            ++dropEvents_;
            *discard += drop;
            avail -= drop;
            resetLagWindow();
            fillEma_ = -1;
        }
        if (rateValid) {
            // Upper bound servo: if the remaining rate error slowly grows the delay, consume at most +20 ppm faster
            // before it reaches the drop threshold.
            if (lagEst_ > p_.lagHigh)
                servoPpm_ = std::min(p_.servoMaxPpm, (lagEst_ - p_.lagHigh) * p_.servoPpmPerSample);
            step = rateStep * (1.0 + servoPpm_ * 1e-6);
        }
        // Lower bound: if the callback phase of the two devices rotates (different clocks), in the worst phase only
        // 'delay' samples remain in the ring → delay ≥ one frame + margin. If the phase does not
        // rotate (same clock, |drift| ≤ 3 ppm) it is not needed: an increase only delays the reference and
        // breaks causality on a short echo path (measured: a 600 sample increase at 12 ms echo dropped ERLE
        // from 40 → 5 dB). If the phase rotates, go to the target on the first decision, afterwards only when the
        // starvation limit is near. The increase happens ONCE: zero output for the shortfall, position does not advance (reference delayed).
        // Measured: continuous stretching dropped ERLE to ~15 dB at ±100 ppm.
        // To count as rotating, the rate difference must exceed both the absolute lower bound and kRotateSigma times
        // the estimate uncertainty (measured: with 1-3 ms jitter the estimate error on a same clock device is
        // 2-16 ppm; a fixed 3 ppm threshold used up the causality margin with a needless resampler + increase).
        const bool rotating =
            rateValid && std::fabs(rateStep - 1.0) > std::max(kRotateMin, kRotateSigma * rateUnc);
        // If the phase does not rotate (rate not yet known or same clock) the old path bit for bit: read n,
        // zero on shortfall. The resampler is used only once the phase rotates, and there is no way back (until reset).
        // Measured: a permanent resampler adds a fixed 8 sample delay; Speex ERLE is sensitive by ±3 dB to a delay
        // difference of a few samples, so there is a regression risk on a same clock device.
        if (!resampling_) {
            if (!rotating && !alwaysResample_) {
                active_ = rateValid;
                outPos0_ = double(ring.readIndex());
                lastStep_ = 1.0;
                const size_t got = ring.read(out, size_t(n));
                if (got < size_t(n)) *underrun += size_t(n) - got;
                std::fill(out + got, out + n, 0.0f);
                // keep the last kTaps-1 outputs for the switch: the resampler uses them as history + look-ahead
                // → a one-off 8 sample shift at the switch, no zero gap
                constexpr int h = kTaps - 1;
                if (n >= h) {
                    std::copy(out + (n - h), out + n, hist_.begin());
                } else {
                    std::copy(hist_.begin() + n, hist_.begin() + h, hist_.begin());
                    std::copy(out, out + n, hist_.begin() + (h - n));
                }
                return;
            }
            resampling_ = true;
            len_ = kTaps - 1;
            pos_ = kHalf - 1;
        }
        ++framesSinceRaise_;
        if (rotating && pendingHold_ == 0 && std::isfinite(lagEst_)) {
            // The first decision always uses the percentile; later ones use it if starveRaise is off (old behaviour)
            const bool pctRaise = !lagInit_ || !p_.starveRaise;
            if (pctRaise && lagEst_ < (lagInit_ ? p_.lagLow : p_.lagTarget) && (!lagInit_ || lagEst_ < p_.lagMax)) {
                pendingHold_ = int(p_.lagTarget - lagEst_);
                raised_ += uint64_t(pendingHold_);
                ++raiseEvents_;
                framesSinceRaise_ = 0;
                resetLagWindow();   // let values from before the increase leave the window
            }
            lagInit_ = true;
        }
        active_ = rateValid;
        int held = 0;
        if (pendingHold_ > 0) {   // the first 'hold' outputs are zero, position does not advance; the rest of the frame is normal
            const int hold = std::min(n, pendingHold_);
            pendingHold_ -= hold;
            std::fill(out, out + hold, 0.0f);
            out += hold;
            n -= hold;
            held = hold;
            if (n <= 0) {
                outPos0_ = double(ring.readIndex()) - double(len_) + pos_ - double(held) * step;
                return;
            }
        }
        int need = std::min(int(pos_ + double(n - 1) * step) + kHalf + 1, kHist);
        // Flexible consumption: if the ring is 1-2 samples short for this frame, instead of zero fill consume
        // slightly less in this frame (soft ≤0.5% time stretch; reference delay grows ~1 sample,
        // no discontinuity). On real starvation (playback stopped) the old behaviour: zero fill.
        if (need - len_ > int(avail)) {
            const double maxLast = double(len_ + int(avail) - kHalf - 1);
            const double stepE = (maxLast - pos_) / double(n - 1);
            if (stepE >= step * (1.0 - kMaxStretch)) {
                step = stepE;
                need = len_ + int(avail);
                ++stretched_;
            }
        }
        if (need > len_) {
            const int want = need - len_;
            const size_t got = ring.read(&hist_[size_t(len_)], size_t(want));
            if (got < size_t(want)) {
                *underrun += size_t(want) - got;
                std::fill(hist_.begin() + len_ + int(got), hist_.begin() + need, 0.0f);
                // Real starvation (flexible consumption was not enough): small increase on the next frame
                if (p_.starveRaise && lagInit_ && pendingHold_ == 0 && framesSinceRaise_ >= p_.starveMinFrames &&
                    !(std::isfinite(lagEst_) && lagEst_ >= p_.lagMax)) {
                    pendingHold_ = p_.starveStep;
                    raised_ += uint64_t(p_.starveStep);
                    ++raiseEvents_;
                    framesSinceRaise_ = 0;
                    resetLagWindow();
                }
            }
            len_ = need;
        }
        // hist_[k] = ring index (readIndex − len_ + k); output i is centred at hist position pos_ + i·step
        // (the sinc kernel is symmetric about the position) → ring index of the first real output
        outPos0_ = double(ring.readIndex()) - double(len_) + pos_ - double(held) * step;
        lastStep_ = step;
        for (int i = 0; i < n; ++i) {
            const double x = pos_ + double(i) * step;
            const int ip = int(x);
            const double ph = (x - double(ip)) * kPhases;
            const int p0 = std::min(int(ph), kPhases - 1);
            const float a = float(ph - double(p0));
            const float* c0 = &coef_[size_t(p0) * kTaps];
            const float* c1 = c0 + kTaps;
            const float* src = &hist_[size_t(ip - (kHalf - 1))];
            float acc = 0;
            for (int k = 0; k < kTaps; ++k) acc += src[k] * (c0[k] + a * (c1[k] - c0[k]));
            out[i] = acc;
        }
        pos_ += double(n) * step;
        const int shift = std::min(int(pos_) - (kHalf - 1), len_);
        if (shift > 0) {
            std::memmove(hist_.data(), hist_.data() + shift, size_t(len_ - shift) * sizeof(float));
            len_ -= shift;
            pos_ -= shift;
        }
    }

    double fillAvg() const { return fillEma_; }
    double lag() const { return lagEst_; }
    // Diagnostics: ring index of the out[0] sample of the last pull() output (in SpscRing::readIndex space,
    // fractional; zero outputs of an increase are extended backwards by the step). Includes samples zeroed on shortfall.
    double outPos0() const { return outPos0_; }
    // Diagnostics: ring step between output samples (1 on the old path)
    double lastStep() const { return lastStep_; }

private:
    void resetLagWindow() {
        lagPctPrev_ = lagPctPrev2_ = 1e18;
        lagCount_ = 0;
        lagEst_ = std::nan("");
    }

public:
    uint64_t stretchedFrames() const { return stretched_; }
    uint64_t raisedSamples() const { return raised_; }
    uint64_t raiseEvents() const { return raiseEvents_; }   // number of delay jumps (increase)
    uint64_t dropEvents() const { return dropEvents_; }     // number of delay jumps (one-off reduction)
    const Params& params() const { return p_; }
    void setParams(const Params& p) { p_ = p; }   // only while pull() is not being called (test setup)
    double servoPpm() const { return servoPpm_; }
    bool active() const { return active_; }
    bool resampling() const { return resampling_; }
    // Samples read from the ring but not yet in the output (resampler look-ahead; 0 on the old path)
    double lookahead() const { return resampling_ ? double(len_) - pos_ : 0.0; }
    // Test: use the resampler even without phase rotation (to check the unit response at ratio 1)
    void setAlwaysResample(bool v) { alwaysResample_ = v; }

private:
    Params p_;
    uint64_t raiseEvents_ = 0, dropEvents_ = 0;
    int64_t framesSinceRaise_ = 0;
    std::vector<float> coef_;
    std::array<float, kHist> hist_{};
    int len_ = 0;
    double pos_ = 0;
    double fillEma_ = -1, servoPpm_ = 0;
    double outPos0_ = 0, lastStep_ = 1.0;
    bool active_ = false;
    bool resampling_ = false;      // phase started rotating → fractional reading (until reset)
    bool alwaysResample_ = false;  // tests only
    uint64_t stretched_ = 0, raised_ = 0;
    int pendingHold_ = 0;
    bool lagInit_ = false;   // first delay decision made
    double lagEst_ = std::nan("");
    double lagPctPrev_ = 1e18, lagPctPrev2_ = 1e18;
    std::array<float, kLagBucket> lagBuf_{};
    uint64_t lagCount_ = 0;
};
static_assert(AlignerParams{}.lagTarget == EchoRefAligner::kLagTarget && AlignerParams{}.lagLow == EchoRefAligner::kLagLow &&
              AlignerParams{}.lagHigh == EchoRefAligner::kLagHigh && AlignerParams{}.lagDrop == EchoRefAligner::kLagDrop &&
              AlignerParams{}.servoMaxPpm == EchoRefAligner::kServoMaxPpm,
              "AlignerParams varsayılanları sabitlerle aynı olmalı");

} // namespace clockdrift
