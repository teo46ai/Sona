// Windows: process/system resource measurements. No WMI; PDH only while there is a GPU subscription,
// loaded at run time (from the safe system directory).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>

#include "perf/SystemStats.h"

using Microsoft::WRL::ComPtr;

namespace perf {

// ============================ CoreSample ============================

struct SystemStats::Impl {
    bool have = false;
    uint64_t prevNs = 0;
    uint64_t prevProc = 0;  // 100 ns units (kernel+user)
    uint64_t prevIdle = 0, prevSys = 0;
    int cpus = 1;
};

static uint64_t ft64(const FILETIME& f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

SystemStats::SystemStats() : d_(new Impl) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    d_->cpus = int(si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1);
}
SystemStats::~SystemStats() = default;

CoreSample SystemStats::sampleCore(uint64_t nowNs) {
    CoreSample s;
    s.logicalCpus = d_->cpus;
    FILETIME c, e, k, u;
    FILETIME idle, sk, su;
    const bool okP = GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u) != 0;
    const bool okS = GetSystemTimes(&idle, &sk, &su) != 0;
    const uint64_t proc = okP ? ft64(k) + ft64(u) : 0;
    const uint64_t sysIdle = okS ? ft64(idle) : 0;
    const uint64_t sysTot = okS ? ft64(sk) + ft64(su) : 0;  // kernel time includes idle

    if (d_->have && nowNs > d_->prevNs) {
        const double dt100 = double(nowNs - d_->prevNs) / 100.0;  // ns → 100 ns
        if (okP && proc >= d_->prevProc)
            s.procCpuPct = MVal::ok(double(proc - d_->prevProc) / dt100 * 100.0, nowNs);
        else
            s.procCpuPct = MVal::with(okP ? MState::Warmup : MState::Unsupported, nowNs);
        if (okS && sysTot > d_->prevSys && sysIdle >= d_->prevIdle) {
            const double tot = double(sysTot - d_->prevSys);
            const double idl = double(sysIdle - d_->prevIdle);
            s.sysCpuPct = MVal::ok(std::clamp((1.0 - idl / tot) * 100.0, 0.0, 100.0), nowNs);
        } else {
            s.sysCpuPct = MVal::with(okS ? MState::Warmup : MState::Unsupported, nowNs);
        }
    } else {
        s.procCpuPct = MVal::with(okP ? MState::Warmup : MState::Unsupported, nowNs);
        s.sysCpuPct = MVal::with(okS ? MState::Warmup : MState::Unsupported, nowNs);
    }
    d_->have = true;
    d_->prevNs = nowNs;
    d_->prevProc = proc;
    d_->prevIdle = sysIdle;
    d_->prevSys = sysTot;

    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        s.workingSetMB = MVal::ok(double(pmc.WorkingSetSize) / 1048576.0, nowNs);
        s.privateMB = MVal::ok(double(pmc.PrivateUsage) / 1048576.0, nowNs);
    } else {
        s.workingSetMB = s.privateMB = MVal::with(MState::Unsupported, nowNs);
    }

    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        s.sysRamUsedPct = MVal::ok(double(ms.dwMemoryLoad), nowNs);
        s.sysRamAvailMB = MVal::ok(double(ms.ullAvailPhys) / 1048576.0, nowNs);
    } else {
        s.sysRamUsedPct = s.sysRamAvailMB = MVal::with(MState::Unsupported, nowNs);
    }

    SYSTEM_POWER_STATUS sp{};
    if (GetSystemPowerStatus(&sp)) {
        s.onAc = sp.ACLineStatus == 255 ? MVal::with(MState::Unsupported, nowNs)
                                        : MVal::ok(sp.ACLineStatus == 1 ? 1.0 : 0.0, nowNs);
        if ((sp.BatteryFlag & 128) || sp.BatteryLifePercent == 255)
            s.batteryPct = MVal::with(MState::Unsupported, nowNs);  // no battery / unknown
        else
            s.batteryPct = MVal::ok(double(sp.BatteryLifePercent), nowNs);
    } else {
        s.onAc = s.batteryPct = MVal::with(MState::Unsupported, nowNs);
    }
    return s;
}

// ============================ GpuStats ============================

namespace {

struct PdhApi {
    HMODULE lib = nullptr;
    decltype(&PdhOpenQueryW) open = nullptr;
    decltype(&PdhCloseQuery) close = nullptr;
    decltype(&PdhAddEnglishCounterW) add = nullptr;
    decltype(&PdhRemoveCounter) remove = nullptr;
    decltype(&PdhCollectQueryData) collect = nullptr;
    decltype(&PdhGetFormattedCounterArrayW) getArray = nullptr;

    bool load() {
        // From the system directory only (against DLL planting)
        lib = LoadLibraryExW(L"pdh.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return false;
        open = reinterpret_cast<decltype(open)>(GetProcAddress(lib, "PdhOpenQueryW"));
        close = reinterpret_cast<decltype(close)>(GetProcAddress(lib, "PdhCloseQuery"));
        add = reinterpret_cast<decltype(add)>(GetProcAddress(lib, "PdhAddEnglishCounterW"));
        remove = reinterpret_cast<decltype(remove)>(GetProcAddress(lib, "PdhRemoveCounter"));
        collect = reinterpret_cast<decltype(collect)>(GetProcAddress(lib, "PdhCollectQueryData"));
        getArray = reinterpret_cast<decltype(getArray)>(GetProcAddress(lib, "PdhGetFormattedCounterArrayW"));
        if (!open || !close || !add || !remove || !collect || !getArray) {
            unload();
            return false;
        }
        return true;
    }
    void unload() {
        if (lib) FreeLibrary(lib);
        *this = PdhApi();
    }
};

struct CounterSet {
    PDH_HCOUNTER proc = nullptr, sys = nullptr;
    bool valid() const { return proc && sys; }
};

struct EngAgg {
    char key[56];
    int type;
    double sum;
};

int engType(const wchar_t* name) {
    const wchar_t* p = wcsstr(name, L"engtype_");
    if (!p) return -1;
    p += 8;
    if (wcscmp(p, L"3D") == 0) return kEng3D;
    if (wcscmp(p, L"Copy") == 0) return kEngCopy;
    if (wcscmp(p, L"VideoEncode") == 0) return kEngEncode;
    if (wcscmp(p, L"VideoDecode") == 0) return kEngDecode;
    return -1;
}

// "…luid_0x…_phys_0_eng_3_engtype_3D" → "luid_0x…_phys_0_eng_3"
bool engKey(const wchar_t* name, char (&out)[56]) {
    const wchar_t* a = wcsstr(name, L"luid_");
    const wchar_t* b = wcsstr(name, L"_engtype_");
    if (!a || !b || b <= a || size_t(b - a) >= sizeof(out)) return false;
    size_t n = 0;
    for (const wchar_t* c = a; c < b; ++c) out[n++] = char(*c);
    out[n] = 0;
    return true;
}

}  // namespace

struct GpuStats::Impl {
    PdhApi api;
    PDH_HQUERY q = nullptr;
    CounterSet cur, pend;
    int pendCollects = 0;
    uint64_t lastRefreshNs = 0;
    bool pdhOk = false;
    bool primed = false;  // cur collected at least 2 times
    int curCollects = 0;
    std::vector<uint8_t> buf;
    std::vector<ComPtr<IDXGIAdapter3>> ads;
    EngAgg agg[96];
    int nAgg = 0;
    // Opening (cold PDH provider load ≈ 230 ms) on a one-off thread so it does not block the GUI
    std::thread worker;
    std::atomic<bool> ready{false};
    std::atomic<uint64_t> openNs{0};
    std::vector<GpuAdapterInfo> infoOut;  // the worker writes, the GUI copies after ready

    bool addSet(CounterSet& cs) {
        wchar_t pathProc[96];
        swprintf(pathProc, 96, L"\\GPU Engine(pid_%lu_*)\\Utilization Percentage", GetCurrentProcessId());
        if (api.add(q, pathProc, 0, &cs.proc) != ERROR_SUCCESS) cs.proc = nullptr;
        if (api.add(q, L"\\GPU Engine(*)\\Utilization Percentage", 0, &cs.sys) != ERROR_SUCCESS) cs.sys = nullptr;
        if (!cs.valid()) {
            dropSet(cs);
            return false;
        }
        return true;
    }
    void dropSet(CounterSet& cs) {
        if (cs.proc) api.remove(cs.proc);
        if (cs.sys) api.remove(cs.sys);
        cs = CounterSet();
    }
    // Read an array form counter: the buffer is reallocated only when it grows
    const PDH_FMT_COUNTERVALUE_ITEM_W* readArray(PDH_HCOUNTER c, DWORD& count) {
        DWORD size = DWORD(buf.size());
        count = 0;
        PDH_STATUS st = api.getArray(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count,
                                     size ? reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data()) : nullptr);
        if (st == PDH_MORE_DATA) {
            buf.resize(size_t(size) + size / 4 + 256);
            size = DWORD(buf.size());
            st = api.getArray(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count,
                              reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data()));
        }
        if (st != ERROR_SUCCESS) return nullptr;
        return reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    }
    static bool goodStatus(DWORD s) { return s == PDH_CSTATUS_VALID_DATA || s == PDH_CSTATUS_NEW_DATA; }

    void openAdapters(std::vector<GpuAdapterInfo>& info) {
        ads.clear();
        info.clear();
        ComPtr<IDXGIFactory1> f;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f)))) return;
        ComPtr<IDXGIAdapter1> a;
        for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
            DXGI_ADAPTER_DESC1 d{};
            if (FAILED(a->GetDesc1(&d)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
            GpuAdapterInfo gi;
            char nm[128] = {};
            WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, nm, int(sizeof(nm)) - 1, nullptr, nullptr);
            gi.name = nm;
            gi.vendorId = d.VendorId;
            gi.dedicatedVramMB = uint64_t(d.DedicatedVideoMemory) / 1048576;
            info.push_back(gi);
            ComPtr<IDXGIAdapter3> a3;
            if (SUCCEEDED(a.As(&a3))) ads.push_back(a3);
        }
    }
};

GpuStats::GpuStats() : d_(new Impl) {}
GpuStats::~GpuStats() {
    while (subs_ > 0) release();
}

uint64_t GpuStats::openCostNs() const { return d_->openNs.load(std::memory_order_relaxed); }

void GpuStats::acquire() {
    if (subs_++ > 0) return;
    Impl* d = d_.get();
    d->ready.store(false, std::memory_order_relaxed);
    d->worker = std::thread([d] {
        const uint64_t t0 = audiometrics::nowNs();
        d->openAdapters(d->infoOut);
        d->pdhOk = false;
        if (d->api.load() && d->api.open(nullptr, 0, &d->q) == ERROR_SUCCESS) {
            d->pdhOk = d->addSet(d->cur);
            d->lastRefreshNs = 0;  // set on the first sample
            d->curCollects = 0;
            if (d->pdhOk && d->api.collect(d->q) == ERROR_SUCCESS) d->curCollects = 1;  // base sample
        }
        d->openNs.store(audiometrics::nowNs() - t0, std::memory_order_relaxed);
        d->ready.store(true, std::memory_order_release);
    });
}

void GpuStats::release() {
    if (subs_ <= 0 || --subs_ > 0) return;
    if (d_->worker.joinable()) d_->worker.join();  // waits if opening is in progress (at most ~250 ms, only if closed right after opening)
    d_->ready.store(false, std::memory_order_relaxed);
    if (d_->q) {
        d_->api.close(d_->q);
        d_->q = nullptr;
    }
    d_->cur = d_->pend = CounterSet();
    d_->pendCollects = 0;
    d_->pdhOk = false;
    d_->api.unload();
    d_->ads.clear();
    std::vector<uint8_t>().swap(d_->buf);
}

GpuSample GpuStats::sample(uint64_t nowNs) {
    GpuSample r;
    if (subs_ <= 0) {
        for (int i = 0; i < kEngCount; ++i) r.procEng[i] = r.sysEng[i] = MVal::with(MState::Inactive, nowNs);
        r.vramLocalMB = r.vramSharedMB = MVal::with(MState::Inactive, nowNs);
        return r;
    }
    Impl& d = *d_;
    if (!d.ready.load(std::memory_order_acquire)) {  // opening in progress: Warmup (not 0)
        for (int i = 0; i < kEngCount; ++i) r.procEng[i] = r.sysEng[i] = MVal::with(MState::Warmup, nowNs);
        r.vramLocalMB = r.vramSharedMB = MVal::with(MState::Warmup, nowNs);
        return r;
    }
    if (adapters_.empty() && !d.infoOut.empty()) adapters_ = d.infoOut;
    if (d.lastRefreshNs == 0) d.lastRefreshNs = nowNs;
    const uint64_t t0 = audiometrics::nowNs();

    // ---- VRAM (per process, DXGI; vendor independent)
    if (d.ads.empty()) {
        r.vramLocalMB = r.vramSharedMB = MVal::with(MState::Unsupported, nowNs);
    } else {
        uint64_t local = 0, shared = 0;
        bool any = false;
        for (auto& a : d.ads) {
            DXGI_QUERY_VIDEO_MEMORY_INFO li{}, ni{};
            if (SUCCEEDED(a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &li)) &&
                SUCCEEDED(a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &ni))) {
                local += li.CurrentUsage;
                shared += ni.CurrentUsage;
                any = true;
            }
        }
        r.vramLocalMB = any ? MVal::ok(double(local) / 1048576.0, nowNs) : MVal::with(MState::Unsupported, nowNs);
        r.vramSharedMB = any ? MVal::ok(double(shared) / 1048576.0, nowNs) : MVal::with(MState::Unsupported, nowNs);
    }

    // ---- GPU engines (PDH)
    auto unsupported = [&] {
        for (int i = 0; i < kEngCount; ++i) r.procEng[i] = r.sysEng[i] = MVal::with(MState::Unsupported, nowNs);
    };
    if (!d.pdhOk) {
        unsupported();
        r.costNs = audiometrics::nowNs() - t0;
        cost_.record(r.costNs);
        return r;
    }

    // The match list is refreshed every 30 s: the new counter set is added while the old one stays (no gap)
    if (!d.pend.valid() && nowNs - d.lastRefreshNs >= 30ull * 1'000'000'000ull) {
        if (d.addSet(d.pend)) d.pendCollects = 0;
        d.lastRefreshNs = nowNs;
    }
    if (d.api.collect(d.q) != ERROR_SUCCESS) {
        unsupported();
        for (int i = 0; i < kEngCount; ++i) r.procEng[i].s = r.sysEng[i].s = MState::Stale;
        r.costNs = audiometrics::nowNs() - t0;
        cost_.record(r.costNs);
        return r;
    }
    ++d.curCollects;
    if (d.pend.valid()) ++d.pendCollects;

    if (d.curCollects < 2) {
        for (int i = 0; i < kEngCount; ++i) r.procEng[i] = r.sysEng[i] = MVal::with(MState::Warmup, nowNs);
    } else {
        double procMax[kEngCount] = {}, sysMax[kEngCount] = {};
        DWORD cnt = 0;
        // system: sum over processes per engine key → busiest engine by type
        d.nAgg = 0;
        int sysInst = 0;
        if (auto* it = d.readArray(d.cur.sys, cnt)) {
            for (DWORD i = 0; i < cnt; ++i) {
                if (!Impl::goodStatus(it[i].FmtValue.CStatus)) continue;
                const int t = engType(it[i].szName);
                char key[56];
                if (t < 0 || !engKey(it[i].szName, key)) continue;
                ++sysInst;
                int j = 0;
                for (; j < d.nAgg; ++j)
                    if (d.agg[j].type == t && std::strcmp(d.agg[j].key, key) == 0) break;
                if (j == d.nAgg) {
                    if (d.nAgg >= 96) continue;
                    std::memcpy(d.agg[j].key, key, sizeof(key));
                    d.agg[j].type = t;
                    d.agg[j].sum = 0;
                    ++d.nAgg;
                }
                d.agg[j].sum += it[i].FmtValue.doubleValue;
            }
            for (int j = 0; j < d.nAgg; ++j) sysMax[d.agg[j].type] = std::max(sysMax[d.agg[j].type], d.agg[j].sum);
        }
        // process: busiest engine instance by type
        if (auto* it = d.readArray(d.cur.proc, cnt)) {
            for (DWORD i = 0; i < cnt; ++i) {
                if (!Impl::goodStatus(it[i].FmtValue.CStatus)) continue;
                const int t = engType(it[i].szName);
                if (t >= 0) procMax[t] = std::max(procMax[t], it[i].FmtValue.doubleValue);
            }
        }
        if (sysInst == 0) {
            unsupported();  // the system counters give no sample at all: no GPU counters (VM/old driver)
        } else {
            for (int i = 0; i < kEngCount; ++i) {
                // No process instance = no use on that engine → 0 is valid (because the system counters work)
                r.procEng[i] = MVal::ok(std::min(procMax[i], 100.0), nowNs);
                r.sysEng[i] = MVal::ok(std::min(sysMax[i], 100.0), nowNs);
            }
        }
    }
    // Drop the old set once the new one has collected twice
    if (d.pend.valid() && d.pendCollects >= 2) {
        d.dropSet(d.cur);
        d.cur = d.pend;
        d.pend = CounterSet();
        d.pendCollects = 0;
    }
    r.costNs = audiometrics::nowNs() - t0;
    cost_.record(r.costNs);
    return r;
}

}  // namespace perf
