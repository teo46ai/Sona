// Linux/other: CPU and RAM through /proc; GPU and power Unsupported (only Windows had priority in this iteration).
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "perf/SystemStats.h"

namespace perf {

struct SystemStats::Impl {
    bool have = false;
    uint64_t prevNs = 0;
    double prevProcSec = 0;
    uint64_t prevIdle = 0, prevTot = 0;
    int cpus = 1;
};

SystemStats::SystemStats() : d_(new Impl) {
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    d_->cpus = n > 0 ? int(n) : 1;
}
SystemStats::~SystemStats() = default;

static bool readProcStat(uint64_t& idle, uint64_t& tot) {
    FILE* f = std::fopen("/proc/stat", "r");
    if (!f) return false;
    unsigned long long u = 0, n = 0, s = 0, i = 0, w = 0, irq = 0, sirq = 0, st = 0;
    const int got = std::fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &i, &w, &irq, &sirq, &st);
    std::fclose(f);
    if (got < 4) return false;
    idle = i + w;
    tot = u + n + s + i + w + irq + sirq + st;
    return true;
}

static bool readSelfCpuSec(double& sec) {
    FILE* f = std::fopen("/proc/self/stat", "r");
    if (!f) return false;
    char buf[1024];
    const size_t len = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    buf[len] = 0;
    const char* p = std::strrchr(buf, ')');  // comm may contain spaces
    if (!p) return false;
    unsigned long long ut = 0, st = 0;
    // after ')': state ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime stime
    if (std::sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &ut, &st) != 2) return false;
    sec = double(ut + st) / double(sysconf(_SC_CLK_TCK));
    return true;
}

CoreSample SystemStats::sampleCore(uint64_t nowNs) {
    CoreSample s;
    s.logicalCpus = d_->cpus;
    double procSec = 0;
    uint64_t idle = 0, tot = 0;
    const bool okP = readSelfCpuSec(procSec);
    const bool okS = readProcStat(idle, tot);
    if (d_->have && nowNs > d_->prevNs) {
        const double dt = double(nowNs - d_->prevNs) / 1e9;
        s.procCpuPct = okP && procSec >= d_->prevProcSec ? MVal::ok((procSec - d_->prevProcSec) / dt * 100.0, nowNs)
                                                         : MVal::with(okP ? MState::Warmup : MState::Unsupported, nowNs);
        if (okS && tot > d_->prevTot && idle >= d_->prevIdle)
            s.sysCpuPct = MVal::ok(
                std::clamp((1.0 - double(idle - d_->prevIdle) / double(tot - d_->prevTot)) * 100.0, 0.0, 100.0), nowNs);
        else
            s.sysCpuPct = MVal::with(okS ? MState::Warmup : MState::Unsupported, nowNs);
    } else {
        s.procCpuPct = MVal::with(okP ? MState::Warmup : MState::Unsupported, nowNs);
        s.sysCpuPct = MVal::with(okS ? MState::Warmup : MState::Unsupported, nowNs);
    }
    d_->have = true;
    d_->prevNs = nowNs;
    d_->prevProcSec = procSec;
    d_->prevIdle = idle;
    d_->prevTot = tot;

    // /proc/self/statm: sayfa cinsinden size resident shared text lib data dt
    s.workingSetMB = s.privateMB = MVal::with(MState::Unsupported, nowNs);
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        unsigned long long sz = 0, rss = 0, shr = 0;
        if (std::fscanf(f, "%llu %llu %llu", &sz, &rss, &shr) == 3) {
            const double pg = double(sysconf(_SC_PAGESIZE)) / 1048576.0;
            s.workingSetMB = MVal::ok(double(rss) * pg, nowNs);
            s.privateMB = MVal::ok(double(rss > shr ? rss - shr : 0) * pg, nowNs);  // approximate (not verified)
        }
        std::fclose(f);
    }
    s.sysRamUsedPct = s.sysRamAvailMB = MVal::with(MState::Unsupported, nowNs);
    if (FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[128];
        unsigned long long total = 0, avail = 0;
        while (std::fgets(line, sizeof(line), f)) {
            std::sscanf(line, "MemTotal: %llu kB", &total);
            std::sscanf(line, "MemAvailable: %llu kB", &avail);
        }
        std::fclose(f);
        if (total) {
            s.sysRamUsedPct = MVal::ok((1.0 - double(avail) / double(total)) * 100.0, nowNs);
            s.sysRamAvailMB = MVal::ok(double(avail) / 1024.0, nowNs);
        }
    }
    s.batteryPct = s.onAc = MVal::with(MState::Unsupported, nowNs);
    return s;
}

struct GpuStats::Impl {};
GpuStats::GpuStats() : d_(new Impl) {}
GpuStats::~GpuStats() = default;
uint64_t GpuStats::openCostNs() const { return 0; }
void GpuStats::acquire() { ++subs_; }
void GpuStats::release() {
    if (subs_ > 0) --subs_;
}
GpuSample GpuStats::sample(uint64_t nowNs) {
    GpuSample r;
    const MState st = subs_ > 0 ? MState::Unsupported : MState::Inactive;
    for (int i = 0; i < kEngCount; ++i) r.procEng[i] = r.sysEng[i] = MVal::with(st, nowNs);
    r.vramLocalMB = r.vramSharedMB = MVal::with(st, nowNs);
    return r;
}

}  // namespace perf
