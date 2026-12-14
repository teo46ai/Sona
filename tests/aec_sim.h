#pragma once
// =============================================================================
//  AEC clock drift component simulation (virtual time, fast, deterministic)
//
//  Production parts: clockdrift::RateEstimator (two devices), EchoRefAligner / pullLegacy,
//  SpscRing and SpeexDSP AEC + preprocessor (SAME settings as AudioEngine::rebuildEncoder).
//  Model: playback 480 samples every 10 ms; capture period 10 ms/(1+ε(t)), content = fractional resample of the
//  speaker stream (HqInterp, 64 taps) + near end. Callback jitter and
//  stalls apply to timestamps (the schedule does not drift). NO Opus/HP/RNNoise: the AEC path only.
//  For real time engine measurement: bench_audio aec / aecprof (through AudioEngine).
// =============================================================================

#include "ClockDrift.h"
#include "audio_harness.h"

#ifdef TELSIZ_HAVE_SPEEXDSP
#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>
#endif

#include <random>
#include <vector>

namespace harness {

struct SimCfg {
    double seconds = 60;
    double ppm = 0;               // capture clock relative to playback (+: faster)
    double rampPpm = 0, rampPeriodSec = 60;
    double jitterMs = 0;          // callback delay (exponential mean, at most 5x)
    double stallAtSec = -1, stallMs = 0;
    bool stepModel = false;       // true: step model with 481/479 samples (iteration 5)
    bool comp = true;             // A-09 aligner (false: pullLegacy)
    bool farGated = false;        // far end talks 4 s / silent 4 s
    bool nearEnd = false;
    float echoGain = 0.5f;
    double echoDelayMs = 20;
    double winSec = 1.0;
    uint32_t seed = 7;
};

struct SimResult {
    std::vector<double> erleWin;
    std::vector<double> fillMinWin;   // lowest instantaneous fill per window (diagnostic)  // window ERLE (dB); NaN if far end silent / near end present
    double erle2ndHalf = 0;       // second half total energy ratio
    double convSec = -1, finalDb = 0;
    double nearOnlySdr = 0, doubleTalkSdr = 0;   // near end: 10log(E[near²]/E[(out-near)²])
    uint64_t underrun = 0, discard = 0, stretched = 0, raised = 0;   // raised: delay increase (samples)
    double lagFinal = 0;          // last phase independent delay estimate (samples)
    // Causality margin (samples): stream position of the last reference output − position of the echo source. For AEC
    // it must be ≥ 0 (reference before echo); at most the echo delay. Second half.
    double marginMin = 0, marginAvg = 0;
    size_t fillMax = 0;
    double fillAvg = 0;
    double estPpm = 0;            // estimate: capture - playback
    bool active = false;
    uint64_t estResets = 0;
    double pullNs = 0, aecNs = 0; // mean per frame (real CPU time)
    uint64_t frames = 0;
};

inline SimResult simulateAec(const SimCfg& c) {
    SimResult r;
#ifndef TELSIZ_HAVE_SPEEXDSP
    (void)c;
    return r;   // no SpeexDSP
#else
    constexpr int kN = 480;
    SpeexEchoState* echo = speex_echo_state_init(kN, 48000 * 150 / 1000);
    int rate = 48000;
    speex_echo_ctl(echo, SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
    SpeexPreprocessState* pp = speex_preprocess_state_init(kN, 48000);
    int off = 0;
    speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_DENOISE, &off);
    speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_AGC, &off);
    speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_DEREVERB, &off);
    speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_ECHO_STATE, echo);
    int suppress = -45, suppressActive = -15;
    speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS, &suppress);
    speex_preprocess_ctl(pp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS_ACTIVE, &suppressActive);

    clockdrift::RateEstimator capEst(false), playEst(true);
    clockdrift::EchoRefAligner aligner;
    SpscRing<float> ref(1 << 14);
    SpeechGen far1(c.seed + 101), far2(c.seed + 102), nearGen(c.seed + 99);
    std::vector<float> line(1 << 17, 0.0f);
    uint64_t played = 0;                     // playback samples written
    std::vector<float> capQ, nearQ;          // capture queue to the DSP (step model 481/479)
    std::vector<double> srcQ;                // source position of the echo in each capture sample (in the playback stream)
    capQ.reserve(4096);
    nearQ.reserve(4096);
    std::mt19937 jr(c.seed + 5);
    std::exponential_distribution<double> jex(c.jitterMs > 0 ? 1.0 / c.jitterMs : 1.0);
    const uint64_t base = 1'000'000'000'000ull;   // sanal steady_clock (ns)
    auto actualNs = [&](double schedUs) {
        double a = schedUs;
        if (c.stallAtSec >= 0 && schedUs >= c.stallAtSec * 1e6 && schedUs < c.stallAtSec * 1e6 + c.stallMs * 1000)
            a = c.stallAtSec * 1e6 + c.stallMs * 1000;
        if (c.jitterMs > 0) a += std::min(jex(jr), 5 * c.jitterMs) * 1000.0;
        return base + uint64_t(a * 1000.0);
    };
    auto eps = [&](double tUs) {
        double e = c.ppm;
        if (c.rampPpm != 0) e += c.rampPpm * std::sin(2 * M_PI * tUs * 1e-6 / c.rampPeriodSec);
        return e * 1e-6;
    };
    const double delay = c.echoDelayMs * 48.0;
    const size_t nWin = size_t(c.seconds / c.winSec) + 2;
    std::vector<double> eMic(nWin, 0), eOut(nWin, 0), eNear(nWin, 0), eErr(nWin, 0);
    std::vector<int> winFar(nWin, 0), winNear(nWin, 0);
    uint64_t capSamples = 0;                 // capture sample the DSP processed
    double fillSum = 0;
    uint64_t pullNs = 0, aecNs = 0;
    auto farActive = [&](uint64_t n) { return !c.farGated || (n / (48000 * 4)) % 2 == 0; };

    uint64_t lastPlayNs = 0, lastCapNs = 0;
    std::atomic<uint64_t> refWriteNs{0};
    double marginMin = 1e18, marginSum = 0;
    uint64_t marginN = 0;
    auto dsp = [&] {
        while (capQ.size() >= size_t(kN)) {
            float refBuf[kN];
            const size_t avail = ref.available();
            r.fillMax = std::max(r.fillMax, avail);
            {
                const size_t fw = size_t(double(capSamples) / 48000.0 / c.winSec);
                if (fw >= r.fillMinWin.size()) r.fillMinWin.resize(fw + 1, 1e9);
                r.fillMinWin[fw] = std::min(r.fillMinWin[fw], double(avail));
            }
            fillSum += double(avail);
            const uint64_t t0 = audiometrics::nowNs();
            if (c.comp) {
                double step = 1.0, unc = 0.0;
                const bool ok = clockdrift::driftStep(capEst, playEst, &step, &unc);
                const double lag = clockdrift::EchoRefAligner::refLag(
                    avail, kN, int64_t(lastCapNs) - int64_t(refWriteNs.load()), capQ.size() - size_t(kN));
                aligner.pull(ref, refBuf, kN, step, ok, unc, lag, &r.underrun, &r.discard);
                r.active = ok;
            } else {
                clockdrift::pullLegacy(ref, refBuf, kN, &r.underrun, &r.discard);
            }
            const uint64_t t1 = audiometrics::nowNs();
            if (capSamples >= uint64_t(c.seconds * 48000.0 / 2)) {
                const double consumed = double(played) - double(ref.available());
                const double lastOut = consumed - (c.comp ? aligner.lookahead() : 0.0) - 1.0;
                const double mg = lastOut - srcQ[size_t(kN - 1)];
                marginMin = std::min(marginMin, mg);
                marginSum += mg;
                ++marginN;
            }
            spx_int16_t rec[kN], play[kN], out[kN];
            for (int i = 0; i < kN; ++i) {
                rec[i] = spx_int16_t(std::clamp(capQ[size_t(i)] * 32767.0f, -32768.0f, 32767.0f));
                play[i] = spx_int16_t(std::clamp(refBuf[i] * 32767.0f, -32768.0f, 32767.0f));
            }
            speex_echo_cancellation(echo, rec, play, out);
            speex_preprocess_run(pp, out);
            const uint64_t t2 = audiometrics::nowNs();
            pullNs += t1 - t0;
            aecNs += t2 - t1;
            const size_t w = std::min(nWin - 1, size_t(double(capSamples) / 48000.0 / c.winSec));
            for (int i = 0; i < kN; ++i) {
                const double m = double(rec[i]) / 32768.0, o = double(out[i]) / 32768.0, nr = nearQ[size_t(i)];
                eMic[w] += m * m;
                eOut[w] += o * o;
                eNear[w] += nr * nr;
                eErr[w] += (o - nr) * (o - nr);
            }
            capSamples += kN;
            ++r.frames;
            capQ.erase(capQ.begin(), capQ.begin() + kN);
            nearQ.erase(nearQ.begin(), nearQ.begin() + kN);
            srcQ.erase(srcQ.begin(), srcQ.begin() + kN);
        }
    };

    // Hardware time: playback block k at k·10 ms, capture block at tCap (fractional) or k·10 ms + 1 µs
    // (step). Callbacks run LATE from those moments by jitter/stall. Events are processed in real (late) run
    // order: timestamp and ring movement in the same event (as in a real callback).
    // Audio content (far end, echo) follows hardware time, unaffected by callback delay.
    uint64_t gen = 0;   // far end sample produced into 'line' (in sample index order, independent of event order)
    auto ensureLine = [&](uint64_t upto) {
        while (gen < upto) {
            const bool fa = farActive(gen);
            const float v = fa ? far1.next() + far2.next() : (far1.next(), far2.next(), 0.0f);
            line[size_t(gen) % line.size()] = v;
            ++gen;
        }
    };
    uint64_t pi = 0, ci = 0;
    double tCap = 0, capPos = 0, driftAcc = 0;
    uint64_t playAct = 0, capAct = 0;
    bool playDrawn = false, capDrawn = false;
    const double totalUs = c.seconds * 1e6;
    float buf[kN];
    while (true) {
        const double tPlay = double(pi) * 10000.0;
        const double tCapS = c.stepModel ? double(ci) * 10000.0 + 1.0 : tCap;   // step: capture in the same tick as playback
        if (!playDrawn) {
            playAct = std::max(lastPlayNs, actualNs(tPlay));   // callbacks of the same device are ordered
            playDrawn = true;
        }
        if (!capDrawn) {
            capAct = std::max(lastCapNs, actualNs(tCapS));
            capDrawn = true;
        }
        const bool play = playAct <= capAct;
        if ((play ? tPlay : tCapS) >= totalUs) break;
        if (play) {
            ensureLine((pi + 1) * uint64_t(kN));
            for (int i = 0; i < kN; ++i) buf[i] = line[size_t(pi * uint64_t(kN) + uint64_t(i)) % line.size()];
            lastPlayNs = playAct;
            playEst.update(lastPlayNs, kN);
            ref.write(buf, kN);
            refWriteNs.store(lastPlayNs);
            const size_t w = std::min(nWin - 1, size_t(double(played) / 48000.0 / c.winSec));
            if (farActive(played)) winFar[w] = 1;
            played += kN;
            ++pi;
            playDrawn = false;
            continue;
        }
        // yakalama
        int n = kN;
        if (c.stepModel) {
            driftAcc += c.ppm * 1e-6 * kN;
            if (driftAcc >= 1.0) { n += 1; driftAcc -= 1.0; }
            else if (driftAcc <= -1.0) { n -= 1; driftAcc += 1.0; }
        }
        const double e = c.stepModel ? 0.0 : eps(tCap);
        for (int j = 0; j < n; ++j) {
            const float nr = c.nearEnd ? nearGen.next() : 0.0f;
            float echoV;
            if (c.stepModel) {
                // hardware has played (ci+1) blocks at this tick: echo = 'delay' samples before the last block
                const int64_t idx = int64_t(ci) * kN - int64_t(delay) + j;
                if (idx >= 0) ensureLine(uint64_t(idx) + 1);
                echoV = idx < 0 ? 0.0f : line[size_t(idx) % line.size()];
            } else {
                const double x = capPos - delay;
                if (x >= 0) ensureLine(uint64_t(x) + 40);
                echoV = HqInterp::at(line, x);
                capPos += 1.0 / (1.0 + e);
            }
            capQ.push_back(nr + c.echoGain * echoV);
            srcQ.push_back(c.stepModel ? double(int64_t(ci) * kN - int64_t(delay) + j) : capPos - 1.0 / (1.0 + e) - delay);
            nearQ.push_back(nr);
            if (c.nearEnd) {
                const size_t w = std::min(nWin - 1, size_t(double(capSamples + capQ.size()) / 48000.0 / c.winSec));
                winNear[w] = 1;
            }
        }
        lastCapNs = capAct;
        capEst.update(lastCapNs, uint32_t(n));
        if (!c.stepModel) tCap += 10000.0 / (1.0 + e);
        ++ci;
        capDrawn = false;
        dsp();
    }

    // Results
    const size_t used = std::min(nWin, size_t(double(capSamples) / 48000.0 / c.winSec));
    r.erleWin.assign(used, std::nan(""));
    double sm = 0, so = 0, nn = 0, ne = 0, dn = 0, de = 0;
    for (size_t w = 0; w < used; ++w) {
        const bool farW = winFar[w] != 0;
        const bool nearW = winNear[w] != 0;
        if (farW && !nearW && eOut[w] > 0) {
            r.erleWin[w] = 10.0 * std::log10(eMic[w] / eOut[w]);
            if (w >= used / 2) { sm += eMic[w]; so += eOut[w]; }
        }
        if (nearW && w >= used / 2) {
            if (!farW) { nn += eNear[w]; ne += eErr[w]; }
            else { dn += eNear[w]; de += eErr[w]; }
        }
    }
    r.erle2ndHalf = so > 0 ? 10.0 * std::log10(sm / so) : 0;
    r.nearOnlySdr = ne > 0 ? 10.0 * std::log10(nn / ne) : 0;
    r.doubleTalkSdr = de > 0 ? 10.0 * std::log10(dn / de) : 0;
    {   // convergence: first window after which it never falls 3 dB below the mean of the last 25% again
        std::vector<std::pair<size_t, double>> v;
        for (size_t w = 0; w < used; ++w)
            if (!std::isnan(r.erleWin[w])) v.push_back({w, r.erleWin[w]});
        if (v.size() >= 4) {
            double fin = 0;
            const size_t from = v.size() - v.size() / 4;
            for (size_t i = from; i < v.size(); ++i) fin += v[i].second;
            fin /= double(v.size() - from);
            r.finalDb = fin;
            size_t k = v.size();
            while (k > 0 && v[k - 1].second >= fin - 3.0) --k;
            r.convSec = k == 0 ? 0.0 : double(v[k - 1].first + 1) * c.winSec;
        }
    }
    r.fillAvg = r.frames ? fillSum / double(r.frames) : 0;
    r.stretched = aligner.stretchedFrames();
    r.raised = aligner.raisedSamples();
    r.lagFinal = aligner.lag();
    r.marginMin = marginN ? marginMin : 0;
    r.marginAvg = marginN ? marginSum / double(marginN) : 0;
    r.estPpm = double(capEst.ppb() - playEst.ppb()) * 1e-3;
    r.estResets = capEst.resets() + playEst.resets();
    r.pullNs = r.frames ? double(pullNs) / double(r.frames) : 0;
    r.aecNs = r.frames ? double(aecNs) / double(r.frames) : 0;
    speex_preprocess_state_destroy(pp);
    speex_echo_state_destroy(echo);
    return r;
#endif
}

} // namespace harness
