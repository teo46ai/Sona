// =============================================================================
//  bench_audio — audio engine performance benchmark (no Qt, production code)
//
//    bench_audio all [repeat=3]       all scenarios (markdown table)
//    bench_audio stages [s=10]        DSP stage costs (20 ms and 10 ms)
//    bench_audio mix N [s=6]          mixing N speakers
//    bench_audio churn N [s=6]        N speakers + UI lock storm
//    bench_audio profile              10 ms / 20 ms Opus profile comparison
//    bench_audio quality              Opus 10/20 ms SNR (lossless and 5% loss)
//    bench_audio aec [s=10] [step|frac|both] [on|off|both]  AEC ERLE / clock drift (0..±500 ppm),
//                                     convergence; last argument A-09 compensation (default on)
//    bench_audio aecsim [s=120] [sweep|prof|delay|long|all]  AEC component simulation (virtual time, fast)
//    bench_audio aecprof [s=60] [on|off|both]  AEC: jitter, stall, varying drift, double talk
//    bench_audio hw [s=15] [--load N] [--proaudio]  PHYSICAL: default devices (output volume 0) + passive ppm;
//                                     N busy threads of load, WASAPI MMCSS "Pro Audio" (A-10 measurement)
//    bench_audio wakeup [s=120]       A-11: lost wakeup (count of capture→send > 5 ms)
//    bench_audio hwaec <in|-> <out|-> [s=90] [on|off|both]  PHYSICAL AEC: far end is AUDIBLE, quiet room
//    bench_audio hwloss <in> <out|-> [s=60] [mute]  PHYSICAL A-08/A-12: unplug/plug the microphone during the run
//    bench_audio aecdiag [s=60] [echo ms=20] [on|off|both]  A-09 diagnosis: ERLE, causality margin, delay
//                                     events; AEC_PPM, AEC_SERIES, AEC_PHASE_US, AEC_STALL, AEC_CAND
//
//  SYNTHETIC: physical sound card, driver buffer and OS audio stack are not measured.
// =============================================================================
#include "aec_sim.h"
#include "audio_runner.h"

#include <cstring>
#include <string>

using namespace harness;

namespace {

const char* kStageNames[AudioEngine::kStageCount] = {"AEC (Speex)", "High pass", "Transient suppression",
                                                     "RNNoise", "Level+gate", "Opus kodlama"};

void row(const char* name, const AudioEngine::Metrics::Sum& s, double budgetUs = 0) {
    std::printf("| %-26s | %8llu | %8.1f | %8.1f | %8.1f | %8.1f | %9.1f |", name, (unsigned long long)s.count,
                s.mean / 1000.0, us(s.p50), us(s.p95), us(s.p99), us(s.max));
    if (budgetUs > 0) std::printf(" %6.2f%% |", 100.0 * (s.mean / 1000.0) / budgetUs);
    else std::printf("    —    |");
    std::printf(" %5llu |\n", (unsigned long long)s.over);
}

void header(const char* title) {
    std::printf("\n### %s\n\n", title);
    std::printf("| %-26s | %8s | %8s | %8s | %8s | %8s | %9s | %7s | %5s |\n", "Measure (µs)", "count", "ort", "p50",
                "p95", "p99", "maks", "budget", "overrun");
    std::printf("|---|---:|---:|---:|---:|---:|---:|---:|---:|\n");
}

void printRun(const char* title, const RunResult& r) {
    header(title);
    row("playback callback", r.m.playback, 10000);
    row("capture callback", r.m.capture, 10000);
    row("DSP / 10 ms frame", r.m.dspFrame, 10000);
    row("capture→send", r.m.captureToSend);
    row("receive→decode (jitter)", r.m.jbDelay);
    row("playback: lock wait", r.m.playLockWait);
    row("playback: lock hold", r.m.playLockHold);
    row("net: lock wait", r.m.netLockWait);
    row("net: lock hold", r.m.netLockHold);
    row("UI: kilit tutma", r.m.ctlLockHold);
    std::printf("\nduration %.1f s · engine CPU %.2f%% · process CPU %.1f%% (runner included) · RSS %.1f MiB · allocations: playback %llu/%llu calls,"
                "capture %llu, DSP+other %llu (%.2f/frame) · free in playback %llu\n",
                r.seconds, r.engineCpuPct, r.cpuPct, r.rssMiB, (unsigned long long)r.allocPlayback,
                (unsigned long long)r.playbackCalls, (unsigned long long)r.allocCapture,
                (unsigned long long)r.allocDsp, r.m.dspFrame.count ? double(r.allocDsp) / double(r.m.dspFrame.count) : 0.0,
                (unsigned long long)r.freePlayback);
    std::printf("ring: capture max %llu samples, AEC ref max %llu · overflow %llu · latency drop %llu · ref missing %llu"
                "/ surplus %llu · jb: lost %llu late %llu catch-up drop %llu drain PLC %llu · packets %llu (%.1f/s),"
                "%.1f kbps (without UDP/IP)\n",
                (unsigned long long)r.m.captureRingMax, (unsigned long long)r.m.refRingMax,
                (unsigned long long)r.m.captureOverflow, (unsigned long long)r.m.captureLatencyDrop,
                (unsigned long long)r.m.refUnderrun, (unsigned long long)r.m.refDiscard,
                (unsigned long long)r.m.jbLost, (unsigned long long)r.m.jbLate,
                (unsigned long long)r.m.jbCatchupDrop, (unsigned long long)r.m.jbUnderrunPlc,
                (unsigned long long)r.m.packetsSent, double(r.m.packetsSent) / r.seconds,
                double(r.m.bytesSent) * 8.0 / 1000.0 / r.seconds);
}

void benchStages(double sec) {
    for (bool ll : {false, true}) {
        RunCfg c;
        c.speakers = 1;           // there must be sound on the speaker for the AEC reference
        c.seconds = sec;
        c.lowLatency = ll;
        c.stageTiming = true;
        c.echoLoop = true;
        auto r = runScenario(c);
        header(ll ? "DSP stages — 10 ms Opus (lowLatency)" : "DSP stages — 20 ms Opus (default)");
        for (int i = 0; i < AudioEngine::kStageCount; ++i)
            row(kStageNames[i], r.m.stage[i], i == AudioEngine::StageEncode ? (ll ? 10000 : 20000) : 10000);
        row("DSP / 10 ms frame (total)", r.m.dspFrame, 10000);
        row("capture→send", r.m.captureToSend);
    }
}

RunResult benchMix(int n, double sec, bool churn, int rep) {
    RunCfg c;
    c.speakers = n;
    c.seconds = sec;
    c.churn = churn;
    c.seed = uint32_t(7 + rep);
    return runScenario(c);
}

// Performance Monitor cost: base (no monitor) / panel closed / panel open, PAIRED repeats
// (three in a row per round, order rotated). Probe = REAL PerfCollector + SystemStats + GpuStats + collectAudio,
// on a separate thread; periodMs>0 is contention stress (not real use).
double medianOf(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}
void benchPerfCmp(int speakers, double sec, int reps, int periodMs) {
    const char* names[3] = {"base (no monitor)", "panel closed", "panel open"};
    std::vector<RunResult> rs[3];
    for (int rep = 0; rep < reps; ++rep)
        for (int k = 0; k < 3; ++k) {
            const int mode = (k + rep) % 3;   // rotate the order (so warm-up/thermal drift is not charged to one mode)
            RunCfg c;
            c.speakers = speakers;
            c.seconds = sec;
            c.churn = true;
            c.seed = uint32_t(7 + rep);
            c.perfmon = mode;
            c.perfPeriodMs = periodMs;
            rs[mode].push_back(runScenario(c));
        }
    std::printf("\n### Performance Monitor cost — %d speakers + UI storm, %.0f s × %d paired runs, %s\n\n",
                speakers, sec, reps, periodMs > 0 ? "FORCED interval (stress)" : "real interval (closed ≈1.9 s, open ≈0.9 s + GPU)");
    std::printf("| metric (median of runs; [min–max]) | %s | %s | %s |\n|---|---|---|---|\n", names[0], names[1], names[2]);
    auto line = [&](const char* name, auto get, const char* fmt) {
        std::printf("| %s |", name);
        for (int m = 0; m < 3; ++m) {
            std::vector<double> v;
            for (auto& r : rs[m]) v.push_back(get(r));
            char a[64], b[64], c[64];
            std::snprintf(a, sizeof a, fmt, medianOf(v));
            std::snprintf(b, sizeof b, fmt, *std::min_element(v.begin(), v.end()));
            std::snprintf(c, sizeof c, fmt, *std::max_element(v.begin(), v.end()));
            std::printf(" %s [%s–%s] |", a, b, c);
        }
        std::printf("\n");
    };
    line("capture callback p99 (µs)", [](const RunResult& r) { return us(r.m.capture.p99); }, "%.1f");
    line("playback callback p99 (µs)", [](const RunResult& r) { return us(r.m.playback.p99); }, "%.1f");
    line("playback callback max (µs)", [](const RunResult& r) { return us(r.m.playback.max); }, "%.1f");
    line("DSP/10 ms frame p99 (µs)", [](const RunResult& r) { return us(r.m.dspFrame.p99); }, "%.1f");
    line("remoteMutex_ wait (playback) p99 (µs)", [](const RunResult& r) { return us(r.m.playLockWait.p99); }, "%.2f");
    line("remoteMutex_ wait (playback) max (µs)", [](const RunResult& r) { return us(r.m.playLockWait.max); }, "%.1f");
    line("remoteMutex_ wait (net) p99 (µs)", [](const RunResult& r) { return us(r.m.netLockWait.p99); }, "%.2f");
    line("remoteMutex_ wait (net) max (µs)", [](const RunResult& r) { return us(r.m.netLockWait.max); }, "%.1f");
    line("playback budget overruns (count)", [](const RunResult& r) { return double(r.m.playback.over); }, "%.0f");
    line("capture budget overruns (count)", [](const RunResult& r) { return double(r.m.capture.over); }, "%.0f");
    line("capture ring overrun", [](const RunResult& r) { return double(r.m.captureOverflow); }, "%.0f");
    line("jb drain PLC (underrun)", [](const RunResult& r) { return double(r.m.jbUnderrunPlc); }, "%.0f");
    line("allocations in playback (count)", [](const RunResult& r) { return double(r.allocPlayback); }, "%.0f");
    line("allocations in capture (count)", [](const RunResult& r) { return double(r.allocCapture); }, "%.0f");
    line("process CPU % (runner included)", [](const RunResult& r) { return r.cpuPct; }, "%.2f");
    line("motor CPU %", [](const RunResult& r) { return r.engineCpuPct; }, "%.3f");
    // paired difference (same round number): mode − base
    for (int m = 1; m < 3; ++m) {
        std::vector<double> d;
        for (size_t i = 0; i < rs[m].size(); ++i) d.push_back(rs[m][i].cpuPct - rs[0][i].cpuPct);
        std::printf("\nPaired process CPU difference (%s − base), points:", names[m]);
        for (double x : d) std::printf("%+.2f ", x);
        std::printf("→ medyan %+.2f\n", medianOf(d));
    }
    std::printf("\nCollector SELF measurement (on the probe thread, collect+compute only; NOT the total monitoring cost):\n\n");
    std::printf("| mode | ticks (count) | mean µs | p95 µs | p99 µs | max µs | allocations/tick after warm-up (total/tick; max) | GPU subscribed | GPU valid |\n|---|---:|---:|---:|---:|---:|---|---:|---|\n");
    for (int m = 1; m < 3; ++m) {
        ProbeResult a{};
        double mean = 0, p95 = 0, p99 = 0, mx = 0;
        for (auto& r : rs[m]) {
            a.ticks += r.probe.ticks;
            a.allocTicks += r.probe.allocTicks;
            a.allocTotal += r.probe.allocTotal;
            a.allocMax = std::max(a.allocMax, r.probe.allocMax);
            mean += r.probe.costMeanUs * double(r.probe.ticks);
            p95 = std::max(p95, r.probe.costP95Us);
            p99 = std::max(p99, r.probe.costP99Us);
            mx = std::max(mx, r.probe.costMaxUs);
            a.gpuSubscribersSeen = std::max(a.gpuSubscribersSeen, r.probe.gpuSubscribersSeen);
            a.anyGpuValid = a.anyGpuValid || r.probe.anyGpuValid;
        }
        std::printf("| %s | %llu | %.1f | %.1f | %.1f | %.1f | %.2f (%llu; maks %llu) | %llu | %s |\n", names[m],
                    (unsigned long long)a.ticks, a.ticks ? mean / double(a.ticks) : 0.0, p95, p99, mx,
                    a.allocTicks ? double(a.allocTotal) / double(a.allocTicks) : 0.0, (unsigned long long)a.allocTotal,
                    (unsigned long long)a.allocMax, (unsigned long long)a.gpuSubscribersSeen, a.anyGpuValid ? "evet" : "no");
    }
}

// Opus 10/20 ms quality: speech-like signal, delay aligned SNR
double opusSnr(int frame, double lossPct, double* kbps) {
    int e = 0;
    OpusEncoder* enc = opus_encoder_create(kRate, 1, OPUS_APPLICATION_VOIP, &e);
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(64000));
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(10));
    opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(10));
    opus_encoder_ctl(enc, OPUS_SET_BANDWIDTH(OPUS_BANDWIDTH_FULLBAND));
    OpusDecoder* dec = opus_decoder_create(kRate, 1, &e);
    SpeechGen g(3);
    const int total = kRate * 10;
    std::vector<float> in(static_cast<size_t>(total)), out(static_cast<size_t>(total), 0.0f);
    g.fill(in.data(), total);
    std::vector<std::vector<uint8_t>> pk;
    uint64_t bytes = 0;
    for (int p = 0; p + frame <= total; p += frame) {
        uint8_t b[1500];
        const int n = opus_encode_float(enc, in.data() + p, frame, b, sizeof(b));
        pk.emplace_back(b, b + std::max(n, 0));
        bytes += size_t(std::max(n, 0));
    }
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> uni(0, 1);
    std::vector<bool> lost(pk.size());
    for (size_t i = 0; i < pk.size(); ++i) lost[i] = uni(rng) * 100 < lossPct;
    for (size_t i = 0; i < pk.size(); ++i) {
        float* o = out.data() + i * size_t(frame);
        if (!lost[i]) opus_decode_float(dec, pk[i].data(), opus_int32(pk[i].size()), o, frame, 0);
        else if (i + 1 < pk.size() && !lost[i + 1])
            opus_decode_float(dec, pk[i + 1].data(), opus_int32(pk[i + 1].size()), o, frame, 1);
        else opus_decode_float(dec, nullptr, 0, o, frame, 0);
    }
    // find the delay (Opus lookahead) by highest correlation
    int best = 0;
    double bestC = -1e30;
    for (int lag = 0; lag < 960; ++lag) {
        double cc = 0;
        for (int i = kRate; i < kRate * 3; ++i) cc += double(in[size_t(i)]) * out[size_t(i + lag)];
        if (cc > bestC) { bestC = cc; best = lag; }
    }
    double sig = 0, err = 0;
    for (int i = kRate; i < total - 960; ++i) {
        const double a = in[size_t(i)], b = out[size_t(i + best)];
        sig += a * a;
        err += (a - b) * (a - b);
    }
    opus_encoder_destroy(enc);
    opus_decoder_destroy(dec);
    if (kbps) *kbps = double(bytes) * 8.0 / 10.0 / 1000.0;
    return 10.0 * std::log10(sig / std::max(err, 1e-12));
}

void benchQuality() {
    std::printf("\n### Opus quality (SNR, speech-like signal, 64 kbps, FEC on)\n\n");
    std::printf("| frame | loss | SNR (dB) | payload (kbps) |\n|---|---:|---:|---:|\n");
    for (int f : {480, 960})
        for (double l : {0.0, 5.0}) {
            double kb = 0;
            const double snr = opusSnr(f, l, &kb);
            std::printf("| %d ms | %%%.0f | %.2f | %.1f |\n", f / 48, l, snr, kb);
        }
}

void benchProfile(double sec) {
    std::printf("\n### 10 ms / 20 ms Opus profile (capture path only, continuous mode)\n\n");
    std::printf("| profile | capture→send mean/p99/max (µs) | DSP mean (µs/10ms) | packets/s | kbps (headers included)"
                "| kbps + UDP/IPv4 | motor CPU %% |\n|---|---|---:|---:|---:|---:|---:|\n");
    for (bool ll : {false, true}) {
        RunCfg c;
        c.seconds = sec;
        c.lowLatency = ll;
        auto r = runScenario(c);
        const double pps = double(r.m.packetsSent) / r.seconds;
        const double kbps = double(r.m.bytesSent) * 8.0 / 1000.0 / r.seconds;
        std::printf("| %s | %.0f / %.0f / %.0f | %.1f | %.1f | %.1f | %.1f | %.1f |\n", ll ? "10 ms" : "20 ms",
                    r.m.captureToSend.mean / 1000.0, us(r.m.captureToSend.p99), us(r.m.captureToSend.max),
                    r.m.dspFrame.mean / 1000.0, pps, kbps, kbps + pps * 28 * 8 / 1000.0, r.engineCpuPct);
    }
}

// AEC echo suppression (ERLE) - sensitivity to capture/playback clock drift. Echo path: 20 ms, 0.5 gain.
double sentEnergyDb(const RunResult& r, double fromSec) {
    int e = 0;
    OpusDecoder* dec = opus_decoder_create(kRate, 1, &e);
    std::vector<float> pcm(5760);
    double acc = 0;
    uint64_t n = 0;
    uint32_t ts0 = 0;
    bool first = true;
    for (const auto& p : r.sent) {
        const uint8_t* b = p.data() + proto::kUdpHeaderSize;
        const uint32_t ts = proto::getU32(b + 2);
        if (first) { ts0 = ts; first = false; }
        const int got = opus_decode_float(dec, p.data() + proto::kAudioHeaderSize,
                                          opus_int32(p.size() - proto::kAudioHeaderSize), pcm.data(), 5760, 0);
        if (double(ts - ts0) / kRate < fromSec) continue;
        for (int i = 0; i < got; ++i) acc += double(pcm[size_t(i)]) * pcm[size_t(i)];
        n += size_t(std::max(got, 0));
    }
    opus_decoder_destroy(dec);
    return n ? 10.0 * std::log10(acc / double(n) + 1e-20) : -200.0;
}

// Energy per window of the sent sound (dB), by packet timestamp (capture sample clock)
std::vector<double> sentEnergySeries(const RunResult& r, double winSec) {
    int e = 0;
    OpusDecoder* dec = opus_decoder_create(kRate, 1, &e);
    std::vector<float> pcm(5760);
    std::vector<double> acc;
    std::vector<uint64_t> cnt;
    uint32_t ts0 = 0;
    bool first = true;
    for (const auto& p : r.sent) {
        const uint8_t* b = p.data() + proto::kUdpHeaderSize;
        const uint32_t ts = proto::getU32(b + 2);
        if (first) { ts0 = ts; first = false; }
        const int got = opus_decode_float(dec, p.data() + proto::kAudioHeaderSize,
                                          opus_int32(p.size() - proto::kAudioHeaderSize), pcm.data(), 5760, 0);
        const size_t w = size_t(double(ts - ts0) / kRate / winSec);
        if (w >= acc.size()) { acc.resize(w + 1, 0.0); cnt.resize(w + 1, 0); }
        for (int i = 0; i < got; ++i) acc[w] += double(pcm[size_t(i)]) * pcm[size_t(i)];
        cnt[w] += uint64_t(std::max(got, 0));
    }
    opus_decoder_destroy(dec);
    std::vector<double> db(acc.size());
    for (size_t i = 0; i < acc.size(); ++i) db[i] = cnt[i] ? 10.0 * std::log10(acc[i] / double(cnt[i]) + 1e-20) : -200.0;
    return db;
}

// Convergence: the first moment in the window ERLE series after which all windows stay above "final value - 3 dB".
// Final value = mean of the last 25% windows. Returned: seconds (window start).
double convergenceSec(const std::vector<double>& off, const std::vector<double>& on, double winSec, double* finalDb) {
    const size_t n = std::min(off.size(), on.size());
    if (n < 4) { if (finalDb) *finalDb = 0; return -1; }
    std::vector<double> erle(n);
    for (size_t i = 0; i < n; ++i) erle[i] = off[i] - on[i];
    double fin = 0;
    const size_t from = n - n / 4;
    for (size_t i = from; i < n; ++i) fin += erle[i];
    fin /= double(n - from);
    if (finalDb) *finalDb = fin;
    size_t k = n;
    while (k > 0 && erle[k - 1] >= fin - 3.0) --k;
    return double(k) * winSec;
}

struct AecRun {
    RunResult off, on;
    double erle = 0, convSec = 0, finalDb = 0;
    bool comp = true;
};

RunCfg aecCfg(double sec, double ppm, RunCfg::Drift model) {
    RunCfg c;
    c.speakers = 2;
    c.seconds = sec;
    c.echoLoop = true;
    c.nearEnd = false;
    c.noiseSuppression = false;   // effect of the AEC only
    c.captureDriftPpm = ppm;
    c.driftModel = model;
    c.warmupSeconds = 0.5;
    c.stageTiming = true;
    return c;
}

void printAecHeader(const char* title) {
    std::printf("\n### %s\n\n", title);
    std::printf("| scenario | model | compensation | ERLE second half (dB) | convergence (s) | final ERLE (dB) | ref missing | ref surplus"
                "| ref max | ref mean | AEC mean / p99 µs | estimate: capture-playback ppm | applied ppm |\n"
                "|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|\n");
}

void printAecRow(const char* name, const char* model, const AecRun& a) {
    const auto& st = a.on.m.stage[AudioEngine::StageAec];
    const auto& m = a.on.m;
    std::printf("| %s | %s | %s | %.1f | %.0f | %.1f | %llu | %llu | %llu | %.0f | %.0f / %.0f | %+.2f | %+.2f |\n", name,
                model, a.comp ? (m.aecDriftActive ? "on (active)" : "on (waiting)") : "off", a.erle, a.convSec,
                a.finalDb, (unsigned long long)m.refUnderrun, (unsigned long long)m.refDiscard,
                (unsigned long long)m.refRingMax, m.refFillAvg, st.mean / 1000.0, us(st.p99),
                m.captureRatePpm - m.playbackRatePpm, m.aecDriftPpm);
    std::fflush(stdout);
}

// AEC-off reference run: echo energy is independent of drift (same far sound, same echo path),
// so it is taken once per model at 0 ppm (also verified at ±500 ppm).
AecRun aecRun(const RunCfg& on, const RunResult& off) {
    AecRun a;
    a.off = off;
    a.on = runScenario(on, true);
    a.comp = on.driftComp;
    const double sec = on.seconds;
    a.erle = sentEnergyDb(off, sec / 2) - sentEnergyDb(a.on, sec / 2);
    a.convSec = convergenceSec(sentEnergySeries(off, 2.0), sentEnergySeries(a.on, 2.0), 2.0, &a.finalDb);
    return a;
}

void benchAec(double sec, RunCfg::Drift model, int compMask) {
    const char* mname = model == RunCfg::Drift::Frac ? "kesirli" : "step";
    std::printf("\n### AEC (SpeexDSP) ERLE — echo 20 ms / 0.5, near end silent, RNNoise off, %.0f s, model: %s\n",
                sec, mname);
    RunCfg offCfg = aecCfg(sec, 0, model);
    offCfg.echoCancel = false;
    const RunResult off = runScenario(offCfg, true);
    {
        RunCfg o5 = aecCfg(std::min(sec, 20.0), 500, model);
        o5.echoCancel = false;
        const RunResult off5 = runScenario(o5, true);
        RunCfg o0 = aecCfg(std::min(sec, 20.0), 0, model);
        o0.echoCancel = false;
        const RunResult off0 = runScenario(o0, true);
        std::printf("echo level with AEC off: 0 ppm %.2f dB, +500 ppm %.2f dB (check of independence from drift)\n",
                    sentEnergyDb(off0, o0.seconds / 2), sentEnergyDb(off5, o5.seconds / 2));
    }
    printAecHeader("ERLE / clock drift");
    // AEC_PPM="0,100,-100": only the chosen drifts (for long runs); default is the full list
    std::vector<double> ppms = {0.0, 25.0, -25.0, 50.0, -50.0, 100.0, -100.0, 200.0, -200.0, 300.0, -300.0, 500.0, -500.0};
    if (const char* e = std::getenv("AEC_PPM")) {
        ppms.clear();
        for (const char* q = e; *q;) {
            char* end = nullptr;
            ppms.push_back(std::strtod(q, &end));
            if (end == q) break;
            q = *end == ',' ? end + 1 : end;
        }
    }
    for (double ppm : ppms) {
        char name[32];
        std::snprintf(name, sizeof name, "%+.0f ppm", ppm);
        for (int comp = 0; comp < 2; ++comp) {
            if (!(compMask & (1 << comp))) continue;
            RunCfg c = aecCfg(sec, ppm, model);
            c.driftComp = comp == 1;
            printAecRow(name, mname, aecRun(c, off));
        }
    }
}

// A-09 diagnosis (fractional model): verified causality margin together with ERLE (aeccausal test) and
// aligner state. Drift list with AEC_PPM; 1 s series with AEC_SERIES=1.
std::vector<double> ppmList(std::vector<double> def) {
    if (const char* e = std::getenv("AEC_PPM")) {
        def.clear();
        for (const char* q = e; *q;) {
            char* end = nullptr;
            def.push_back(std::strtod(q, &end));
            if (end == q) break;
            q = *end == ',' ? end + 1 : end;
        }
    }
    return def;
}

// AEC_CAND="starve=1,max=720,high=588,servo=50,drop=900,target=540,low=500,step=48": aligner candidate
bool candFromEnv(clockdrift::AlignerParams* p) {
    const char* e = std::getenv("AEC_CAND");
    if (!e || !*e) return false;
    for (const char* q = e; *q;) {
        char key[16] = {};
        double v = 0;
        int used = 0;
        if (std::sscanf(q, "%15[^=]=%lf%n", key, &v, &used) != 2) break;
        const std::string k = key;
        if (k == "starve") p->starveRaise = v != 0;
        else if (k == "max") p->lagMax = v;
        else if (k == "high") p->lagHigh = v;
        else if (k == "servo") { p->servoMaxPpm = v; p->servoPpmPerSample = v / 96.0; }   // full budget at target+96
        else if (k == "drop") p->lagDrop = v;
        else if (k == "target") p->lagTarget = v;
        else if (k == "low") p->lagLow = v;
        else if (k == "step") p->starveStep = int(v);
        q += used;
        if (*q == ',') ++q;
    }
    return true;
}

void benchAecDiag(double sec, int echoMs, int compMask) {
    const auto F = RunCfg::Drift::Frac;
    std::printf("\n### A-09 diagnosis — fractional model, echo %d ms, %.0f s (margin: playback samples, second half)\n", echoMs, sec);
    auto env = [](const char* k, const char* d) { const char* v = std::getenv(k); return v && *v ? v : d; };
    std::printf("candidate: %s · phase: %s µs · DSP stall (every N wakeups, ms): %s\n\n", env("AEC_CAND", "default"),
                env("AEC_PHASE_US", "0"), env("AEC_STALL", "none"));
    RunCfg offCfg = aecCfg(sec, 0, F);
    offCfg.echoCancel = false;
    offCfg.echoDelayMs = echoMs;
    const RunResult off = runScenario(offCfg, true);
    const auto so = sentEnergySeries(off, 1.0);
    std::printf("| ppm | compensation | ERLE second half | final ERLE | worst 1 s (second half) | margin min / %%1 / mean | delay"
                "(lagEst) final | raises (events) | drops (events) | missing | stretched | event count / worst re-convergence s /"
                "largest temporary drop dB |\n|---:|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---|\n");
    const bool ser = std::getenv("AEC_SERIES") != nullptr;
    for (double ppm : ppmList({100, -100, 200})) {
        for (int comp = 0; comp < 2; ++comp) {
            if (!(compMask & (1 << comp))) continue;
            RunCfg c = aecCfg(sec, ppm, F);
            c.driftComp = comp == 1;
            c.echoDelayMs = echoMs;
            c.echoTap = true;
            c.series = true;
            // AEC_PHASE_US=2500: capture phase; AEC_STALL="50,15": the DSP sleeps 15 ms every 50 wakeups
            if (const char* e = std::getenv("AEC_PHASE_US")) c.capPhaseUs = std::atof(e);
            if (const char* e = std::getenv("AEC_STALL")) std::sscanf(e, "%d,%d", &c.dspStallEvery, &c.dspStallMs);
            c.useAlign = candFromEnv(&c.align);
            const auto r = runScenario(c, true);
            double fin = 0;
            (void)convergenceSec(so, sentEnergySeries(r, 2.0), 2.0, &fin);
            const auto sr = sentEnergySeries(r, 1.0);
            double worst = 1e9;
            for (size_t w = sr.size() / 2; w < std::min(sr.size(), so.size()); ++w) worst = std::min(worst, so[w] - sr[w]);
            double mn, avg, p1;
            r.marginStats(sec / 2, &mn, &avg, &p1);
            const auto& m = r.m;
            // AEC effect after delay events (increase / drop / starvation; from the 1 s series): time to return within
            // 3 dB of the mean ERLE of the 3 s before the event, and the largest dip in the following 2 s.
            // Only events after the first convergence (10 s).
            int events = 0;
            double worstReconv = 0, worstDip = 0;
            for (size_t i = 1; i < r.series.size(); ++i) {
                const auto &a = r.series[i - 1], &b = r.series[i];
                if (b.raised == a.raised && b.discard == a.discard && b.underrun == a.underrun) continue;
                const size_t w = size_t(b.t) - 1;   // the 1 s window the event falls in
                if (b.t < 10 || w < 3 || w >= sr.size() || w >= so.size()) continue;
                ++events;
                const double pre = ((so[w - 3] - sr[w - 3]) + (so[w - 2] - sr[w - 2]) + (so[w - 1] - sr[w - 1])) / 3;
                double dip = 0, rc = -1;
                for (size_t q = w; q < std::min(sr.size(), so.size()); ++q) {
                    const double e = so[q] - sr[q];
                    if (q < w + 2) dip = std::max(dip, pre - e);
                    if (rc < 0 && e >= pre - 3) rc = double(q - w);
                }
                if (rc < 0) rc = double(std::min(sr.size(), so.size()) - w);   // did not return: until the end of the run
                worstReconv = std::max(worstReconv, rc);
                worstDip = std::max(worstDip, dip);
            }
            std::printf("| %+.0f | %s | %.1f | %.1f | %.1f | %.0f / %.0f / %.0f | %.0f | %llu (%llu) | %llu (%llu) | %llu | %llu "
                        "| %d / %.0f / %.1f |\n",
                        ppm, comp ? "on" : "off", sentEnergyDb(off, sec / 2) - sentEnergyDb(r, sec / 2), fin, worst, mn,
                        p1, avg, m.refLag, (unsigned long long)m.refRaisedSamples, (unsigned long long)m.refRaiseEvents,
                        (unsigned long long)m.refDiscard, (unsigned long long)m.refDropEvents,
                        (unsigned long long)m.refUnderrun, (unsigned long long)m.refStretchFrames, events, worstReconv,
                        worstDip);
            std::fflush(stdout);
            if (!ser) continue;
            std::printf("\n  s | ERLE 1 s | margin min | delay | fill | raises | drops | missing | servo ppb\n");
            for (const auto& s : r.series) {
                const size_t w = size_t(s.t) - 1;
                double pm = 1e9;
                for (const auto& q : r.margins)
                    if (q.t >= s.t - 1 && q.t < s.t) pm = std::min(pm, double(q.margin));
                const double e = w < sr.size() && w < so.size() ? so[w] - sr[w] : std::nan("");
                std::printf("  %3.0f | %5.1f | %6.0f | %6.0f | %6.0f | %5llu | %5llu | %5llu | %6.0f\n", s.t, e, pm, s.lag,
                            s.fill, (unsigned long long)s.raised, (unsigned long long)s.discard,
                            (unsigned long long)s.underrun, s.servoPpb);
            }
            std::printf("\n");
        }
    }
}

// Hard profiles (fractional model): jitter, stall, time varying drift, silence, double talk
void benchAecProfiles(double sec, int compMask) {
    const auto F = RunCfg::Drift::Frac;
    std::printf("\n### AEC zorlu profiller — kesirli model, %.0f sn\n", sec);
    RunCfg offCfg = aecCfg(sec, 0, F);
    offCfg.echoCancel = false;
    const RunResult off = runScenario(offCfg, true);
    printAecHeader("ERLE / profile");
    struct P { const char* name; double ppm, ramp, jit, stallAt, stallMs; };
    for (const P& p : {P{"0 ppm, jitter 1 ms", 0, 0, 1, -1, 0}, P{"+100 ppm, jitter 1 ms", 100, 0, 1, -1, 0},
                       P{"+100 ppm, jitter 3 ms", 100, 0, 3, -1, 0},
                       P{"+100 ppm, 50 ms stall (every n/2 s)", 100, 0, 0, sec / 2, 50},
                       P{"0 ± 100 ppm sine (60 s)", 0, 100, 0, -1, 0},
                       P{"+100 ± 50 ppm sine (60 s)", 100, 50, 0, -1, 0}}) {
        RunCfg c = aecCfg(sec, p.ppm, F);
        c.driftRampPpm = p.ramp;
        c.cbJitterMs = p.jit;
        c.stallAtSec = p.stallAt;
        c.stallMs = p.stallMs;
        for (int comp = 0; comp < 2; ++comp) {
            if (!(compMask & (1 << comp))) continue;
            c.driftComp = comp == 1;
            printAecRow(p.name, "kesirli", aecRun(c, off));
        }
    }
    // Silence + double talk: far end talks 4 s / silent 4 s, near end continuous (SpeechGen bursts).
    // Measure: while the far end is silent (near end only) the harm AEC does to the near end = energy(off) - energy(on).
    std::printf("\n| double talk | compensation | near-end-only loss (dB) | energy difference off-on in double talk (dB) |\n"
                "|---|---|---:|---:|\n");
    for (double ppm : {0.0, 100.0})
    for (int comp = 0; comp < 2; ++comp) {
        if (!(compMask & (1 << comp))) continue;
        RunCfg c = aecCfg(sec, ppm, F);
        c.driftComp = comp == 1;
        c.nearEnd = true;
        c.farEndGated = true;
        RunCfg co = c;
        co.echoCancel = false;
        const RunResult a = runScenario(co, true), b = runScenario(c, true);
        const auto sa = sentEnergySeries(a, 4.0), sb = sentEnergySeries(b, 4.0);
        double nearOnly = 0, dt = 0;
        int nn = 0, nd = 0;
        for (size_t i = sa.size() / 2; i < std::min(sa.size(), sb.size()); ++i) {
            // 4 s window i: odd windows = far silent (approximate; network offset < 20 ms)
            if (i % 2 == 1) { nearOnly += sa[i] - sb[i]; ++nn; }
            else { dt += sa[i] - sb[i]; ++nd; }
        }
        std::printf("| %+.0f ppm | %s | %.2f | %.2f |\n", ppm, comp ? "on" : "off", nn ? nearOnly / nn : 0.0,
                    nd ? dt / nd : 0.0);
        std::fflush(stdout);
    }
}

// PHYSICAL HARDWARE: system default microphone/speaker (WASAPI/miniaudio), output volume 0.
// Microphone sound is encoded and counted, not stored/sent.
// Artificial CPU load (A-10): N busy threads, normal priority
struct CpuLoad {
    explicit CpuLoad(int n) {
        for (int i = 0; i < n; ++i)
            th.emplace_back([this] {
                volatile double x = 1.0;
                while (!stop.load(std::memory_order_relaxed))
                    for (int k = 0; k < 10000; ++k) x = x * 1.0000001 + 1e-9;
            });
    }
    ~CpuLoad() {
        stop = true;
        for (auto& t : th) t.join();
    }
    std::atomic<bool> stop{false};
    std::vector<std::thread> th;
};

int gLoadThreads = 0;   // hw: --load N
bool gProAudio = false; // hw: --proaudio

// PHYSICAL A-08/A-12 microphone privacy: the chosen devices are opened; imitating the UI tick
// recoverDevices() is called once a second; the user unplugs/plugs (or disables/enables) the chosen microphone during the run.
// Expected: without the microphone 0 capture callbacks and 0 packets (no fallback to another microphone); when it returns
// flow resumes (no packet while muted=1, the engine does not change mute). Output volume 0.
void benchHardwareLoss(const std::string& in, const std::string& out, double sec, bool muted) {
    TimerRes tr;
    AudioEngine eng;
    AudioEngine::Config cfg;
    cfg.inputDevice = in == "-" ? "" : in;
    cfg.outputDevice = out == "-" ? "" : out;
    cfg.mode = AudioEngine::VoiceMode::Continuous;
    cfg.outputVolume = 0.0f;
    std::string err;
    std::printf("\n### PHYSICAL microphone loss (A-08/A-12) — input '%s', output '%s', %.0f s, mute %s\n\n", in.c_str(),
                out.c_str(), sec, muted ? "ON" : "off");
    if (!eng.start(cfg, &err)) std::printf("start: %s (the engine stays on and tries to recover)\n", err.c_str());
    std::atomic<uint64_t> sent{0};
    eng.setSender([&](const uint8_t*, size_t) { sent.fetch_add(1, std::memory_order_relaxed); }, 1);
    eng.setTransmitEnabled(true);
    eng.setMuted(muted);
    std::printf("| s | capture callbacks (1 s) | packets sent (1 s) | selected microphone missing | device loss / recovery"
                "/ back to selected | event |\n|---:|---:|---:|---|---|---|\n");
    uint64_t lastCap = 0, lastSent = 0;
    bool lastMissing = false;
    uint64_t missingSentTotal = 0, missingSec = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int s = 1; s <= int(sec); ++s) {
        sleepUntil(t0 + std::chrono::seconds(s));
        eng.recoverDevices();   // same as AppController::onSlowTick (1 s)
        const auto m = eng.metrics();
        const uint64_t cap = m.capture.count, snt = sent.load();
        const bool missing = eng.selectedInputMissing();
        const char* ev = missing != lastMissing ? (missing ? "SELECTED MICROPHONE LOST" : "SELECTED MICROPHONE BACK") : "";
        if (missing) { missingSentTotal += snt - lastSent; ++missingSec; }
        std::printf("| %d | %llu | %llu | %s | %llu / %llu / %llu | %s |\n", s, (unsigned long long)(cap - lastCap),
                    (unsigned long long)(snt - lastSent), missing ? "EVET" : "no", (unsigned long long)m.deviceLost,
                    (unsigned long long)m.deviceRecovered, (unsigned long long)m.devicePreferredRestored, ev);
        std::fflush(stdout);
        lastCap = cap;
        lastSent = snt;
        lastMissing = missing;
    }
    std::printf("\npackets sent in %llu s without a microphone: %llu (expected 0)\n", (unsigned long long)missingSec,
                (unsigned long long)missingSentTotal);
    eng.setSender(nullptr, 0);
    eng.stop();
}

void benchHardware(double sec, bool lowLatency) {
    TimerRes tr;
    AudioEngine::useProAudioForTesting(gProAudio);
    AudioEngine::trackRatesForTesting(true);   // passive clock rate estimate (with compensation off by default too)
    CpuLoad load(gLoadThreads);
    AudioEngine eng;
    AudioEngine::Config cfg;
    cfg.mode = AudioEngine::VoiceMode::Continuous;
    cfg.outputVolume = 0.0f;          // no sound from the speaker (the mix path still runs)
    cfg.lowLatency = lowLatency;
    std::string err;
    if (!eng.start(cfg, &err)) {
        std::printf("\nPHYSICAL: could not open the device: %s\n", err.c_str());
        return;
    }
    eng.setSender([](const uint8_t*, size_t) {}, 1);
    eng.setTransmitEnabled(true);
    std::string lerr;
    const bool loop = AudioEngine::loopbackSupported() && eng.startStreamAudio(&lerr);   // sistem sesi + mikrofon
    std::atomic<bool> stop{false};
    std::vector<RemoteSpeaker> spk;
    for (int i = 0; i < 3; ++i) spk.emplace_back(uint32_t(100 + i), 10);
    std::thread net([&] {
        uint8_t buf[1600];
        const auto t0 = std::chrono::steady_clock::now();
        for (uint64_t k = 0; !stop.load(); ++k) {
            sleepUntil(t0 + std::chrono::milliseconds(20 * k));
            for (auto& s : spk) eng.onVoicePacket(s.id, buf, s.bodyFor(k, buf));
        }
    });
    std::this_thread::sleep_for(std::chrono::seconds(2));
    eng.resetMetrics();
    const double cpu0 = processCpuSeconds();
    std::this_thread::sleep_for(std::chrono::milliseconds(int64_t(sec * 1000)));
    const double cpu1 = processCpuSeconds();
    RunResult r;
    r.m = eng.metrics();
    r.seconds = sec;
    r.cpuPct = 100.0 * (cpu1 - cpu0) / sec;
    auto tot = [](const AudioEngine::Metrics::Sum& s) { return s.mean * double(s.count); };
    r.engineCpuPct = 100.0 * (tot(r.m.playback) + tot(r.m.capture) + tot(r.m.dspFrame)) / 1e9 / sec;
    r.rssMiB = rssMiB();
    r.playbackCalls = r.m.playback.count;
    stop = true;
    net.join();
    eng.setSender(nullptr, 0);
    eng.stop();
    char title[192];
    std::snprintf(title, sizeof title,
                  "PHYSICAL HARDWARE — default devices, %s Opus, 3 remote speakers (volume 0) · load %d threads · %s",
                  lowLatency ? "10 ms" : "20 ms", gLoadThreads, gProAudio ? "MMCSS Pro Audio" : "default priority");
    printRun(title, r);
    std::printf("callback interval: capture mean %.2f p99 %.2f max %.2f ms · playback mean %.2f p99 %.2f max %.2f ms ·"
                "DSP 10 ms overruns %llu · playback budget overruns %llu · capture overflow %llu · capture→send p99 %.2f"
                "maks %.2f ms\n",
                r.m.captureInterval.mean / 1e6, r.m.captureInterval.p99 / 1e6, r.m.captureInterval.max / 1e6,
                r.m.playbackInterval.mean / 1e6, r.m.playbackInterval.p99 / 1e6, r.m.playbackInterval.max / 1e6,
                (unsigned long long)r.m.dspFrame.over, (unsigned long long)r.m.playback.over,
                (unsigned long long)r.m.captureOverflow, r.m.captureToSend.p99 / 1e6, r.m.captureToSend.max / 1e6);
    std::printf("system audio (loopback): %s · callbacks %llu, mean %.1f µs max %.1f µs · overflow %llu · packets sent"
                "(voice+stream audio) %.1f/s\n",
                loop ? "ON" : ("off:" + lerr).c_str(), (unsigned long long)r.m.loopback.count,
                r.m.loopback.mean / 1000.0, us(r.m.loopback.max), (unsigned long long)r.m.loopbackOverflow,
                double(r.m.packetsSent) / sec);
    std::printf("callback rate: capture %.1f/s (≈%.2f ms period), playback %.1f/s (≈%.2f ms) · device losses %llu\n",
                double(r.m.capture.count) / sec, 1000.0 * sec / std::max<double>(1, double(r.m.capture.count)),
                double(r.m.playback.count) / sec, 1000.0 * sec / std::max<double>(1, double(r.m.playback.count)),
                (unsigned long long)r.m.deviceLost);
    // A-09 passive: device clock rate estimate (from callback timestamps; does not converge below 20 s)
    std::printf("clock rate estimate (A-09, passive): capture %+.2f ppm%s, playback %+.2f ppm%s, difference %+.2f ppm ·"
                "interval p99 capture %.2f ms, playback %.2f ms\n",
                r.m.captureRatePpm, r.m.captureRateConverged ? "" : " (not converged)", r.m.playbackRatePpm,
                r.m.playbackRateConverged ? "" : " (not converged)", r.m.captureRatePpm - r.m.playbackRatePpm,
                r.m.captureInterval.p99 / 1e6, r.m.playbackInterval.p99 / 1e6);
}

// PHYSICAL AEC: the microphone + speaker chosen by name (or "-" = default), far end speech is played at an AUDIBLE
// level, a quiet room is needed. Order: AEC off (reference), AEC on + compensation off,
// AEC on + compensation on. ERLE = difference in sent energy against the reference (second half).
// Two separate sessions play the same far end signal (deterministic); room noise limits the result.
RunResult hwAecRun(const std::string& in, const std::string& out, double sec, bool aec, bool comp) {
    TimerRes tr;
    AudioEngine::trackRatesForTesting(true);   // measure the device rate (clock difference) in compensation-off runs too
    AudioEngine eng;
    AudioEngine::Config cfg;
    cfg.inputDevice = in == "-" ? "" : in;
    cfg.outputDevice = out == "-" ? "" : out;
    cfg.mode = AudioEngine::VoiceMode::Continuous;
    cfg.outputVolume = 1.0f;
    cfg.echoCancel = aec;
    cfg.noiseSuppression = false;   // so ERLE measures only the AEC
    cfg.transientLevel = 0;
    cfg.aecDriftComp = comp;
    RunResult r;
    std::string err;
    if (!eng.start(cfg, &err)) {
        std::printf("PHYSICAL: could not open the device: %s\n", err.c_str());
        return r;
    }
    std::mutex mu;
    eng.setSender([&](const uint8_t* p, size_t n) {
        std::lock_guard lk(mu);
        r.sent.emplace_back(p, p + n);
    }, 1);
    eng.setTransmitEnabled(true);
    std::atomic<bool> stop{false};
    RemoteSpeaker spk(100, 30);
    std::thread net([&] {
        uint8_t buf[1600];
        const auto t0 = std::chrono::steady_clock::now();
        for (uint64_t k = 0; !stop.load(); ++k) {
            sleepUntil(t0 + std::chrono::milliseconds(20 * k));
            eng.onVoicePacket(spk.id, buf, spk.bodyFor(k, buf));
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(int64_t(sec * 1000)));
    r.m = eng.metrics();
    r.seconds = sec;
    stop = true;
    net.join();
    eng.setSender(nullptr, 0);
    eng.stop();
    return r;
}

void benchHardwareAec(const std::string& in, const std::string& out, double sec, int compMask) {
    std::printf("\n### PHYSICAL AEC — input '%s', output '%s', %.0f s/run, far end is AUDIBLE, RNNoise off\n\n",
                in.c_str(), out.c_str(), sec);
    std::printf("Devices — input:");
    for (const auto& n : AudioEngine::inputDevices()) std::printf(" [%s]", n.c_str());
    std::printf("\noutput:");
    for (const auto& n : AudioEngine::outputDevices()) std::printf(" [%s]", n.c_str());
    std::printf("\n\n");
    const auto ref = hwAecRun(in, out, sec, false, false);
    if (ref.sent.empty()) return;
    const double e0 = sentEnergyDb(ref, sec / 2);
    std::printf("| run | ERLE second half (dB) | convergence (s) | final ERLE (dB) | capture / playback ppm | diff ppm"
                "| compensation active | ref missing / surplus | ref delay / raises | interval p99 cap./play. (ms) |\n"
                "|---|---:|---:|---:|---|---:|---|---|---|---|\n");
    std::printf("| AEC off (reference, %.1f dB) | — | — | — | %+.2f / %+.2f | %+.2f | — | — | — | %.2f / %.2f |\n", e0,
                ref.m.captureRatePpm, ref.m.playbackRatePpm, ref.m.captureRatePpm - ref.m.playbackRatePpm,
                ref.m.captureInterval.p99 / 1e6, ref.m.playbackInterval.p99 / 1e6);
    std::fflush(stdout);
    for (int comp = 0; comp < 2; ++comp) {
        if (!(compMask & (1 << comp))) continue;
        const auto r = hwAecRun(in, out, sec, true, comp == 1);
        double fin = 0;
        const double conv = convergenceSec(sentEnergySeries(ref, 2.0), sentEnergySeries(r, 2.0), 2.0, &fin);
        std::printf("| AEC on, compensation %s | %.1f | %.0f | %.1f | %+.2f / %+.2f | %+.2f | %s | %llu / %llu | %.0f / %llu"
                    "| %.2f / %.2f |\n",
                    comp ? "on" : "off", e0 - sentEnergyDb(r, sec / 2), conv, fin, r.m.captureRatePpm,
                    r.m.playbackRatePpm, r.m.captureRatePpm - r.m.playbackRatePpm, r.m.aecDriftActive ? "evet" : "no",
                    (unsigned long long)r.m.refUnderrun, (unsigned long long)r.m.refDiscard, r.m.refLag,
                    (unsigned long long)r.m.refRaisedSamples, r.m.captureInterval.p99 / 1e6,
                    r.m.playbackInterval.p99 / 1e6);
        std::fflush(stdout);
    }
    std::printf("\nNote: ERLE compares two separate sessions; room noise/speech spoils the result. Convergence"
                "includes 20 s of estimation + AEC adaptation; at least 90 s is recommended.\n");
}

// Component simulation (virtual time): production ClockDrift + SpeexDSP AEC, no Opus/HP/RNNoise.
void simHeader(const char* title) {
    std::printf("\n### %s\n\n", title);
    std::printf("| scenario | model | compensation | ERLE second half (dB) | convergence (s) | final ERLE (dB) | ref missing | ref surplus"
                "| ref mean / max | delay raises / final (samples) | causality margin min / mean (samples) | estimated ppm"
                "| active | aligner ns/frame | AEC µs/frame |\n"
                "|---|---|---|---:|---:|---:|---:|---:|---|---|---|---:|---|---:|---:|\n");
}

void simRow(const char* name, const SimCfg& c, const SimResult& r) {
    char lag[48] = "—";
    if (c.comp) std::snprintf(lag, sizeof lag, "%llu / %.0f", (unsigned long long)r.raised, r.lagFinal);
    std::printf("| %s | %s | %s | %.1f | %.0f | %.1f | %llu | %llu | %.0f / %zu | %s | %.0f / %.0f | %+.2f | %s | %.0f "
                "| %.0f |\n",
                name, c.stepModel ? "step" : "kesirli", c.comp ? "on" : "off", r.erle2ndHalf, r.convSec,
                r.finalDb, (unsigned long long)r.underrun, (unsigned long long)r.discard, r.fillAvg, r.fillMax, lag,
                r.marginMin, r.marginAvg, r.estPpm, r.active ? "evet" : "no", r.pullNs, r.aecNs / 1000.0);
    if (std::getenv("AECSIM_SERIES")) {   // diagnostics: ERLE and lowest fill per window
        std::printf("    ERLE/pencere:");
        for (double v : r.erleWin) std::printf(" %.0f", std::isnan(v) ? -1.0 : v);
        std::printf("\n    doluluk min/pencere:");
        for (double v : r.fillMinWin) std::printf(" %.0f", v);
        std::printf("\n");
    }
    std::fflush(stdout);
}

void benchAecSim(double sec, const std::string& what) {
    std::printf("\n# AEC component simulation — SYNTHETIC, virtual time (echo 20 ms / 0.5, two remote speakers)\n");
    if (what == "sweep" || what == "all") {
        for (bool step : {true, false}) {
            simHeader(step ? "ERLE / drift — step model" : "ERLE / sapma — kesirli model");
            for (double ppm : {0.0, 25.0, -25.0, 50.0, -50.0, 100.0, -100.0, 200.0, -200.0, 300.0, -300.0, 500.0, -500.0})
                for (bool comp : {false, true}) {
                    SimCfg c;
                    c.seconds = sec;
                    c.ppm = ppm;
                    c.stepModel = step;
                    c.comp = comp;
                    char name[32];
                    std::snprintf(name, sizeof name, "%+.0f ppm", ppm);
                    simRow(name, c, simulateAec(c));
                }
        }
    }
    if (what == "prof" || what == "all") {
        simHeader("Zorlu profiller — kesirli model");
        struct P { const char* name; double ppm, ramp, jit, stallAt, stallMs; bool gated; };
        for (const P& p : {P{"0 ppm, jitter 0.2 ms", 0, 0, 0.2, -1, 0, false}, P{"0 ppm, jitter 1 ms", 0, 0, 1, -1, 0, false},
                           P{"0 ppm, jitter 3 ms", 0, 0, 3, -1, 0, false},
                           P{"+100 ppm, jitter 0.2 ms", 100, 0, 0.2, -1, 0, false},
                           P{"+100 ppm, jitter 1 ms", 100, 0, 1, -1, 0, false},
                           P{"+100 ppm, jitter 3 ms", 100, 0, 3, -1, 0, false},
                           P{"+100 ppm, 50 ms stall (every n/2 s)", 100, 0, 0.2, sec / 2, 50, false},
                           P{"+100 ppm, 300 ms stall (every n/2 s)", 100, 0, 0.2, sec / 2, 300, false},
                           P{"0 ± 100 ppm sine (60 s)", 0, 100, 0.2, -1, 0, false},
                           P{"+100 ± 50 ppm sine (60 s)", 100, 50, 0.2, -1, 0, false},
                           P{"+100 ppm, far end 4 s silent/talking", 100, 0, 0.2, -1, 0, true}})
            for (bool comp : {false, true}) {
                SimCfg c;
                c.seconds = sec;
                c.ppm = p.ppm;
                c.rampPpm = p.ramp;
                c.jitterMs = p.jit;
                c.stallAtSec = p.stallAt;
                c.stallMs = p.stallMs;
                c.farGated = p.gated;
                c.comp = comp;
                simRow(p.name, c, simulateAec(c));
            }
        std::printf("\n| double talk (near end continuous, far end 4 s talk/silent) | compensation | near-end-only SDR (dB)"
                    "| double talk SDR (dB) | far-end-only ERLE (dB) |\n|---|---|---:|---:|---:|\n");
        for (double ppm : {0.0, 100.0, -300.0})
            for (bool comp : {false, true}) {
                SimCfg c;
                c.seconds = sec;
                c.ppm = ppm;
                c.jitterMs = 0.2;
                c.farGated = true;
                c.nearEnd = true;
                c.comp = comp;
                const auto r = simulateAec(c);
                std::printf("| %+.0f ppm | %s | %.1f | %.1f | — |\n", ppm, comp ? "on" : "off", r.nearOnlySdr,
                            r.doubleTalkSdr);
                std::fflush(stdout);
            }
    }
    if (what == "delay" || what == "all") {
        // Sensitivity of Speex MDF ERLE to the echo delay: compensation can delay the reference by a few hundred
        // samples, so the on/off difference at 0 ppm must be read together with this sensitivity.
        simHeader("Echo delay sensitivity — fractional model");
        for (int dms : {12, 15, 20, 25, 30, 40, 60})
            for (double ppm : {0.0, 100.0})
                for (bool comp : {false, true}) {
                    SimCfg c;
                    c.seconds = sec;
                    c.ppm = ppm;
                    c.echoDelayMs = dms;
                    c.comp = comp;
                    char name[48];
                    std::snprintf(name, sizeof name, "echo %d ms, %+.0f ppm", dms, ppm);
                    simRow(name, c, simulateAec(c));
                }
    }
    if (what == "long") {
        simHeader("Long run (fractional model, jitter 0.2 ms)");
        struct L { const char* name; double ppm, ramp; };
        for (const L& l : {L{"+100 ppm", 100, 0}, L{"-100 ppm", -100, 0}, L{"+100 ± 50 ppm sine (60 s)", 100, 50},
                           L{"0 ppm", 0, 0}})
            for (bool comp : {false, true}) {
                SimCfg c;
                c.seconds = sec;
                c.ppm = l.ppm;
                c.rampPpm = l.ramp;
                c.jitterMs = 0.2;
                c.winSec = 10;
                c.comp = comp;
                simRow(l.name, c, simulateAec(c));
            }
    }
}

// A-11: lost wakeup. Every 10 ms 480 samples are given in 10 × 48 consecutive onCapture calls (many
// notifications, chance to race the DSP predicate check); if the notification completing the frame is lost the DSP
// sleeps until the next period (~10 ms) or the 20 ms timeout → counted as capture→send > 5 ms.
void benchWakeup(double sec) {
    TimerRes tr;
    AudioEngine eng;
    AudioEngine::Config cfg;
    cfg.mode = AudioEngine::VoiceMode::Continuous;
    cfg.echoCancel = false;
    cfg.noiseSuppression = false;
    eng.startHeadless(cfg);
    std::atomic<uint64_t> sent{0};
    eng.setSender([&](const uint8_t*, size_t) { sent.fetch_add(1); }, 1);
    eng.setTransmitEnabled(true);
    std::vector<float> mic(48);
    SpeechGen g(7);
    const auto t0 = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
    uint64_t notifies = 0;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    eng.resetMetrics();
    for (int64_t p = 0; p < int64_t(sec * 100); ++p) {
        sleepUntil(t0 + std::chrono::milliseconds(10 * p));
        for (int i = 0; i < 10; ++i) {
            g.fill(mic.data(), 48);
            eng.onCapture(mic.data(), 48);
            ++notifies;
        }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto m = eng.metrics();
    eng.setSender(nullptr, 0);
    eng.stop();
    std::printf("\n### A-11 lost wakeups — %.0f s, %llu notifications (10 × 48 samples / 10 ms)\n\n", sec,
                (unsigned long long)notifies);
    std::printf("| packets sent | capture→send mean (ms) | p99 | max | > 5 ms |\n|---:|---:|---:|---:|---:|\n");
    std::printf("| %llu | %.3f | %.3f | %.3f | %llu |\n", (unsigned long long)sent.load(), m.captureToSend.mean / 1e6,
                m.captureToSend.p99 / 1e6, m.captureToSend.max / 1e6, (unsigned long long)m.captureToSend.over);
}

// compensation choice: bit0 = off, bit1 = on
int compArg(const std::string& s) { return s == "off" ? 1 : s == "both" ? 3 : 2; }

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "hw" || mode == "hwaec" || mode == "hwloss") std::printf("# bench_audio — PHYSICAL HARDWARE\n");
    else std::printf("# bench_audio — SYNTHETIC (device-less AudioEngine, real-time stepping)\n");
#ifdef TELSIZ_HAVE_SPEEXDSP
    std::printf("AEC: SpeexDSP on ·");
#else
    std::printf("AEC: none · ");
#endif
    std::printf("RNNoise: %s\n", AudioEngine::noiseSuppressionAvailable() ? "on" : "YOK");

    if (mode == "stages") {
        benchStages(argc > 2 ? std::atof(argv[2]) : 10);
    } else if (mode == "mix" || mode == "churn") {
        const int n = argc > 2 ? std::atoi(argv[2]) : 5;
        const double sec = argc > 3 ? std::atof(argv[3]) : 6;
        auto r = benchMix(n, sec, mode == "churn", 0);
        printRun((std::to_string(n) + (mode == "churn" ? " speakers + UI storm" : " speakers")).c_str(), r);
    } else if (mode == "perfcmp") {   // bench_audio perfcmp [speakers=10] [s=14] [repeat=3] [period_ms=0]
        benchPerfCmp(argc > 2 ? std::atoi(argv[2]) : 10, argc > 3 ? std::atof(argv[3]) : 14, argc > 4 ? std::atoi(argv[4]) : 3,
                     argc > 5 ? std::atoi(argv[5]) : 0);
    } else if (mode == "profile") {
        benchProfile(argc > 2 ? std::atof(argv[2]) : 8);
    } else if (mode == "quality") {
        benchQuality();
    } else if (mode == "aec") {
        const double sec = argc > 2 ? std::atof(argv[2]) : 10;
        const std::string model = argc > 3 ? argv[3] : "step";
        const int comp = compArg(argc > 4 ? argv[4] : "on");
        if (model == "step" || model == "both") benchAec(sec, RunCfg::Drift::Step, comp);
        if (model == "frac" || model == "both") benchAec(sec, RunCfg::Drift::Frac, comp);
    } else if (mode == "aecdiag") {
        benchAecDiag(argc > 2 ? std::atof(argv[2]) : 60, argc > 3 ? std::atoi(argv[3]) : 20,
                     compArg(argc > 4 ? argv[4] : "both"));
    } else if (mode == "aecsim") {
        benchAecSim(argc > 2 ? std::atof(argv[2]) : 120, argc > 3 ? argv[3] : "all");
    } else if (mode == "aecprof") {
        benchAecProfiles(argc > 2 ? std::atof(argv[2]) : 60, compArg(argc > 3 ? argv[3] : "on"));
    } else if (mode == "hwaec") {
        if (argc < 4) {
            std::fprintf(stderr, "usage: bench_audio hwaec <input|-> <output|-> [s=90] [on|off|both]\n");
            return 2;
        }
        benchHardwareAec(argv[2], argv[3], argc > 4 ? std::atof(argv[4]) : 90, compArg(argc > 5 ? argv[5] : "both"));
    } else if (mode == "hwloss") {
        if (argc < 4) {
            std::fprintf(stderr, "usage: bench_audio hwloss <input> <output|-> [s=60] [mute]\n");
            return 2;
        }
        benchHardwareLoss(argv[2], argv[3], argc > 4 ? std::atof(argv[4]) : 60, argc > 5 && std::string(argv[5]) == "mute");
    } else if (mode == "wakeup") {
        benchWakeup(argc > 2 ? std::atof(argv[2]) : 120);
    } else if (mode == "hw") {
        double sec = 15;
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--load" && i + 1 < argc) gLoadThreads = std::atoi(argv[++i]);
            else if (a == "--proaudio") gProAudio = true;
            else sec = std::atof(argv[i]);
        }
        benchHardware(sec, false);
        benchHardware(sec, true);
    } else if (mode == "all") {
        const int rep = argc > 2 ? std::atoi(argv[2]) : 3;
        benchStages(8);
        std::printf("\n### Mixing scaling (runs %d; each cell is the WORST of the runs)\n\n", rep);
        std::printf("| speakers | mode | playback mean (µs) | playback p99 | playback max | budget %% (mean) | playback lock wait"
                    "p99/max | net lock wait p99/max | net lock hold max | UI hold max | receive→decode mean (ms)"
                    "| alloc/playback | engine CPU %% | process CPU %% |\n|---:|---|---:|---:|---:|---:|---|---|---:|---:|---:|---:|---:|---:|\n");
        for (bool churn : {false, true})
            for (int n : {1, 2, 5, 10, 25}) {
                RunResult w;
                double cpu = 0, ecpu = 0;
                for (int i = 0; i < rep; ++i) {
                    auto r = benchMix(n, 5, churn, i);
                    cpu = std::max(cpu, r.cpuPct);
                    ecpu = std::max(ecpu, r.engineCpuPct);
                    if (i == 0 || r.m.playback.p99 > w.m.playback.p99) w.m.playback = r.m.playback;
                    if (i == 0) w = r;
                    w.m.playLockWait.p99 = std::max(w.m.playLockWait.p99, r.m.playLockWait.p99);
                    w.m.playLockWait.max = std::max(w.m.playLockWait.max, r.m.playLockWait.max);
                    w.m.netLockWait.p99 = std::max(w.m.netLockWait.p99, r.m.netLockWait.p99);
                    w.m.netLockWait.max = std::max(w.m.netLockWait.max, r.m.netLockWait.max);
                    w.m.netLockHold.max = std::max(w.m.netLockHold.max, r.m.netLockHold.max);
                    w.m.ctlLockHold.max = std::max(w.m.ctlLockHold.max, r.m.ctlLockHold.max);
                    w.m.playback.max = std::max(w.m.playback.max, r.m.playback.max);
                    w.allocPlayback = std::max(w.allocPlayback, r.allocPlayback);
                }
                std::printf("| %d | %s | %.1f | %.1f | %.1f | %.2f | %.1f / %.1f | %.1f / %.1f | %.1f | %.1f | %.1f | "
                            "%llu/%llu | %.2f | %.1f |\n",
                            n, churn ? "churn" : "sabit", w.m.playback.mean / 1000, us(w.m.playback.p99),
                            us(w.m.playback.max), w.m.playback.mean / 1000 / 100.0, us(w.m.playLockWait.p99),
                            us(w.m.playLockWait.max), us(w.m.netLockWait.p99), us(w.m.netLockWait.max),
                            us(w.m.netLockHold.max), us(w.m.ctlLockHold.max), w.m.jbDelay.mean / 1e6,
                            (unsigned long long)w.allocPlayback, (unsigned long long)w.playbackCalls, ecpu, cpu);
            }
        benchProfile(6);
        benchQuality();
        auto r = benchMix(25, 6, true, 0);
        printRun("Detail: 25 speakers + UI storm", r);
    } else {
        std::fprintf(stderr, "bilinmeyen kip: %s\n", mode.c_str());
        return 2;
    }
    return 0;
}
