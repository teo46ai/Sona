#include "VoiceFilters.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kRate = 48000.0f;
}

// =============================================================================
//  High pass filter
// =============================================================================
HighPassFilter::HighPassFilter(float fc, float fs) {
    // 4th order Butterworth = two 2nd order sections with Q 0.5412 and 1.3066
    const float qs[2] = {0.54119610f, 1.30656296f};
    const float w0 = 2.0f * kPi * fc / fs;
    const float cw = std::cos(w0), sw = std::sin(w0);
    for (int i = 0; i < 2; ++i) {
        const float alpha = sw / (2.0f * qs[i]);
        const float a0 = 1.0f + alpha;
        Biquad& b = s_[size_t(i)];
        b.b0 = (1.0f + cw) * 0.5f / a0;
        b.b1 = -(1.0f + cw) / a0;
        b.b2 = (1.0f + cw) * 0.5f / a0;
        b.a1 = -2.0f * cw / a0;
        b.a2 = (1.0f - alpha) / a0;
    }
}

void HighPassFilter::reset() {
    for (auto& b : s_) b.z1 = b.z2 = 0.0f;
}

void HighPassFilter::process(float* x, int n) {
    for (auto& b : s_) {
        float z1 = b.z1, z2 = b.z2;
        for (int i = 0; i < n; ++i) {
            const float in = x[i];
            const float y = b.b0 * in + z1;
            z1 = b.b1 * in - b.a1 * y + z2;
            z2 = b.b2 * in - b.a2 * y;
            x[i] = y;
        }
        // denormal protection (so CPU load does not explode in silence)
        if (std::fabs(z1) < 1e-25f) z1 = 0.0f;
        if (std::fabs(z2) < 1e-25f) z2 = 0.0f;
        b.z1 = z1;
        b.z2 = z2;
    }
}

// =============================================================================
//  Transient (keyboard / click / knock) suppressor
// =============================================================================
//  Short window STFT (256 samples, 2.7 ms hop). For every bin the continuous spectrum "before the transient" (ref) is tracked:
//  while speech continues, ref is the speech itself. When a sudden wide band energy jump is detected (keys rise in
//  <1 ms, speech sounds in tens of ms), ref is frozen for a short time and only the bins
//  clearly above ref are attenuated: speech harmonics are kept, the click is suppressed.
//  If after a jump out of silence the sound turns out periodic (a vowel), it is the start of speech:
//  suppression is released at once.

TransientSuppressor::TransientSuppressor() {
    for (int i = 0; i < kFft; ++i) win_[size_t(i)] = std::sqrt(0.5f - 0.5f * std::cos(2.0f * kPi * float(i) / float(kFft)));
    for (int i = 0; i < kFft / 2; ++i)
        tw_[size_t(i)] = std::polar(1.0f, -2.0f * kPi * float(i) / float(kFft));
    int bits = 0;
    while ((1 << bits) < kFft) ++bits;
    for (int i = 0; i < kFft; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        rev_[size_t(i)] = uint16_t(r);
    }
    outFifo_.assign(4096, 0.0f);
    setLevel(1);
    reset();
}

void TransientSuppressor::setLevel(int level) {
    level = std::clamp(level, 0, 2);
    if (level != level_ && (level == 0 || level_ == 0)) {
        level_ = level;
        reset();
    }
    level_ = level;
    if (level_ == 2) {          // strong
        onsetRatio_ = 5.0f;     // ≈7 dB above ref
        jumpRatio_ = 3.0f;      // ≈5 dB jump in 2.7 ms
        gMin_ = 0.063f;         // en fazla −24 dB
        margin_ = 1.25f;
        holdHops_ = 19;         // ≈50 ms
    } else {                    // orta
        onsetRatio_ = 8.0f;     // ≈9 dB
        jumpRatio_ = 4.0f;      // ≈6 dB
        gMin_ = 0.2f;           // en fazla −14 dB
        margin_ = 1.4f;
        holdHops_ = 14;         // ≈37 ms
    }
}

void TransientSuppressor::reset() {
    inBuf_.fill(0.0f);
    ola_.fill(0.0f);
    ref_.fill(0.0f);
    gain_.fill(1.0f);
    dec_.fill(0.0f);
    std::fill(outFifo_.begin(), outFifo_.end(), 0.0f);
    inFill_ = 0;
    // start with kLatency of silence: the output always keeps up with the input
    outRead_ = 0;
    outWrite_ = size_t(kFft - kHop);   // + hop buffer = kLatency total delay
    prevHi_ = prevFull_ = 0.0f;
    histHi_.fill(0.0f);
    histFull_.fill(0.0f);
    histPos_ = 0;
    hold_ = guard_ = voiceCheck_ = 0;
    fromQuiet_ = false;
    decPos_ = 0;
    decAcc_ = 0.0f;
    decCnt_ = 0;
}

void TransientSuppressor::process(float* x, int n) {
    if (level_ == 0) return;
    const size_t cap = outFifo_.size();
    // outFifo_ ring buffer: kLatency zeros at the start, kHop samples added per step, one read per input sample
    for (int i = 0; i < n; ++i) {
        const float s = x[i];
        // history downsampled to 8 kHz (for the periodicity measure)
        decAcc_ += s;
        if (++decCnt_ == 6) {
            dec_[size_t(decPos_)] = decAcc_ * (1.0f / 6.0f);
            decPos_ = (decPos_ + 1) & 511;
            decAcc_ = 0.0f;
            decCnt_ = 0;
        }
        inBuf_[size_t(kHop + inFill_)] = s;   // the second half of inBuf_ is the new hop
        ++inFill_;
        if (inFill_ == kHop) {
            processHop();
            // append the finished kHop output samples to the ring
            for (int k = 0; k < kHop; ++k) {
                outFifo_[outWrite_] = ola_[size_t(k)];
                outWrite_ = (outWrite_ + 1) % cap;
            }
            std::memmove(ola_.data(), ola_.data() + kHop, sizeof(float) * size_t(kFft - kHop));
            std::fill(ola_.begin() + (kFft - kHop), ola_.end(), 0.0f);
            std::memmove(inBuf_.data(), inBuf_.data() + kHop, sizeof(float) * size_t(kHop));
            inFill_ = 0;
        }
        x[i] = outFifo_[outRead_];
        outFifo_[outRead_] = 0.0f;
        outRead_ = (outRead_ + 1) % cap;
    }
}

float TransientSuppressor::voicing() const {
    // Compare the newest 12 ms (96 downsampled samples) with itself shifted back 2.5–20 ms (400–50 Hz):
    // in a vowel the normalized autocorrelation approaches 1 at the pitch period, in keyboard/knock noise it stays low.
    constexpr int kWin = 256, kSeg = 96;
    float h[kWin];
    for (int i = 0; i < kWin; ++i) h[i] = dec_[size_t((decPos_ - kWin + i + 512) & 511)];
    const float* a = h + (kWin - kSeg);
    float e0 = 0.0f;
    for (int i = 0; i < kSeg; ++i) e0 += a[i] * a[i];
    if (e0 < 1e-9f) return 0.0f;
    float best = 0.0f;
    for (int lag = 20; lag <= kWin - kSeg; ++lag) {
        const float* b = a - lag;
        float c = 0.0f, e1 = 0.0f;
        for (int i = 0; i < kSeg; ++i) {
            c += a[i] * b[i];
            e1 += b[i] * b[i];
        }
        if (e1 < 1e-9f) continue;
        best = std::max(best, c / std::sqrt(e0 * e1));
    }
    return best;
}

void TransientSuppressor::processHop() {
    // --- ileri FFT (pencereli)
    for (int i = 0; i < kFft; ++i) buf_[rev_[size_t(i)]] = std::complex<float>(inBuf_[size_t(i)] * win_[size_t(i)], 0.0f);
    auto fft = [this] {
        for (int len = 2; len <= kFft; len <<= 1) {
            const int half = len >> 1, step = kFft / len;
            for (int i = 0; i < kFft; i += len)
                for (int j = 0; j < half; ++j) {
                    const std::complex<float> t = buf_[size_t(i + j + half)] * tw_[size_t(j * step)];
                    buf_[size_t(i + j + half)] = buf_[size_t(i + j)] - t;
                    buf_[size_t(i + j)] += t;
                }
        }
    };
    fft();

    std::array<float, kBins> m;
    for (int k = 0; k < kBins; ++k) m[size_t(k)] = std::abs(buf_[size_t(k)]);

    // --- band energies: high band 1.5–16 kHz, full band 190 Hz–16 kHz
    constexpr int kHiLo = 8, kTop = 86, kFullLo = 1;
    float eHi = 0, eFull = 0, rHi = 0, rFull = 0;
    int broad = 0;
    for (int k = kFullLo; k < kTop; ++k) {
        const float p = m[size_t(k)] * m[size_t(k)];
        const float r = ref_[size_t(k)] * ref_[size_t(k)];
        eFull += p;
        rFull += r;
        if (k >= kHiLo) {
            eHi += p;
            rHi += r;
            if (p > 4.0f * r) ++broad;
        }
    }
    // below ≈ −72 dBFS counts as silence (no false triggering)
    constexpr float kFloorFull = 16384.0f * 6.3e-8f;
    const float floorHi = kFloorFull * 0.5f;

    // Highest band energy of the last ≈16 ms: speech's own pitch (glottal) pulses fit in this window,
    // so only a jump clearly stronger and more sudden than all of them counts as a "transient".
    float maxHi = 0.0f, maxFull = 0.0f;
    for (int i = 0; i < kHist; ++i) {
        maxHi = std::max(maxHi, histHi_[size_t(i)]);
        maxFull = std::max(maxFull, histFull_[size_t(i)]);
    }

    if (guard_ > 0) --guard_;
    bool onset = false;
    if (guard_ == 0 && hold_ == 0) {
        const bool hiOnset = eHi > onsetRatio_ * std::max(rHi, floorHi) &&
                             eHi > jumpRatio_ * std::max(maxHi, floorHi * 0.25f) &&
                             broad * 2 >= (kTop - kHiLo);
        const bool fullOnset = eFull > 2.0f * onsetRatio_ * std::max(rFull, kFloorFull) &&
                               eFull > 2.0f * jumpRatio_ * std::max(maxFull, kFloorFull * 0.25f);
        onset = hiOnset || fullOnset;
    } else if (hold_ > 0) {
        // a second key: a new sudden jump against the frozen ref → extend the hold time
        onset = eHi > jumpRatio_ * std::max(prevHi_, floorHi) && eHi > onsetRatio_ * std::max(rHi, floorHi);
    }
    if (onset) {
        if (hold_ == 0) {
            ++detections_;
            fromQuiet_ = eFull > 10.0f * rFull;   // the low band jumped too: may be the start of speech
            voiceCheck_ = 0;
        }
        hold_ = holdHops_;
    }

    if (hold_ > 0) {
        // If it started from silence: a periodic sound (vowel) is speech, release the suppression
        if (fromQuiet_ && (++voiceCheck_ % 3) == 0 && voicing() > 0.55f) {
            hold_ = 0;
            guard_ = 12;   // no retrigger for ≈32 ms; ref adapts to the speech in that time
        }
    }
    if (hold_ > 0) {
        // finish early if the transient has died away
        if (!onset && eHi < 2.0f * rHi && eFull < 2.0f * rFull) hold_ = std::min(hold_, 2);
        for (int k = 1; k < kBins; ++k) {
            const float mk = std::max(m[size_t(k)], 1e-12f);
            const float t = std::clamp(margin_ * ref_[size_t(k)] / mk, gMin_, 1.0f);
            float& g = gain_[size_t(k)];
            g = t < g ? t : g + (t - g) * 0.35f;
        }
        --hold_;
    } else {
        for (int k = 0; k < kBins; ++k) {
            float& g = gain_[size_t(k)];
            g += (1.0f - g) * 0.35f;
            // follow the upper envelope of the continuous spectrum: ≈5 ms rising, ≈45 ms falling
            // (speech pitch pulses stay inside the envelope, sudden transients go far above it)
            float& r = ref_[size_t(k)];
            const float mk = m[size_t(k)];
            r += (mk > r ? 0.4f : 0.06f) * (mk - r);
        }
    }
    prevHi_ = eHi;
    prevFull_ = eFull;
    if (hold_ == 0) {   // energies during a transient must not enter the history
        histHi_[size_t(histPos_)] = eHi;
        histFull_[size_t(histPos_)] = eFull;
        histPos_ = (histPos_ + 1) % kHist;
    }

    // --- apply the gain, inverse FFT (conjugate method), synthesis window and overlap-add
    bool unity = true;
    for (int k = 0; k < kBins; ++k)
        if (gain_[size_t(k)] < 0.999f) { unity = false; break; }
    if (unity) {
        for (int i = 0; i < kFft; ++i) ola_[size_t(i)] += inBuf_[size_t(i)] * win_[size_t(i)] * win_[size_t(i)];
        return;
    }
    std::array<std::complex<float>, kFft> spec;
    for (int k = 0; k < kBins; ++k) spec[size_t(k)] = buf_[size_t(k)] * gain_[size_t(k)];
    for (int k = kBins; k < kFft; ++k) spec[size_t(k)] = std::conj(spec[size_t(kFft - k)]);
    for (int i = 0; i < kFft; ++i) buf_[rev_[size_t(i)]] = std::conj(spec[size_t(i)]);
    fft();
    constexpr float inv = 1.0f / float(kFft);
    for (int i = 0; i < kFft; ++i) ola_[size_t(i)] += buf_[size_t(i)].real() * inv * win_[size_t(i)];
}

// =============================================================================
//  Level gate (remote voice filter)
// =============================================================================
LevelGate::LevelGate() {
    auto coef = [](float ms) { return 1.0f - std::exp(-1.0f / (ms * 0.001f * kRate)); };
    aEnvUp_ = coef(10.0f);    // symmetric 10 ms root mean square (RMS) — same scale as the level meter
    aEnvDown_ = coef(10.0f);
    aGainUp_ = coef(1.0f);
    aGainDown_ = coef(40.0f);
}

void LevelGate::set(bool enabled, float thresholdDb) {
    enabled_ = enabled;
    thrDb_ = std::clamp(thresholdDb, -90.0f, 0.0f);
    if (!enabled_) gain_ = 1.0f;
}

void LevelGate::process(float* x, int n) {
    if (!enabled_) return;
    // dBFS (RMS, a full scale sine is not 0 dB, a constant |x|=1 is 0 dB) — same scale as the level meter
    const float thrPow = std::pow(10.0f, thrDb_ / 10.0f);
    constexpr int kBlock = 16;
    const int holdSamples = int(0.15f * kRate);   // hold 150 ms so word endings are not cut
    for (int b = 0; b < n; b += kBlock) {
        const int e = std::min(n, b + kBlock);
        for (int i = b; i < e; ++i) {
            const float p = x[i] * x[i];
            env_ += (p > env_ ? aEnvUp_ : aEnvDown_) * (p - env_);
        }
        float target;
        if (env_ >= thrPow) {
            holdLeft_ = holdSamples;
            target = 1.0f;
        } else if (holdLeft_ > 0) {
            holdLeft_ -= (e - b);
            target = 1.0f;
        } else {
            // 1:4 expansion: each 1 dB below the threshold gives 3 dB extra attenuation, at most −40 dB
            target = std::max(0.01f, std::pow(std::max(env_, 1e-12f) / thrPow, 1.5f));
        }
        for (int i = b; i < e; ++i) {
            gain_ += (target > gain_ ? aGainUp_ : aGainDown_) * (target - gain_);
            x[i] *= gain_;
        }
    }
    if (env_ < 1e-20f) env_ = 0.0f;
}
