#pragma once
// Lock free single producer / single consumer ring buffer (safe for audio callbacks)

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <vector>

template <typename T>
class SpscRing {
public:
    explicit SpscRing(size_t capacityPow2 = 1 << 15) { reset(capacityPow2); }

    void reset(size_t capacityPow2) {
        size_t cap = 1;
        while (cap < capacityPow2) cap <<= 1;
        buf_.assign(cap, T{});
        mask_ = cap - 1;
        head_.store(0);
        tail_.store(0);
    }

    size_t capacity() const { return mask_ + 1; }
    // Monotonic counters (no wrap): total written / total consumed (read + dropped). For diagnostics.
    size_t writeIndex() const { return head_.load(std::memory_order_acquire); }
    size_t readIndex() const { return tail_.load(std::memory_order_acquire); }
    size_t available() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire); }
    size_t freeSpace() const { return capacity() - available(); }

    // Writer; what does not fit is dropped. Returns the number of elements written.
    size_t write(const T* data, size_t n) {
        const size_t h = head_.load(std::memory_order_relaxed);
        const size_t t = tail_.load(std::memory_order_acquire);
        const size_t space = capacity() - (h - t);
        if (n > space) n = space;
        for (size_t i = 0; i < n;) {
            const size_t idx = (h + i) & mask_;
            const size_t chunk = std::min(n - i, capacity() - idx);
            std::memcpy(&buf_[idx], data + i, chunk * sizeof(T));
            i += chunk;
        }
        head_.store(h + n, std::memory_order_release);
        return n;
    }

    size_t read(T* out, size_t n) {
        const size_t t = tail_.load(std::memory_order_relaxed);
        const size_t h = head_.load(std::memory_order_acquire);
        const size_t avail = h - t;
        if (n > avail) n = avail;
        for (size_t i = 0; i < n;) {
            const size_t idx = (t + i) & mask_;
            const size_t chunk = std::min(n - i, capacity() - idx);
            std::memcpy(out + i, &buf_[idx], chunk * sizeof(T));
            i += chunk;
        }
        tail_.store(t + n, std::memory_order_release);
        return n;
    }

    // Consumer side: drop accumulated excess data (latency control)
    void discard(size_t n) {
        const size_t t = tail_.load(std::memory_order_relaxed);
        const size_t h = head_.load(std::memory_order_acquire);
        if (n > h - t) n = h - t;
        tail_.store(t + n, std::memory_order_release);
    }

private:
    std::vector<T> buf_;
    size_t mask_ = 0;
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
};
