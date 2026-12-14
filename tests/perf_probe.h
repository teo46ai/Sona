#pragma once
// =============================================================================
//  PerfProbe — a REAL measurement path for benchmarks (no Qt)
//
//  The production PerfCollector + SystemStats + GpuStats + PerfSources{Audio,Video}.h (same collection code)
//  runs periodically on a separate thread. In production this is done from onSlowTick on the GUI thread;
//  a separate thread is used here ONLY because the benchmark has no GUI (source read
//  paths, locks and counters used are the same).
//  OUT OF SCOPE (not in this probe): QVariantMap/QML summary, PerformanceDialog, UI frame hooks.
//  Modes: Closed = panel closed (≈1.9 s, no GPU); Open = panel open (≈0.9 s, GPU subscription).
//  With period>0 (ms) the interval is forced: a CONTENTION STRESS measurement, not real use.
// =============================================================================
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <thread>

#include "perf/PerfCollector.h"
#include "perf/SystemStats.h"

namespace harness {

struct ProbeResult {
    uint64_t ticks = 0;
    double costMeanUs = 0, costP95Us = 0, costP99Us = 0, costMaxUs = 0;
    uint64_t allocTicks = 0, allocTotal = 0, allocMax = 0;   // allocations of the probe thread after warm-up (first 3 ticks)
    uint64_t gpuSubscribersSeen = 0;
    bool anyGpuValid = false;
};

class PerfProbe {
public:
    enum Mode { Off = 0, Closed = 1, Open = 2 };
    using Fill = std::function<void(perf::PerfInputs&)>;
    using AllocFn = uint64_t (*)();   // allocation counter of the calling thread (thread-local)

    PerfProbe(Mode m, int periodMs, Fill fill, AllocFn alloc)
        : mode_(m), periodMs_(periodMs), fill_(std::move(fill)), alloc_(alloc) {}
    ~PerfProbe() {
        stop();
        end();
    }

    // ---- threaded use (bench_audio): start()/stop()
    void start() {
        if (mode_ == Off || th_.joinable()) return;
        run_ = true;
        th_ = std::thread([this] {
            begin();
            using clock = std::chrono::steady_clock;
            const int period = effectivePeriodMs();
            auto next = clock::now();
            while (run_.load()) {
                next += std::chrono::milliseconds(period);
                while (run_.load() && clock::now() < next) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                if (!run_.load()) break;
                tickOnce();
            }
            end();
        });
    }
    ProbeResult stop() {
        run_ = false;
        if (th_.joinable()) th_.join();
        return result();
    }

    // ---- manually driven use (bench_video: QTimer on the main thread, like the GUI thread in production)
    int effectivePeriodMs() const { return periodMs_ > 0 ? periodMs_ : (mode_ == Open ? 900 : 1900); }
    void begin() {
        if (mode_ == Open && !acquired_) {
            gpu_.acquire();   // subscriber count: independent of the panel (owner counter)
            acquired_ = true;
        }
    }
    void end() {
        if (acquired_) {
            gpu_.release();
            acquired_ = false;
        }
    }
    void tickOnce() {
        const bool open = mode_ == Open;
        const uint64_t a0 = alloc_ ? alloc_() : 0;
        const uint64_t t0 = audiometrics::nowNs();
        perf::PerfInputs in;
        in.nowNs = t0;
        in.wallMs = int64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count());
        in.observers = open ? 1 : 0;
        in.tickCostNs = lastCost_;
        in.core = sys_.sampleCore(t0);
        in.gpuSubscribed = gpu_.subscribers() > 0;
        if (!in.gpuSubscribed) {
            in.gpu = gpu_.sample(t0);
            lastGpu_ = 0;
        } else {
            if (!lastGpu_ || t0 - lastGpu_ >= 1'900'000'000ull) {
                lastSample_ = gpu_.sample(t0);
                lastGpu_ = t0;
            }
            in.gpu = lastSample_;
            res_.gpuSubscribersSeen = uint64_t(gpu_.subscribers());
        }
        if (fill_) fill_(in);
        col_.process(in);
        if (in.gpu.procEng[0].valid()) res_.anyGpuValid = true;
        lastCost_ = audiometrics::nowNs() - t0;
        cost_.record(lastCost_);
        const uint64_t a1 = alloc_ ? alloc_() : 0;
        if (++n_ > 3) {   // warm-up: first use of history/ring on the first ticks
            ++res_.allocTicks;
            res_.allocTotal += a1 - a0;
            res_.allocMax = std::max(res_.allocMax, a1 - a0);
        }
    }
    ProbeResult result() {
        const auto s = cost_.summary();
        res_.ticks = s.count;
        res_.costMeanUs = s.mean / 1000.0;
        res_.costP95Us = double(s.p95) / 1000.0;
        res_.costP99Us = double(s.p99) / 1000.0;
        res_.costMaxUs = double(s.max) / 1000.0;
        return res_;
    }
    const perf::PerfCollector& collector() const { return col_; }

private:
    Mode mode_;
    int periodMs_;
    Fill fill_;
    AllocFn alloc_;
    std::atomic<bool> run_{false};
    std::thread th_;
    perf::PerfCollector col_;
    perf::SystemStats sys_;
    perf::GpuStats gpu_;
    audiometrics::Histogram cost_;
    ProbeResult res_;
    uint64_t lastGpu_ = 0, lastCost_ = 0, n_ = 0;
    perf::GpuSample lastSample_;
    bool acquired_ = false;
};

}  // namespace harness
