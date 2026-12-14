// Context pool of the Aead back ends: each context is used by one thread at a time.
#pragma once

#include <atomic>
#include <cstddef>
#include <thread>

namespace sona::crypto {

constexpr size_t kSlots = 4;   // voice, video pacer, ping/NACK, spare

class SlotLease {
public:
    explicit SlotLease(std::atomic_flag (&busy)[kSlots]) : busy_(busy)
    {
        for (;;) {
            for (size_t i = 0; i < kSlots; ++i)
                if (!busy_[i].test_and_set(std::memory_order_acquire)) { index = i; return; }
            std::this_thread::yield();   // not reached unless there are more than 4 concurrent callers
        }
    }
    ~SlotLease() { busy_[index].clear(std::memory_order_release); }
    SlotLease(const SlotLease&) = delete;
    SlotLease& operator=(const SlotLease&) = delete;
    size_t index = 0;

private:
    std::atomic_flag (&busy_)[kSlots];
};

}  // namespace sona::crypto
