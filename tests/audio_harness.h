#pragma once
// =============================================================================
//  Common rig of the audio engine test/benchmark (no Qt)
//  - Allocation counter (global operator new is replaced: include this header in
//    EXACTLY ONE translation unit per executable)
//  - Speech-like deterministic signal generator
//  - Remote speaker packets (real Opus encoder, protocol body)
//  - Real time stepper, CPU/RAM measurement
// =============================================================================

#include "AudioEngine.h"
#include "Protocol.h"

#if __has_include(<opus.h>)
#include <opus.h>
#else
#include <opus/opus.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <psapi.h>
#  include <timeapi.h>
#else
#  include <sys/resource.h>
#  include <unistd.h>
#endif

// ----------------------------------------------------------- allocation counter
// Default: C malloc (inside Opus/RNNoise/SpeexDSP/miniaudio) not counted; only C++ new/delete.
// SONA_WRAP_MALLOC (Linux only, -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free):
// malloc/calloc/realloc/free calls of statically linked C libraries and product code are counted too
// (calls inside shared libc/libstdc++ excluded). scripts/test-audio-linux.sh "audio_cmalloc".
namespace harness {
inline std::atomic<uint64_t> gAllocs{0}, gFrees{0};
inline thread_local uint64_t tAllocs = 0, tFrees = 0;
} // namespace harness

#ifdef SONA_WRAP_MALLOC
extern "C" {
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void __real_free(void*);
void* __wrap_malloc(std::size_t n) {
    ++harness::tAllocs;
    harness::gAllocs.fetch_add(1, std::memory_order_relaxed);
    return __real_malloc(n);
}
void* __wrap_calloc(std::size_t a, std::size_t b) {
    ++harness::tAllocs;
    harness::gAllocs.fetch_add(1, std::memory_order_relaxed);
    return __real_calloc(a, b);
}
void* __wrap_realloc(void* p, std::size_t n) {
    ++harness::tAllocs;
    harness::gAllocs.fetch_add(1, std::memory_order_relaxed);
    return __real_realloc(p, n);
}
void __wrap_free(void* p) {
    if (p) {
        ++harness::tFrees;
        harness::gFrees.fetch_add(1, std::memory_order_relaxed);
    }
    __real_free(p);
}
}
#define SONA_RAW_MALLOC __real_malloc   // so new/delete are not counted twice
#define SONA_RAW_FREE __real_free
#else
#define SONA_RAW_MALLOC std::malloc
#define SONA_RAW_FREE std::free
#endif

void* operator new(std::size_t n) {
    ++harness::tAllocs;
    harness::gAllocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = SONA_RAW_MALLOC(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return operator new(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    ++harness::tAllocs;
    harness::gAllocs.fetch_add(1, std::memory_order_relaxed);
    return SONA_RAW_MALLOC(n ? n : 1);
}
void* operator new[](std::size_t n, const std::nothrow_t& t) noexcept { return operator new(n, t); }
void operator delete(void* p) noexcept {
    if (!p) return;
    ++harness::tFrees;
    harness::gFrees.fetch_add(1, std::memory_order_relaxed);
    SONA_RAW_FREE(p);
}
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { operator delete(p); }

namespace harness {

constexpr int kRate = 48000;
constexpr int k10 = 480;
constexpr int k20 = 960;

// -------------------------------------------------- speech-like signal
// Syllable envelope (~4 Hz), varying f0 (100-200 Hz), harmonics, sentence pauses.
// High quality fractional delay: 64 tap Blackman-Harris windowed sinc, 512 phases + linear interpolation.
// Echo/clock drift TEST MODEL; independent of the production aligner (ClockDrift.h, 16 taps).
struct HqInterp {
    static constexpr int kT = 32, kP = 512;
    static const std::vector<float>& table() {
        static const std::vector<float> tab = [] {
            std::vector<float> t(size_t(kP + 1) * 2 * kT);
            for (int p = 0; p <= kP; ++p) {
                const double f = double(p) / kP;
                for (int k = 0; k < 2 * kT; ++k) {
                    const double dd = double(k - (kT - 1)) - f;
                    const double x = M_PI * dd;
                    const double sn = std::fabs(dd) < 1e-12 ? 1.0 : std::sin(x) / x;
                    const double u = (dd + kT) / (2.0 * kT);   // 0..1
                    const double w = u <= 0 || u >= 1 ? 0.0
                        : 0.35875 - 0.48829 * std::cos(2 * M_PI * u) + 0.14128 * std::cos(4 * M_PI * u) -
                              0.01168 * std::cos(6 * M_PI * u);
                    t[size_t(p) * 2 * kT + size_t(k)] = float(sn * w);
                }
            }
            return t;
        }();
        return tab;
    }
    // line: circular buffer (absolute position % size); x: absolute (fractional) sample position
    static float at(const std::vector<float>& line, double x) {
        if (x < kT) return 0.0f;
        const auto& tab = table();
        const int64_t ip = int64_t(std::floor(x));
        const double ph = (x - double(ip)) * kP;
        const int p0 = std::min(int(ph), kP - 1);
        const float a = float(ph - p0);
        const float* c0 = &tab[size_t(p0) * 2 * kT];
        const float* c1 = c0 + 2 * kT;
        float acc = 0;
        for (int k = 0; k < 2 * kT; ++k) {
            const size_t idx = size_t(ip - (kT - 1) + k) % line.size();
            acc += line[idx] * (c0[k] + a * (c1[k] - c0[k]));
        }
        return acc;
    }
};

struct SpeechGen {
    explicit SpeechGen(uint32_t seed = 1, float amp = 0.25f) : seed_(seed), amp_(amp) {
        f0Base_ = 110.0 + double(seed % 7) * 14.0;
        rng_ = seed * 2654435761u + 1;
    }
    bool inPhrase(uint64_t n) const {
        const uint64_t period = uint64_t(kRate) * (2000 + (seed_ % 5) * 150) / 1000;
        const uint64_t on = period * 7 / 10;
        return (n + uint64_t(seed_) * 7919) % period < on;
    }
    float next() {
        const double t = double(n_) / kRate;
        const bool on = inPhrase(n_);
        ++n_;
        const double env = on ? 0.5 * (1.0 - std::cos(2 * M_PI * (4.0 + seed_ % 3 * 0.5) * t)) : 0.0;
        const double f0 = f0Base_ * (1.0 + 0.15 * std::sin(2 * M_PI * 0.7 * t + seed_));
        phase_ += 2 * M_PI * f0 / kRate;
        if (phase_ > 2 * M_PI * 1000) phase_ -= 2 * M_PI * 1000;
        double v = 0;
        for (int k = 1; k <= 16; ++k) {
            // rough formant: emphasis around 500 Hz and 1500 Hz
            const double fk = f0 * k;
            const double form = 1.0 / (1.0 + std::pow((fk - 500.0) / 300.0, 2)) +
                                0.6 / (1.0 + std::pow((fk - 1500.0) / 400.0, 2));
            v += std::sin(phase_ * k) * form / k;
        }
        rng_ = rng_ * 1664525u + 1013904223u;
        const double noise = (double(rng_ >> 8) / double(1 << 24) - 0.5) * 2e-3;
        return float(amp_ * env * v + noise);
    }
    void fill(float* out, int n) {
        for (int i = 0; i < n; ++i) out[i] = next();
    }
    uint64_t pos() const { return n_; }

private:
    uint32_t seed_;
    float amp_;
    double f0Base_;
    double phase_ = 0;
    uint64_t n_ = 0;
    uint32_t rng_;
};

// -------------------------------------------------- remote speaker packets
// Voice body (after the UDP header): seq u16, ts u32, flag u8, Opus
struct RemoteSpeaker {
    explicit RemoteSpeaker(uint32_t id, int seconds = 10, int frameSamples = k20) : id(id), frame(frameSamples) {
        int e = 0;
        OpusEncoder* enc = opus_encoder_create(kRate, 1, OPUS_APPLICATION_VOIP, &e);
        opus_encoder_ctl(enc, OPUS_SET_BITRATE(64000));
        opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
        opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(10));
        SpeechGen g(id);
        std::vector<float> pcm(static_cast<size_t>(frame));
        const int count = seconds * kRate / frame;
        for (int i = 0; i < count; ++i) {
            g.fill(pcm.data(), frame);
            uint8_t buf[1500];
            const int n = opus_encode_float(enc, pcm.data(), frame, buf, sizeof(buf));
            packets.emplace_back(buf, buf + (n > 0 ? n : 0));
        }
        opus_encoder_destroy(enc);
    }
    // writes the body of packet k into out (cyclic content; seq/ts continuous). Returns the length.
    size_t bodyFor(uint64_t k, uint8_t* out) const {
        const auto& p = packets[size_t(k % packets.size())];
        proto::putU16(out, uint16_t(k));
        proto::putU32(out + 2, uint32_t(k * uint64_t(frame)));
        out[6] = uint8_t(proto::VoiceSpeaking | (frame == k10 ? proto::VoiceFrame10ms : 0));
        std::copy(p.begin(), p.end(), out + 7);
        return 7 + p.size();
    }
    const std::vector<uint8_t>& nextBody() {
        body.resize(1600);
        body.resize(bodyFor(idx++, body.data()));
        return body;
    }
    uint32_t id;
    int frame;
    uint64_t idx = 0;
    std::vector<std::vector<uint8_t>> packets;
    std::vector<uint8_t> body;
};

// ------------------------------------------------------------ zamanlama
struct TimerRes {
#ifdef _WIN32
    TimerRes() { timeBeginPeriod(1); }
    ~TimerRes() { timeEndPeriod(1); }
#endif
};

inline void sleepUntil(std::chrono::steady_clock::time_point t) {
    // Sleep only (1 ms timer resolution): busy waiting would pollute the process CPU measurement.
    // Device callback timing may deviate ±1 ms (like a real WASAPI period).
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (t > now) std::this_thread::sleep_until(t);
}

// -------------------------------------------------------- CPU / bellek
inline double processCpuSeconds() {
#ifdef _WIN32
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    auto toS = [](FILETIME f) { return double((uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7; };
    return toS(k) + toS(u);
#else
    rusage r{};
    getrusage(RUSAGE_SELF, &r);
    return double(r.ru_utime.tv_sec + r.ru_stime.tv_sec) + double(r.ru_utime.tv_usec + r.ru_stime.tv_usec) * 1e-6;
#endif
}

inline double rssMiB() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));
    return double(pmc.WorkingSetSize) / (1024.0 * 1024.0);
#else
    long pages = 0, rss = 0;
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &rss) != 2) rss = 0;
        std::fclose(f);
    }
    return double(rss) * double(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

inline double us(uint64_t ns) { return double(ns) / 1000.0; }

} // namespace harness
