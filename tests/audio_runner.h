#pragma once
// =============================================================================
//  Real time scenario runner of the audio engine (shared by test + benchmark)
//
//  The production AudioEngine runs without devices (startHeadless); threads:
//    device : onCapture(480) + onPlayback(480) every 10 ms — in place of WASAPI/miniaudio
//    network: one voice packet per speaker every 20 ms (optional loss/jitter)
//    UI     : speakingUsers()+stats() every 50 ms; removeRemote/setUserVolume in churn mode
//    DSP    : the engine's own thread (production code)
//  SYNTHETIC: physical audio hardware, driver buffers and the OS audio stack are not measured.
// =============================================================================

#include "audio_harness.h"
#include "ClockDrift.h"
#ifdef TELSIZ_PERFPROBE   // bench_audio only: the real Performance Monitor collection code
#include "perf/PerfSourcesAudio.h"
#include "perf_probe.h"
#endif

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <random>

namespace harness {

struct RunCfg {
    int speakers = 0;
    double seconds = 5;
    bool lowLatency = false;
    bool churn = false;          // UI: storm of speaker removal/volume changes
    double lossPct = 0;
    double jitterMs = 0;         // exponential delay mean per packet
    double spikeAtSec = -1;      // network jump: what is sent during spikeMs from this moment arrives together
    double spikeMs = 0;
    double captureDriftPpm = 0;  // capture clock relative to playback (+: faster)
    // Drift model. Step: now and then 481/479 samples in the same 10 ms tick (iteration 5 model; behaves like
    // sample duplication/dropping). Frac: the capture callback is always 480 samples, its period
    // 10 ms/(1+ppm); microphone content is a fractional (high quality) resample of the speaker stream
    // — closer to a real ADC/DAC with separate clocks.
    enum class Drift { Step, Frac } driftModel = Drift::Step;
    double driftRampPpm = 0;     // Frac: the drift varies sinusoidally with ± this amplitude (temperature drift)
    double driftRampPeriodSec = 60;
    double cbJitterMs = 0;       // Frac: callback delay (exponential mean; the schedule does not drift, at most 5x)
    double stallAtSec = -1;      // Frac: no callbacks for stallMs from this moment, then they come back to back
    double stallMs = 0;
    bool farEndGated = false;
    bool driftComp = false;      // AudioEngine::Config::aecDriftComp (A-09; off like the production default)    // remote speakers talk only in alternate 4 s half periods
    bool stageTiming = false;
    int perfmon = 0;             // 0 none · 1 Performance Monitor panel closed · 2 panel open (REAL collection code, separate thread)
    int perfPeriodMs = 0;        // >0: force the interval (contention stress; not real use)
    bool echoCancel = true;
    bool noiseSuppression = true;
    bool capture = true;
    bool echoLoop = false;       // feed the played sound back into the microphone delayed/attenuated
    float echoGain = 0.5f;
    int echoDelayMs = 20;
    bool nearEnd = true;         // local speech in the microphone
    AudioEngine::VoiceMode mode = AudioEngine::VoiceMode::Continuous;
    float vadDb = -50.0f;
    double warmupSeconds = 1.0;  // measurement counters are reset after this time
    bool clipStorm = false;      // UI: continuous playClip + playCue
    bool deafen = false;
    uint32_t seed = 7;
    // A-09 causality measurement: engine diagnostic tap (formula margin for every frame)
    bool echoTap = false;
    // > 0: far end = impulse train with this interval (samples) (playClip, without Opus); for impulse verification.
    // Speakers still run (usually 0 is given).
    int impulsePeriod = 0;
    bool series = false;         // aligner metrics every 1 s (diagnostics; metrics() call)
    double capPhaseUs = 0;       // Frac: start phase of the capture schedule relative to playback (µs)
    int dspStallEvery = 0;       // > 0: the DSP sleeps dspStallMs on every Nth wakeup (double frame processing)
    int dspStallMs = 0;
    bool useAlign = false;       // true: aligner parameters 'align' (A-09 candidate)
    clockdrift::AlignerParams align;
};

struct AlignSeries {
    float t;
    double lag, fill, servoPpb;
    uint64_t raised, discard, underrun, stretch;
};

// Causality margin (playback stream samples): playback index of the reference sample given to Speex − playback index
// of the source of the echo in the same capture sample. ≥ 0 is causal (reference before/at the echo).
struct MarginSample {
    float t;        // capture sample time (s)
    float margin;   // formula margin (samples)
};
struct ImpulseCheck {
    double t;           // sn
    double trueMargin;  // impulse method: between the microphone peak and the reference peak (playback samples)
    double formula;     // formula margin at the same capture sample
};

struct RunResult {
    AudioEngine::Metrics m;
    double seconds = 0;
    double cpuPct = 0;           // process (all threads, runner included) / one core
    double engineCpuPct = 0;     // measured work of the engine: (playback + capture + DSP) time / real time
    double rssMiB = 0;
    uint64_t playbackCalls = 0, captureCalls = 0;
    uint64_t allocPlayback = 0, allocCapture = 0, allocDsp = 0;
    uint64_t freePlayback = 0;
    uint64_t netPackets = 0;
#ifdef TELSIZ_PERFPROBE
    ProbeResult probe;           // if perfmon>0 the collector's own cost/allocations
#endif
    float outPeak = 0;
    bool outNaN = false;
    double outRms = 0;
    std::vector<std::vector<uint8_t>> sent;  // voice packets sent (keepSent only)
    uint64_t captureSamples = 0;             // total samples given to capture
    std::vector<MarginSample> margins;       // echoTap only: formula margin per frame
    std::vector<ImpulseCheck> impulses;      // only when impulsePeriod > 0
    std::vector<AlignSeries> series;         // RunCfg::series only
    // from margins: min / mean / 1st percentile over [fromSec, ∞)
    void marginStats(double fromSec, double* mn, double* avg, double* p1) const {
        std::vector<float> v;
        for (const auto& s : margins)
            if (s.t >= fromSec) v.push_back(s.margin);
        if (v.empty()) { *mn = *avg = *p1 = std::nan(""); return; }
        double sum = 0;
        for (float x : v) sum += x;
        *avg = sum / double(v.size());
        *mn = *std::min_element(v.begin(), v.end());
        std::nth_element(v.begin(), v.begin() + long(v.size() / 100), v.end());
        *p1 = v[v.size() / 100];
    }
};

inline RunResult runScenario(const RunCfg& c, bool keepSent = false) {
    using clock = std::chrono::steady_clock;
    TimerRes tr;
    AudioEngine eng;
    AudioEngine::Config cfg;
    cfg.mode = c.mode;
    cfg.vadThresholdDb = c.vadDb;
    cfg.lowLatency = c.lowLatency;
    cfg.echoCancel = c.echoCancel;
    cfg.noiseSuppression = c.noiseSuppression;
    cfg.aecDriftComp = c.driftComp;
    if (c.useAlign) eng.setAlignerParamsForTesting(c.align);
    eng.startHeadless(cfg);
    eng.setStageTiming(c.stageTiming);

    RunResult res;
    std::mutex sentMu;
    std::atomic<uint64_t> sentCount{0};
    eng.setSender([&](const uint8_t* d, size_t n) {
        sentCount.fetch_add(1, std::memory_order_relaxed);
        if (keepSent) {
            std::lock_guard lk(sentMu);
            res.sent.emplace_back(d, d + n);
        }
    }, 1);
    eng.setTransmitEnabled(true);
#ifdef TELSIZ_PERFPROBE
    PerfProbe probe(PerfProbe::Mode(c.perfmon), c.perfPeriodMs,
                    [&](perf::PerfInputs& in) { perf::collectAudio(in.audio, eng, true, c.speakers > 0 ? 1 : 0); },
                    [] { return uint64_t(tAllocs); });
    probe.start();
#endif
    eng.setDeafened(c.deafen);
    if (c.echoTap || c.impulsePeriod > 0) eng.setEchoTapForTesting(true);
    if (c.dspStallEvery > 0) eng.setDspStallForTesting(c.dspStallEvery, c.dspStallMs);
    if (c.impulsePeriod > 0) {
        // stereo impulse train (0.5); volume/softClip in the linear region
        auto clip = std::make_shared<std::vector<float>>(size_t(c.seconds * kRate + kRate) * 2, 0.0f);
        for (size_t k = size_t(c.impulsePeriod); k * 2 + 1 < clip->size(); k += size_t(c.impulsePeriod))
            (*clip)[k * 2] = (*clip)[k * 2 + 1] = 0.5f;
        eng.playClip(clip, 1.0f);
    }

    std::vector<RemoteSpeaker> spk;
    spk.reserve(size_t(c.speakers));
    for (int i = 0; i < c.speakers; ++i) spk.emplace_back(uint32_t(100 + i), 10);

    // Network event schedule (arrival time, speaker, packet number)
    struct Ev { double atMs; int s; uint64_t k; };
    std::vector<Ev> evs;
    {
        std::mt19937 rng(c.seed);
        std::uniform_real_distribution<double> uni(0, 1);
        std::exponential_distribution<double> ex(c.jitterMs > 0 ? 1.0 / c.jitterMs : 1.0);
        const uint64_t perSpk = uint64_t(c.seconds * 50);
        for (int s = 0; s < c.speakers; ++s) {
            const double off = 3.0 + 17.0 * s / std::max(1, c.speakers);
            for (uint64_t k = 0; k < perSpk; ++k) {
                if (c.lossPct > 0 && uni(rng) * 100.0 < c.lossPct) continue;
                if (c.farEndGated && (k / 200) % 2 == 1) continue;   // 4 s speech / 4 s silence
                const double j = c.jitterMs > 0 ? ex(rng) : 0.0;
                double at = off + double(k) * 20.0 + j;
                const double sp = c.spikeAtSec * 1000.0;
                if (c.spikeAtSec >= 0 && double(k) * 20.0 >= sp && double(k) * 20.0 < sp + c.spikeMs)
                    at = off + sp + c.spikeMs + j;
                evs.push_back({at, s, k});
            }
        }
        std::sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.atMs < b.atMs; });
    }

    std::atomic<bool> stopFlag{false};
    std::atomic<bool> measuring{false};
    const auto t0 = clock::now() + std::chrono::milliseconds(20);
    std::atomic<uint64_t> otherThreadAllocs{0};

    // --- network
    std::thread net([&] {
        const uint64_t a0 = tAllocs;
        uint8_t buf[1600];
        for (const auto& e : evs) {
            if (stopFlag.load()) break;
            sleepUntil(t0 + std::chrono::microseconds(int64_t(e.atMs * 1000)));
            const size_t n = spk[size_t(e.s)].bodyFor(e.k, buf);
            uint64_t before = tAllocs;
            eng.onVoicePacket(spk[size_t(e.s)].id, buf, n);
            otherThreadAllocs += tAllocs - before;
            res.netPackets++;
        }
        (void)a0;
    });

    // --- UI
    std::thread ui([&] {
        const uint64_t a0 = tAllocs;
        std::mt19937 rng(c.seed + 1);
        auto clipBuf = std::make_shared<const std::vector<float>>(48000 * 2, 0.01f);
        int tick = 0;
        uint64_t last = tAllocs;
        while (!stopFlag.load()) {
            (void)eng.speakingUsers();
            (void)eng.stats();
            if (c.churn && c.speakers > 0) {
                const uint32_t id = uint32_t(100 + int(rng() % uint32_t(c.speakers)));
                if (tick % 2 == 0) eng.removeRemote(id);
                eng.setUserVolume(id, 0.5f + float(rng() % 100) / 100.0f);
            }
            if (c.clipStorm) {
                eng.playClip(std::make_shared<const std::vector<float>>(*clipBuf), 0.5f);
                if (tick % 5 == 0) eng.playCue(AudioEngine::Cue::Message, 0, 0.3f);
            }
            ++tick;
            otherThreadAllocs += tAllocs - last;
            last = tAllocs;
            std::this_thread::sleep_for(std::chrono::milliseconds(c.churn || c.clipStorm ? 10 : 50));
        }
        (void)a0;
    });

    // --- device (this thread): capture + playback
    SpeechGen nearGen(c.seed + 99);
    std::vector<float> mic(k10 + 8), out(size_t(k10) * 2);
    std::vector<float> echoLine(size_t(kRate), 0.0f);    // 1 s mono delay line
    size_t echoW = 0;
    const size_t echoDelay = size_t(c.echoDelayMs) * 48;
    double driftAcc = 0;
    double sumSq = 0;
    uint64_t sqN = 0;
    const uint64_t a0 = tAllocs;
    const uint64_t g0 = gAllocs.load();
    uint64_t warmA = 0, warmG = 0, warmOther = 0;
    double cpu0 = 0;
    const auto total = std::chrono::microseconds(int64_t(c.seconds * 1e6));
    const uint64_t ticks = uint64_t(total.count() / 10000);
    const uint64_t warmTicks = uint64_t(c.warmupSeconds * 100);
    auto warmReset = [&] {
        eng.resetMetrics();
        measuring = true;
        res.allocPlayback = res.allocCapture = res.freePlayback = 0;
        res.playbackCalls = res.captureCalls = 0;
        warmA = tAllocs;
        warmG = gAllocs.load();
        warmOther = otherThreadAllocs.load();
        cpu0 = processCpuSeconds();
        res.outPeak = 0;
        sumSq = 0;
        sqN = 0;
    };
    auto doPlayback = [&] {
        const uint64_t pa = tAllocs, pf = tFrees;
        eng.onPlayback(out.data(), k10);
        res.allocPlayback += tAllocs - pa;
        res.freePlayback += tFrees - pf;
        ++res.playbackCalls;
        for (int j = 0; j < k10; ++j) {
            const float l = out[size_t(j) * 2], r = out[size_t(j) * 2 + 1];
            if (std::isnan(l) || std::isnan(r)) res.outNaN = true;
            res.outPeak = std::max({res.outPeak, std::fabs(l), std::fabs(r)});
            sumSq += double(l) * l;
            ++sqN;
            echoLine[(echoW + size_t(j)) % echoLine.size()] = 0.5f * (l + r);
        }
        echoW += k10;
    };
    // Causality measurement: capture sample index k → position of the microphone sample in the playback stream
    // (echo source = position − echoDelay). Each capture callback is one segment: {k0, position0, increment}.
    struct CapSeg { uint64_t k0; double pos0, inc; };
    std::vector<CapSeg> capMap;
    const bool tap = c.echoTap || c.impulsePeriod > 0;
    if (tap) capMap.reserve(size_t(c.seconds * 110) + 16);
    auto capPosAt = [&](double k) {
        auto it = std::upper_bound(capMap.begin(), capMap.end(), k,
                                   [](double x, const CapSeg& s) { return x < double(s.k0); });
        if (it == capMap.begin()) return std::nan("");
        --it;
        return it->pos0 + (k - double(it->k0)) * it->inc;
    };
    std::vector<float> micAll;   // impulse mode only: all microphone samples
    if (c.impulsePeriod > 0) micAll.reserve(size_t(c.seconds * kRate) + 4096);
    std::vector<std::array<double, 3>> tapRecs;   // impulse mode: frame records
    std::vector<double> refPeaks;
    auto drainTap = [&] {
        if (!tap) return;
        double b[3 * 64];
        for (size_t got; (got = eng.readEchoTapFrames(b, 64)) > 0;)
            for (size_t r = 0; r < got; ++r) {
                const double cap0 = b[r * 3], refPos0 = b[r * 3 + 1], st = b[r * 3 + 2];
                const double src = capPosAt(cap0) - double(echoDelay);
                if (!std::isnan(src)) res.margins.push_back({float(cap0 / kRate), float(refPos0 - src)});
                if (c.impulsePeriod > 0) tapRecs.push_back({cap0, refPos0, st});
            }
        for (size_t got; (got = eng.readEchoTapPeaks(b, 64)) > 0;) refPeaks.insert(refPeaks.end(), b, b + got);
    };
    uint64_t nextSeriesSamples = kRate;
    auto sampleSeries = [&] {
        if (!c.series || res.captureSamples < nextSeriesSamples) return;
        nextSeriesSamples += kRate;
        const auto m = eng.metrics();
        res.series.push_back({float(double(res.captureSamples) / kRate), m.refLag, m.refFillAvg, m.aecServoPpm * 1000.0,
                              m.refRaisedSamples, m.refDiscard, m.refUnderrun, m.refStretchFrames});
    };
    const bool fracModel = c.driftModel == RunCfg::Drift::Frac;
    for (uint64_t i = 0; !fracModel && i < ticks; ++i) {
        sleepUntil(t0 + std::chrono::microseconds(int64_t(i) * 10000));
        if (i == warmTicks) warmReset();
        doPlayback();
        // capture (clock drift: now and then 1 sample more/less)
        if (c.capture) {
            int n = k10;
            driftAcc += c.captureDriftPpm * 1e-6 * k10;
            if (driftAcc >= 1.0) { n += 1; driftAcc -= 1.0; }
            else if (driftAcc <= -1.0) { n -= 1; driftAcc += 1.0; }
            for (int j = 0; j < n; ++j) {
                float v = c.nearEnd ? nearGen.next() : 0.0f;
                if (c.echoLoop) {
                    const size_t rd = (echoW + echoLine.size() * 4 - size_t(k10) - echoDelay + size_t(j)) % echoLine.size();
                    v += c.echoGain * echoLine[rd];
                }
                mic[size_t(j)] = v;
            }
            if (tap) capMap.push_back({res.captureSamples, double(i) * k10, 1.0});
            if (c.impulsePeriod > 0) micAll.insert(micAll.end(), mic.begin(), mic.begin() + n);
            const uint64_t ca = tAllocs;
            eng.onCapture(mic.data(), uint32_t(n));
            res.allocCapture += tAllocs - ca;
            ++res.captureCalls;
            res.captureSamples += uint64_t(n);
            drainTap();
            sampleSeries();
        }
    }
    if (fracModel) {
        // Separate clocks: playback every 10 ms, capture with period 10 ms/(1+ε(t)), 480 samples each.
        // Microphone sample m takes, from the fractional position of the playback stream (matching m's real time),
        // the point the echo delay behind, with a 64 tap windowed sinc (independent of the production AEC
        // aligner, a higher quality model).
        auto echoAt = [&](double x) { return HqInterp::at(echoLine, x); };   // x: absolute playback sample position
        std::mt19937 jr(c.seed + 5);
        std::exponential_distribution<double> jex(c.cbJitterMs > 0 ? 1.0 / c.cbJitterMs : 1.0);
        auto actualUs = [&](double schedUs) {
            double a = schedUs;
            if (c.stallAtSec >= 0 && schedUs >= c.stallAtSec * 1e6 && schedUs < (c.stallAtSec * 1e6 + c.stallMs * 1000))
                a = c.stallAtSec * 1e6 + c.stallMs * 1000;
            if (c.cbJitterMs > 0) a += std::min(jex(jr), 5 * c.cbJitterMs) * 1000.0;
            return a;
        };
        auto eps = [&](double tUs) {
            double e = c.captureDriftPpm;
            if (c.driftRampPpm != 0) e += c.driftRampPpm * std::sin(2 * M_PI * tUs * 1e-6 / c.driftRampPeriodSec);
            return e * 1e-6;
        };
        uint64_t pi = 0;
        double tCap = c.capPhaseUs;               // schedule time of the next capture callback (µs)
        double capPos = c.capPhaseUs * 0.048;     // position of the next microphone sample in the playback stream (samples)
        const double totalUs = double(ticks) * 10000.0;
        while (true) {
            const double tPlay = double(pi) * 10000.0;
            const bool play = tPlay <= tCap || !c.capture;
            const double sched = play ? tPlay : tCap;
            if (sched >= totalUs) break;
            sleepUntil(t0 + std::chrono::microseconds(int64_t(actualUs(sched))));
            if (play) {
                if (pi == warmTicks) warmReset();
                doPlayback();
                ++pi;
                continue;
            }
            const double e = eps(tCap);
            if (tap) capMap.push_back({res.captureSamples, capPos, 1.0 / (1.0 + e)});
            for (int j = 0; j < k10; ++j) {
                float v = c.nearEnd ? nearGen.next() : 0.0f;
                if (c.echoLoop) v += c.echoGain * echoAt(capPos - double(echoDelay));
                mic[size_t(j)] = v;
                capPos += 1.0 / (1.0 + e);
            }
            tCap += 10000.0 / (1.0 + e);
            if (c.impulsePeriod > 0) micAll.insert(micAll.end(), mic.begin(), mic.begin() + k10);
            const uint64_t ca = tAllocs;
            eng.onCapture(mic.data(), uint32_t(k10));
            res.allocCapture += tAllocs - ca;
            ++res.captureCalls;
            res.captureSamples += uint64_t(k10);
            drainTap();
            sampleSeries();
        }
    }
    const double cpu1 = processCpuSeconds();
    stopFlag = true;
    net.join();
    ui.join();
    // short wait for the DSP queue to drain
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    drainTap();
    if (c.impulsePeriod > 0) {
        // Impulse verification (independent of the formula): the peak km of the same impulse in the microphone and its peak kr
        // in the reference given to Speex (both capture sample indexes). True margin = difference of the playback
        // positions of the microphone samples at km and at kr (echo source at km = impulse = reference at kr).
        std::vector<double> micPeaks;
        const float thr = 0.3f * c.echoGain;
        for (size_t k = 2; k + 2 < micAll.size(); ++k) {
            const float y = micAll[k];
            if (y < thr || y < micAll[k - 1] || y <= micAll[k + 1]) continue;
            bool isMax = true;
            for (size_t q = (k > 24 ? k - 24 : 0); q < std::min(micAll.size(), k + 25) && isMax; ++q)
                isMax = micAll[q] <= y;
            if (!isMax) continue;
            const double a = micAll[k - 1], b = y, cc = micAll[k + 1], den = a - 2 * b + cc;
            micPeaks.push_back(double(k) + (std::fabs(den) > 1e-12 ? 0.5 * (a - cc) / den : 0.0));
        }
        size_t mi = 0;
        for (double kr : refPeaks) {
            while (mi < micPeaks.size() && micPeaks[mi] < kr - double(c.impulsePeriod) / 2) ++mi;
            if (mi >= micPeaks.size() || std::fabs(micPeaks[mi] - kr) > double(c.impulsePeriod) / 2) continue;
            const double km = micPeaks[mi];
            const double trueM = capPosAt(km) - capPosAt(kr);
            // formula: the frame record containing kr
            auto it = std::upper_bound(tapRecs.begin(), tapRecs.end(), kr,
                                       [](double x, const std::array<double, 3>& r) { return x < r[0]; });
            if (it == tapRecs.begin()) continue;
            --it;
            const double refPos = (*it)[1] + (kr - (*it)[0]) * (*it)[2];
            const double formula = refPos - (capPosAt(kr) - double(echoDelay));
            if (!std::isnan(trueM) && !std::isnan(formula)) res.impulses.push_back({kr / kRate, trueM, formula});
        }
    }
#ifdef TELSIZ_PERFPROBE
    res.probe = probe.stop();
#endif
    res.m = eng.metrics();
    res.seconds = double(ticks - warmTicks) / 100.0;
    res.cpuPct = 100.0 * (cpu1 - cpu0) / res.seconds;
    {
        auto tot = [](const AudioEngine::Metrics::Sum& s) { return s.mean * double(s.count); };
        res.engineCpuPct = 100.0 * (tot(res.m.playback) + tot(res.m.capture) + tot(res.m.dspFrame)) / 1e9 / res.seconds;
    }
    res.rssMiB = rssMiB();
    res.outRms = sqN ? std::sqrt(sumSq / double(sqN)) : 0;
    // allocations of the DSP (and other) threads: total - device - network - UI
    {
        const uint64_t devA = tAllocs - warmA;
        const uint64_t gl = gAllocs.load() - warmG;
        const uint64_t oth = otherThreadAllocs.load() - warmOther;
        res.allocDsp = gl > devA + oth ? gl - devA - oth : 0;
        (void)a0;
        (void)g0;
    }
    eng.setSender(nullptr, 0);
    eng.stop();
    return res;
}

} // namespace harness
