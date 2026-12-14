#pragma once
// =============================================================================
//  PerfSnapshot - data types of the Performance Monitor (no Qt, allocation free)
//
//  - MVal: measured value + state + its OWN timestamp. An unmeasurable value is never
//    presented as 0; "not measured / passive / unsupported / warming up / stale" are separate states.
//  - Delta64 / HistDelta: counter and histogram interval differences; safe against reset and overflow.
//  - PerfHistory: fixed size ring; the time span is computed from the REAL timestamps.
//
//  Concurrency note: the sources are relaxed atomics on different threads. The values in a snapshot
//  are NOT a FULLY SYNCHRONOUS read (each field is read at its own time;
//  intervals may shift by the tick time). The deciding (health) logic therefore uses windows
//  and ratios and expects no consistency from a single sample.
// =============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

#include "audio/AudioMetrics.h"

namespace perf {

enum class MState : uint8_t {
    Unmeasured = 0,   // never measured yet
    Valid,            // valid, fresh
    Inactive,         // component off/not in use (no stream, no voice channel)
    Unsupported,      // platform/hardware does not measure
    Warmup,           // a ratio needs a second sample, or the counter was reset
    Stale,            // was a valid value but its source is too old
};

inline const char* stateName(MState s) {
    switch (s) {
    case MState::Unmeasured: return "unmeasured";
    case MState::Valid: return "valid";
    case MState::Inactive: return "inactive";
    case MState::Unsupported: return "unsupported";
    case MState::Warmup: return "warmup";
    case MState::Stale: return "stale";
    }
    return "?";
}

struct MVal {
    double v = 0;
    MState s = MState::Unmeasured;
    uint64_t tNs = 0;  // measurement moment of this value's SOURCE (steady, ns); not the snapshot time

    bool valid() const { return s == MState::Valid; }
    static MVal ok(double v, uint64_t tNs) { return {v, MState::Valid, tNs}; }
    static MVal with(MState s, uint64_t tNs = 0) { return {0, s, tNs}; }
    // Turns a very old value into Stale (other than Valid unchanged)
    MVal aged(uint64_t nowNs, uint64_t maxAgeNs) const {
        MVal r = *this;
        if (r.s == MState::Valid && nowNs > r.tNs && nowNs - r.tNs > maxAgeNs) r.s = MState::Stale;
        return r;
    }
    uint64_t ageNs(uint64_t nowNs) const { return nowNs > tNs ? nowNs - tNs : 0; }
};

// Monotonic counter difference. cur < prev → reset (new receiver, resetMetrics): this interval is unreliable for a ratio.
struct Delta64 {
    struct R {
        uint64_t delta = 0;
        bool primed = false;  // there was a previous sample
        bool reset = false;   // the counter went backwards
        bool ok() const { return primed && !reset; }
    };
    R step(uint64_t cur) {
        R r;
        if (!have_) {
            have_ = true;
            prev_ = cur;
            return r;
        }
        r.primed = true;
        if (cur < prev_) {
            r.reset = true;
            r.delta = cur;
        } else {
            r.delta = cur - prev_;
        }
        prev_ = cur;
        return r;
    }
    void forget() { have_ = false; }

private:
    uint64_t prev_ = 0;
    bool have_ = false;
};

// Summary of a histogram between two samples (does not stop the writer). A bucket going backwards counts as reset.
// Two stage: Raw::take() only copies the raw buckets (can be done under lock, ~1 KB, no computation);
// step(Raw) COMPUTES the percentiles (outside the lock).
class HistDelta {
public:
    using H = audiometrics::Histogram;
    struct Raw {
        std::array<uint32_t, H::kBuckets> c{};
        uint64_t sum = 0, max = 0;
        bool valid = false;
        static Raw take(const H& h) {
            Raw r;
            for (int i = 0; i < H::kBuckets; ++i) r.c[size_t(i)] = h.bucket(i);
            r.sum = h.sum();
            r.max = h.maxValue();
            r.valid = true;
            return r;
        }
    };
    struct R {
        H::Summary s;
        bool primed = false;
        bool reset = false;
        bool ok() const { return primed && !reset; }
    };
    R step(const H& h) { return step(Raw::take(h)); }
    R step(const Raw& now) {
        R r;
        if (!have_) {
            have_ = true;
            prev_ = now;
            return r;
        }
        r.primed = true;
        std::array<uint32_t, H::kBuckets> d{};
        uint64_t total = 0;
        int top = -1;
        for (int i = 0; i < H::kBuckets; ++i) {
            if (now.c[size_t(i)] < prev_.c[size_t(i)]) {  // geriye gitti
                r.reset = true;
                break;
            }
            d[size_t(i)] = now.c[size_t(i)] - prev_.c[size_t(i)];
            total += d[size_t(i)];
            if (d[size_t(i)]) top = i;
        }
        if (r.reset) {
            prev_ = now;
            return r;
        }
        r.s.count = total;
        if (total) {
            r.s.max = std::min(H::bucketUpper(top), now.max);
            r.s.mean = double(now.sum - prev_.sum) / double(total);
            auto pct = [&](double q) {
                const uint64_t want = uint64_t(q * double(total) + 0.999999);
                uint64_t acc = 0;
                for (int i = 0; i < H::kBuckets; ++i) {
                    acc += d[size_t(i)];
                    if (acc >= want) return std::min(H::bucketUpper(i), r.s.max);
                }
                return r.s.max;
            };
            r.s.p50 = pct(0.50);
            r.s.p95 = pct(0.95);
            r.s.p99 = pct(0.99);
        }
        prev_ = now;
        return r;
    }
    void forget() { have_ = false; }

private:
    Raw prev_;
    bool have_ = false;
};

// Fixed size history ring. Values are float; unmeasurable = NaN (not drawn, not counted as 0).
template <int N, int K>
class PerfHistory {
public:
    static constexpr int kCapacity = N;
    static constexpr int kSeries = K;
    static constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

    void push(uint64_t tNs, const std::array<float, K>& v) {
        t_[size_t(head_)] = tNs;
        v_[size_t(head_)] = v;
        head_ = (head_ + 1) % N;
        if (size_ < N) ++size_;
    }
    int size() const { return size_; }
    // i = 0 oldest
    uint64_t timeAt(int i) const { return t_[size_t(idx(i))]; }
    float valueAt(int i, int series) const { return v_[size_t(idx(i))][size_t(series)]; }
    // Real span (ms): newest − oldest timestamp. 120 samples does not mean 120 s.
    double spanMs() const {
        if (size_ < 2) return 0;
        return double(timeAt(size_ - 1) - timeAt(0)) / 1e6;
    }
    void clear() { head_ = size_ = 0; }

private:
    int idx(int i) const { return (head_ - size_ + i + 2 * N) % N; }
    std::array<uint64_t, N> t_{};
    std::array<std::array<float, K>, N> v_{};
    int head_ = 0, size_ = 0;
};

// Least squares slope (units/s), only with valid (non NaN) points and real time.
// NaN without at least 3 points and 1 s of span.
template <class Hist>
double slopePerSec(const Hist& h, int series, uint64_t windowNs) {
    const int n = h.size();
    if (n < 3) return std::numeric_limits<double>::quiet_NaN();
    const uint64_t tEnd = h.timeAt(n - 1);
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    int cnt = 0;
    for (int i = 0; i < n; ++i) {
        const uint64_t t = h.timeAt(i);
        if (tEnd - t > windowNs) continue;
        const double y = double(h.valueAt(i, series));
        if (std::isnan(y)) continue;
        const double x = -double(tEnd - t) / 1e9;  // relative to tEnd (numerical stability)
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
        ++cnt;
    }
    if (cnt < 3) return std::numeric_limits<double>::quiet_NaN();
    const double den = cnt * sxx - sx * sx;
    if (den < 1.0) return std::numeric_limits<double>::quiet_NaN();  // < ~1 s² of spread
    return (cnt * sxy - sx * sy) / den;
}

}  // namespace perf
