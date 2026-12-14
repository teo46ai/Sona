// SystemStats tests + GPU measurement cost (GUI thread freeze measurement).
//   test_system_stats            : correctness tests
//   test_system_stats --bench N  : cost of GpuStats::sample every 1 s for N s (mean/p95/p99/max, µs)
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "perf/SystemStats.h"

using namespace perf;

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

static void burn(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    volatile double x = 1;
    while (std::chrono::steady_clock::now() < end) x = x * 1.0000001 + 0.1;
}

static void printCost(const char* what, const audiometrics::Histogram& h) {
    const auto s = h.summary();
    std::printf("METRIK %s n=%llu ort=%.0fus p50=%.0fus p95=%.0fus p99=%.0fus maks=%.0fus\n", what,
                (unsigned long long)s.count, s.mean / 1000, double(s.p50) / 1000, double(s.p95) / 1000,
                double(s.p99) / 1000, double(s.max) / 1000);
}

static void testCore() {
    SystemStats ss;
    CoreSample a = ss.sampleCore(audiometrics::nowNs());
    CHECK(a.procCpuPct.s == MState::Warmup);   // the first sample gives no rate; not 0
    CHECK(a.sysCpuPct.s == MState::Warmup);
    CHECK(a.workingSetMB.valid() && a.workingSetMB.v > 1.0 && a.workingSetMB.v < 100000);
    CHECK(a.sysRamUsedPct.valid() && a.sysRamUsedPct.v > 0 && a.sysRamUsedPct.v <= 100);
    CHECK(a.logicalCpus >= 1);
    burn(300);
    CoreSample b = ss.sampleCore(audiometrics::nowNs());
    CHECK(b.procCpuPct.valid());
    CHECK(b.procCpuPct.v > 40 && b.procCpuPct.v < 100 * (b.logicalCpus + 1));  // one core busy ≈100
    CHECK(b.sysCpuPct.valid() && b.sysCpuPct.v >= 0 && b.sysCpuPct.v <= 100);
    std::printf("  proc CPU %.1f%% (one core equivalent), system %.1f%%, WS %.1f MB, private %.1f MB, RAM %.0f%%\n",
                b.procCpuPct.v, b.sysCpuPct.v, b.workingSetMB.v, b.privateMB.v, b.sysRamUsedPct.v);
    // battery/power: valid or Unsupported; never a made up "valid 0"
    CHECK(b.batteryPct.s == MState::Valid || b.batteryPct.s == MState::Unsupported);
}

static void testGpuLifecycle() {
    GpuStats g;
    CHECK(g.subscribers() == 0);
    GpuSample s0 = g.sample(audiometrics::nowNs());
    CHECK(s0.procEng[kEng3D].s == MState::Inactive);   // no subscriber → no measurement
    CHECK(s0.vramLocalMB.s == MState::Inactive);
    g.acquire();
    g.acquire();                                       // iki abone
    CHECK(g.subscribers() == 2);
    GpuSample s1 = g.sample(audiometrics::nowNs());
    MState st = s1.procEng[kEng3D].s;
    CHECK(st == MState::Warmup || st == MState::Unsupported || st == MState::Valid);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    GpuSample s2 = g.sample(audiometrics::nowNs());
    for (int i = 0; i < kEngCount; ++i) {
        const MState a = s2.procEng[i].s;
        CHECK(a == MState::Valid || a == MState::Unsupported);
        if (a == MState::Valid) CHECK(s2.procEng[i].v >= 0 && s2.procEng[i].v <= 100);
        if (s2.sysEng[i].s == MState::Valid) CHECK(s2.sysEng[i].v >= 0 && s2.sysEng[i].v <= 100);
    }
    std::printf("  GPU: 3D sys %.1f%% proc %.1f%%, VRAM local %.1f MB shared %.1f MB, adapter %zu (%s)\n",
                s2.sysEng[kEng3D].v, s2.procEng[kEng3D].v, s2.vramLocalMB.v, s2.vramSharedMB.v, g.adapters().size(),
                g.adapters().empty() ? "-" : g.adapters()[0].name.c_str());
    g.release();
    CHECK(g.subscribers() == 1);
    GpuSample s3 = g.sample(audiometrics::nowNs());    // hâlâ abone var
    CHECK(s3.procEng[kEng3D].s != MState::Inactive);
    g.release();
    CHECK(g.subscribers() == 0);
    GpuSample s4 = g.sample(audiometrics::nowNs());
    CHECK(s4.procEng[kEng3D].s == MState::Inactive);   // measurement stops when the last subscriber leaves
    // can subscribe again
    g.acquire();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    g.sample(audiometrics::nowNs());
    g.release();
    // owner counter limits: an extra release is harmless; release right after acquire (while opening) does not hang
    g.release();
    g.release();
    CHECK(g.subscribers() == 0);
    for (int i = 0; i < 5; ++i) {
        g.acquire();
        g.release();
        CHECK(g.subscribers() == 0);
        CHECK(g.sample(audiometrics::nowNs()).procEng[kEng3D].s == MState::Inactive);
    }
    // two independent owners (panel + future Adaptive Engine): when one releases, measurement for the other continues
    g.acquire();   // panel
    g.acquire();   // another consumer
    g.release();   // panel closed
    CHECK(g.subscribers() == 1);
    CHECK(g.sample(audiometrics::nowNs()).procEng[kEng3D].s != MState::Inactive);
    g.release();
    CHECK(g.subscribers() == 0);
    {   // destruction with subscribers: the destructor releases the remaining subscriptions
        GpuStats h;
        h.acquire();
        h.acquire();
    }
}

static int bench(int seconds) {
    GpuStats g;
    const uint64_t a0 = audiometrics::nowNs();
    g.acquire();
    std::printf("METRIK gpu_acquire_gui %.0fus\n", double(audiometrics::nowNs() - a0) / 1000);
    for (int i = 0; i < seconds; ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const GpuSample s = g.sample(audiometrics::nowNs());
        if (s.costNs > 3'000'000) std::printf("  slow sample #%d: %.0fus\n", i, double(s.costNs) / 1000);
    }
    printCost("gpu_sample", g.costNs());
    std::printf("METRIK gpu_open_arka_plan %.0fus\n", double(g.openCostNs()) / 1000);
    SystemStats ss;
    audiometrics::Histogram core;
    for (int i = 0; i < 200; ++i) {
        const uint64_t t0 = audiometrics::nowNs();
        ss.sampleCore(t0);
        core.record(audiometrics::nowNs() - t0);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    printCost("core_sample", core);
    g.release();
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 3 && std::strcmp(argv[1], "--bench") == 0) return bench(std::atoi(argv[2]));
    testCore();
    testGpuLifecycle();
    if (g_fail) {
        std::printf("test_system_stats: %d FAILED\n", g_fail);
        return 1;
    }
    std::printf("test_system_stats: ALL PASSED\n");
    return 0;
}
