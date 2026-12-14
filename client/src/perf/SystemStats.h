#pragma once
// =============================================================================
//  SystemStats - process/system resource measurements (no Qt)
//
//  CoreSample: cheap (µs) Win32/proc calls; usable on every tick.
//  GpuStats:   PDH "GPU Engine" + DXGI QueryVideoMemoryInfo; may be expensive.
//              Owner counted subscription: acquire()/release(). Who subscribes does not matter
//              (QML panel, later Adaptive Engine/game mode...). Without a subscriber NOTHING
//              is loaded/run (pdh.dll not loaded). Runs on the calling thread;
//              the cost is tracked in the costNs() histogram (for measuring GUI freezes).
//
//  Process GPU use and system wide are separate fields; they are not mixed.
// =============================================================================

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "audio/AudioMetrics.h"
#include "perf/PerfSnapshot.h"

namespace perf {

struct CoreSample {
    MVal procCpuPct;       // Sona CPU, % of ONE CORE (can exceed 100 with several threads)
    MVal sysCpuPct;        // whole system CPU, 0..100 (average of all logical cores)
    MVal workingSetMB;     // Sona working set
    MVal privateMB;        // Sona private bytes (commit)
    MVal sysRamUsedPct;    // system physical RAM use %
    MVal sysRamAvailMB;
    MVal batteryPct;       // battery percent; Unsupported without a battery
    MVal onAc;             // 1 = mains, 0 = battery; Unsupported if unknown
    int logicalCpus = 0;
};

class SystemStats {
public:
    SystemStats();
    ~SystemStats();
    // nowNs: steady clock (audiometrics::nowNs). The first call returns Warmup for CPU.
    CoreSample sampleCore(uint64_t nowNs);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

enum GpuEng { kEng3D = 0, kEngCopy, kEngEncode, kEngDecode, kEngCount };

struct GpuAdapterInfo {
    std::string name;
    uint32_t vendorId = 0;  // 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel
    uint64_t dedicatedVramMB = 0;
};

struct GpuSample {
    MVal procEng[kEngCount];  // Sona process, % per engine (busiest engine instance)
    MVal sysEng[kEngCount];   // system wide, % per engine (busiest engine)
    MVal vramLocalMB;         // dedicated (local) VRAM used by Sona (all adapters)
    MVal vramSharedMB;        // shared (system RAM) GPU memory of Sona
    uint64_t costNs = 0;      // time this sample took (sampleGpu call)
};

class GpuStats {
public:
    GpuStats();
    ~GpuStats();
    // Owner counted subscription. The first acquire opens the sources, the last release closes them. GUI thread.
    // Opening (PDH provider cold load ≈ 230 ms) happens on a one-off thread:
    // acquire() returns at once, sample() gives Warmup until opening ends. release() waits if opening is in progress.
    // All calls must come from ONE thread (GUI); the class is not lock free internally.
    void acquire();
    void release();
    uint64_t openCostNs() const;  // duration of the last opening (spent on the background thread)
    int subscribers() const { return subs_; }
    // Without a subscriber all values are Inactive. adapters() is filled after the first sample() following opening.
    GpuSample sample(uint64_t nowNs);
    const std::vector<GpuAdapterInfo>& adapters() const { return adapters_; }
    // cost distribution of sample() (ns): for the mean/p95/p99/max report
    const audiometrics::Histogram& costNs() const { return cost_; }

private:
    int subs_ = 0;
    std::vector<GpuAdapterInfo> adapters_;
    audiometrics::Histogram cost_;
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace perf
