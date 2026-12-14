#pragma once
// =============================================================================
//  UiMeter - interface frame/stall measurement (no Qt; PerfMonitor hooks and tests use the SAME code)
//
//  Qt Quick draws ONLY when something changes. In an idle interface seconds may pass between two frameSwapped; that is
//  NOT a freeze/stutter. Therefore:
//   - a frame interval <= kIdleGapUs (250 ms) goes into the "active frame interval" histogram;
//   - a longer gap goes into the "idle gap" counter (does NOT enter the health decision);
//   - real blocking is measured separately: main thread event loop busyness (awake -> aboutToBlock) and render cost
//     (beforeSynchronizing -> frameSwapped).
//  Active render DEMAND cannot be measured (Qt does not expose it); it is not guessed.
//  Threads: onBeforeSync/onFrameSwapped render thread (SINGLE writer); the others and fill() main thread.
// =============================================================================
#include <atomic>
#include <cstdint>

#include "audio/AudioMetrics.h"
#include "perf/PerfCollector.h"

namespace perf {

inline constexpr uint64_t kIdleGapUs = 250'000;   // a swap interval longer than this = idle wait (not stutter)

class UiMeter {
public:
    // ---- render thread
    void onBeforeSync(uint64_t nowNs) { syncStartNs_ = nowNs; }
    void onFrameSwapped(uint64_t nowNs) {
        if (lastSwapNs_ && nowNs > lastSwapNs_) {
            const uint64_t iv = (nowNs - lastSwapNs_) / 1000;   // µs
            if (iv <= kIdleGapUs) {
                frame_.record(iv);
                if (iv > 33'000) bump(long33_);
            } else {
                bump(idleGaps_);
            }
        }
        lastSwapNs_ = nowNs;
        if (syncStartNs_ && nowNs > syncStartNs_) render_.record((nowNs - syncStartNs_) / 1000);
        bump(frames_);
    }

    // ---- main thread: event loop busyness
    void onAwake(uint64_t nowNs) {
        if (!awakeAtNs_) awakeAtNs_ = nowNs;
    }
    void onAboutToBlock(uint64_t nowNs) {
        if (!awakeAtNs_) return;
        const uint64_t b = nowNs > awakeAtNs_ ? nowNs - awakeAtNs_ : 0;
        awakeAtNs_ = 0;
        if (b > busyMaxNs_) busyMaxNs_ = b;
        if (b > 50'000'000ull) ++blocks50_;
        if (b > 100'000'000ull) ++blocks100_;
    }

    // ---- tick (main thread): raw read; interval counters are read-and-reset
    void fill(InUi& u, bool haveWindow, bool visible) {
        if (haveWindow) {
            u.haveWindow = true;
            u.visible = visible;
            u.frame = HistDelta::Raw::take(frame_);
            u.render = HistDelta::Raw::take(render_);
            u.frames = frames_.load(std::memory_order_relaxed);
            u.long33 = long33_.load(std::memory_order_relaxed);
            u.idleGaps = idleGaps_.load(std::memory_order_relaxed);
        }
        u.mainBusyMaxMs = double(busyMaxNs_) / 1e6;
        u.blocks50 = blocks50_;
        u.blocks100 = blocks100_;
        busyMaxNs_ = blocks50_ = blocks100_ = 0;
    }

private:
    static void bump(std::atomic<uint64_t>& a) { a.store(a.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

    audiometrics::Histogram frame_, render_;   // µs; the render thread is the SINGLE writer
    std::atomic<uint64_t> frames_{0}, long33_{0}, idleGaps_{0};
    uint64_t lastSwapNs_ = 0, syncStartNs_ = 0;                // render thread only
    uint64_t awakeAtNs_ = 0, busyMaxNs_ = 0, blocks50_ = 0, blocks100_ = 0;   // main thread only
};

}  // namespace perf
