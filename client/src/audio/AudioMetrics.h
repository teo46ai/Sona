#pragma once
// =============================================================================
//  AudioMetrics - real time safe, low cost audio counters
//
//  - No lock, allocation or system call: relaxed atomics only.
//  - Each histogram has a SINGLE WRITER (the thread concerned). The reader may be any
//    thread; the snapshot is approximate (buckets are read separately).
//  - Times in nanoseconds; buckets are log-linear (8 sub-buckets per power of two,
//    ≈12.5% resolution), range 0..~67 ms, above that in the last bucket.
//  - Time measurement is steady_clock: QPC (TSC) on Windows, vDSO
//    clock_gettime on Linux — no kernel transition.
// =============================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace audiometrics {

// Atomics used on the real time path must be lock free (locked emulation = hidden mutex).
// x64 Windows (MSVC) and x64/arm64 Linux (GCC/Clang) builds prove this.
static_assert(std::atomic<uint64_t>::is_always_lock_free, "atomic<uint64_t> kilitsiz değil");
static_assert(std::atomic<uint32_t>::is_always_lock_free, "atomic<uint32_t> kilitsiz değil");
static_assert(std::atomic<int64_t>::is_always_lock_free, "atomic<int64_t> kilitsiz değil");
static_assert(std::atomic<bool>::is_always_lock_free, "atomic<bool> kilitsiz değil");

inline uint64_t nowNs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
}

class Histogram {
public:
    static constexpr int kBuckets = 200;

    static int bucketOf(uint64_t v) {
        if (v < 8) return int(v);
        int e = 63;
        while (!(v >> e)) --e;                       // e >= 3
        const int sub = int((v >> (e - 3)) & 7);
        return std::min((e - 2) * 8 + sub, kBuckets - 1);
    }
    // Upper bound of the bucket (percentiles are conservative: "at most" value)
    static uint64_t bucketUpper(int i) {
        if (i < 8) return uint64_t(i);
        const int e = i / 8 + 2, sub = i % 8;
        return (uint64_t(8 + sub + 1) << (e - 3)) - 1;
    }

    // Single writer: only the owning thread calls
    void record(uint64_t v) {
        auto& b = buckets_[size_t(bucketOf(v))];
        b.store(b.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        count_.store(count_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        sum_.store(sum_.load(std::memory_order_relaxed) + v, std::memory_order_relaxed);
        if (v > max_.load(std::memory_order_relaxed)) max_.store(v, std::memory_order_relaxed);
    }
    void recordOver(uint64_t v, uint64_t budget) {
        record(v);
        if (v > budget) over_.store(over_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }

    struct Summary {
        uint64_t count = 0, over = 0;
        double mean = 0;
        uint64_t p50 = 0, p95 = 0, p99 = 0, max = 0;
    };

    Summary summary() const {
        Summary s;
        std::array<uint32_t, kBuckets> c{};
        uint64_t total = 0;
        for (int i = 0; i < kBuckets; ++i) {
            c[size_t(i)] = buckets_[size_t(i)].load(std::memory_order_relaxed);
            total += c[size_t(i)];
        }
        s.count = total;
        s.over = over_.load(std::memory_order_relaxed);
        s.max = max_.load(std::memory_order_relaxed);
        if (!total) return s;
        s.mean = double(sum_.load(std::memory_order_relaxed)) / double(count_.load(std::memory_order_relaxed));
        auto pct = [&](double q) {
            const uint64_t want = uint64_t(q * double(total) + 0.999999);
            uint64_t acc = 0;
            for (int i = 0; i < kBuckets; ++i) {
                acc += c[size_t(i)];
                if (acc >= want) return std::min(bucketUpper(i), s.max);
            }
            return s.max;
        };
        s.p50 = pct(0.50);
        s.p95 = pct(0.95);
        s.p99 = pct(0.99);
        return s;
    }

    // Read only: raw bucket / total / maximum (for snapshot differences; any thread)
    uint32_t bucket(int i) const { return buckets_[size_t(i)].load(std::memory_order_relaxed); }
    uint64_t sum() const { return sum_.load(std::memory_order_relaxed); }
    uint64_t maxValue() const { return max_.load(std::memory_order_relaxed); }
    uint64_t overCount() const { return over_.load(std::memory_order_relaxed); }   // number of recordOver budget overruns (cumulative)

    // Call only while the writer is idle (test/benchmark)
    void reset() {
        for (auto& b : buckets_) b.store(0, std::memory_order_relaxed);
        count_ = 0;
        sum_ = 0;
        max_ = 0;
        over_ = 0;
    }

private:
    std::array<std::atomic<uint32_t>, kBuckets> buckets_{};
    std::atomic<uint64_t> count_{0}, sum_{0}, max_{0}, over_{0};
};

// Single writer counter (relaxed). Use fetch_add where there are several writers.
struct Counter {
    std::atomic<uint64_t> v{0};
    void add(uint64_t n) { v.store(v.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
    void max(uint64_t n) {
        if (n > v.load(std::memory_order_relaxed)) v.store(n, std::memory_order_relaxed);
    }
    uint64_t get() const { return v.load(std::memory_order_relaxed); }
    void reset() { v.store(0, std::memory_order_relaxed); }
};

} // namespace audiometrics
