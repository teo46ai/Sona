// =============================================================================
//  Audio engine regression tests (CTest: test_audio_engine) — no Qt, production code
//  AudioEngine without devices (startHeadless); the test drives the callbacks. SYNTHETIC.
//    test_audio_engine            all tests
//    test_audio_engine <name>     a single test (e.g. aec)
// =============================================================================
#include "aec_sim.h"
#include "audio_runner.h"
#include "JitterBuffer.h"
#include "NoiseSuppressor.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <map>
#include <string>

using namespace harness;

namespace {

int gFail = 0;

// A-09 thresholds (set by measurement; see docs/PERFORMANCE_BASELINE.md §7 — not to be loosened)
constexpr double kEstTolPpm = 10;       // jitter ≤ 1 ms: rate estimate error after convergence (measured ≤ 6.7)
constexpr double kEstTolPpm3ms = 24;    // jitter 3 ms (measured ≤ 15.9)
constexpr double kEstStallTolPpm = 3;   // after a 50 ms stall (measured 1.4)
constexpr double kAecSimGapDb = 4;      // fractional model: ±100/300 ppm ERLE, at most this much below the 0 ppm mean (measured ≤ 1.5)
constexpr double kAecSimGapStepDb = 13; // step model (sample repeat/drop: artificial ceiling for a linear AEC; measured ≤ 10.8)
constexpr double kAecLongMinDb = 13;    // 10 min: the worst 10 s window of the second half (measured 16.5)
constexpr double kAecEngineMinDb = 25;  // engine, fractional +100 ppm (measured 31.9)
#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        if (!(cond)) {                                                      \
            std::printf("  FAIL %s:%d: %s —", __FILE__, __LINE__, #cond); \
            std::printf(__VA_ARGS__);                                       \
            std::printf("\n");                                              \
            ++gFail;                                                        \
        }                                                                   \
    } while (0)

// wait for the DSP thread to process the given number of 10 ms frames
bool waitDspFrames(AudioEngine& e, uint64_t n, int timeoutMs = 3000) {
    for (int i = 0; i < timeoutMs; ++i) {
        if (e.metrics().dspFrame.count >= n) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

struct Pkt {
    uint16_t seq;
    uint32_t ts;
    uint8_t flags;
    std::vector<uint8_t> opus;
};
Pkt parse(const std::vector<uint8_t>& p) {
    const uint8_t* b = p.data() + proto::kUdpHeaderSize;
    return {proto::getU16(b), proto::getU32(b + 2), b[6],
            std::vector<uint8_t>(p.begin() + proto::kAudioHeaderSize, p.end())};
}

// ------------------------------------------------------------------ testler
void testHistogram() {
    using H = audiometrics::Histogram;
    for (uint64_t v : {0ull, 1ull, 7ull, 8ull, 15ull, 16ull, 1000ull, 123456ull, 9999999ull}) {
        const int b = H::bucketOf(v);
        CHECK(H::bucketUpper(b) >= v, "v=%llu bucket=%d upper=%llu", (unsigned long long)v, b,
              (unsigned long long)H::bucketUpper(b));
        if (b > 0) CHECK(H::bucketUpper(b - 1) < v, "v=%llu sub-bucket overflows", (unsigned long long)v);
    }
    H h;
    for (int i = 1; i <= 1000; ++i) h.record(uint64_t(i) * 1000);   // 1..1000 µs
    const auto s = h.summary();
    CHECK(s.count == 1000, "count %llu", (unsigned long long)s.count);
    CHECK(s.max == 1000000, "max %llu", (unsigned long long)s.max);
    CHECK(s.p50 >= 500000 && s.p50 <= 570000, "p50 %llu", (unsigned long long)s.p50);
    CHECK(s.p99 >= 990000 && s.p99 <= 1000000, "p99 %llu", (unsigned long long)s.p99);
    CHECK(std::abs(s.mean - 500500.0) < 1.0, "mean %.1f", s.mean);
}

// Continuous mode: packet count, seq/ts continuity, 10 ms flag
void testTxFraming(bool lowLatency) {
    AudioEngine e;
    AudioEngine::Config c;
    c.mode = AudioEngine::VoiceMode::Continuous;
    c.lowLatency = lowLatency;
    e.startHeadless(c);
    std::mutex mu;
    std::vector<std::vector<uint8_t>> sent;
    e.setSender([&](const uint8_t* d, size_t n) {
        std::lock_guard lk(mu);
        sent.emplace_back(d, d + n);
    }, 1);
    e.setTransmitEnabled(true);
    SpeechGen g(4);
    float buf[k10];
    const int chunks = 100;
    for (int i = 0; i < chunks; ++i) {
        g.fill(buf, k10);
        e.onCapture(buf, k10);
        CHECK(waitDspFrames(e, uint64_t(i + 1)), "DSP frame %d was not processed", i);
    }
    e.stop();
    const int frame = lowLatency ? k10 : k20;
    const size_t want = size_t(chunks * k10 / frame);
    CHECK(sent.size() == want, "packet %zu, expected %zu", sent.size(), want);
    for (size_t i = 0; i < sent.size(); ++i) {
        const Pkt p = parse(sent[i]);
        CHECK(p.seq == uint16_t(i), "seq %u != %zu", p.seq, i);
        CHECK(p.ts == uint32_t(i * size_t(frame)), "ts %u", p.ts);
        CHECK(bool(p.flags & proto::VoiceFrame10ms) == lowLatency, "10 ms flag");
        CHECK(!p.opus.empty(), "empty Opus");
        if (gFail) break;
    }
}

// VAD: no packets in silence; speech onset goes unclipped with preroll; tail length limited
void testVadOnset() {
    AudioEngine e;
    AudioEngine::Config c;
    c.mode = AudioEngine::VoiceMode::VoiceActivity;
    c.vadThresholdDb = -40.0f;
    e.startHeadless(c);
    std::mutex mu;
    std::vector<std::vector<uint8_t>> sent;
    e.setSender([&](const uint8_t* d, size_t n) {
        std::lock_guard lk(mu);
        sent.emplace_back(d, d + n);
    }, 1);
    e.setTransmitEnabled(true);
    float buf[k10];
    const int silence = 100, speech = 100, tail = 100;   // 1 s + 1 s + 1 s
    const uint32_t onset = uint32_t(silence * k10);
    for (int i = 0; i < silence + speech + tail; ++i) {
        for (int j = 0; j < k10; ++j) {
            const double t = double(i * k10 + j) / kRate;
            const bool on = i >= silence && i < silence + speech;
            buf[j] = on ? float(0.3 * std::sin(2 * M_PI * 220 * t) + 0.1 * std::sin(2 * M_PI * 660 * t)) : 0.0f;
        }
        e.onCapture(buf, k10);
        waitDspFrames(e, uint64_t(i + 1));
    }
    e.stop();
    CHECK(!sent.empty(), "no packet during speech");
    if (sent.empty()) return;
    const Pkt first = parse(sent.front());
    const Pkt last = parse(sent.back());
    std::printf("  first packet ts=%u (start %u, difference %.1f ms) · last ts=%u (end %u, tail %.1f ms) · %zu packets\n",
                first.ts, onset, (double(onset) - first.ts) / 48.0, last.ts, onset + speech * k10,
                (double(last.ts) + k20 - (onset + speech * k10)) / 48.0, sent.size());
    // preroll: must start at least 20 ms before the speech (40 ms preroll, 5.3 ms impulse delay)
    CHECK(first.ts + k20 <= onset, "speech start clipped: first ts %u, start %u", first.ts, onset);
    CHECK(onset - first.ts <= uint32_t(60 * 48), "pre-roll too long: %u samples", onset - first.ts);
    // tail (hangover 300 ms) limited
    CHECK(last.ts <= onset + uint32_t(speech * k10) + 400 * 48, "tail too long");
    // seq continuity
    for (size_t i = 1; i < sent.size(); ++i) CHECK(parse(sent[i]).seq == uint16_t(parse(sent[i - 1]).seq + 1), "seq");
}

// 25 speakers, 5% loss + jitter: output bounded, no NaN, no allocation/free in the playback callback
void testMixRealtime() {
    RunCfg c;
    c.speakers = 25;
    c.seconds = 4;
    c.lossPct = 5;
    c.jitterMs = 8;
    c.warmupSeconds = 1.5;
    auto r = runScenario(c);
    std::printf("  playback mean %.1f µs p99 %.1f max %.1f · peak %.3f rms %.4f · allocations %llu frees %llu ·"
                "lock wait max %.1f µs · jb lost %llu\n",
                r.m.playback.mean / 1000, us(r.m.playback.p99), us(r.m.playback.max), r.outPeak, r.outRms,
                (unsigned long long)r.allocPlayback, (unsigned long long)r.freePlayback, us(r.m.playLockWait.max),
                (unsigned long long)r.m.jbLost);
    CHECK(!r.outNaN, "NaN output");
    CHECK(r.outPeak <= 1.0f, "tepe %.3f > 1 (limiter)", r.outPeak);
    CHECK(r.outRms > 1e-3, "output silent");
    CHECK(r.allocPlayback == 0, "%llu allocations in the playback callback", (unsigned long long)r.allocPlayback);
    CHECK(r.freePlayback == 0, "%llu frees in the playback callback", (unsigned long long)r.freePlayback);
    CHECK(r.m.remotes == 25, "remote voice count %d", r.m.remotes);
}

// UI storm (removeRemote / setUserVolume / speakingUsers / stats) + 25 speakers
void testChurn() {
    RunCfg c;
    c.speakers = 25;
    c.seconds = 4;
    c.churn = true;
    c.lossPct = 2;
    c.warmupSeconds = 1.5;
    auto r = runScenario(c);
    std::printf("  playback p99 %.1f max %.1f µs · playback lock wait p99 %.1f max %.1f µs · net hold max %.1f ·"
                "UI hold max %.1f · allocations %llu frees %llu\n",
                us(r.m.playback.p99), us(r.m.playback.max), us(r.m.playLockWait.p99), us(r.m.playLockWait.max),
                us(r.m.netLockHold.max), us(r.m.ctlLockHold.max), (unsigned long long)r.allocPlayback,
                (unsigned long long)r.freePlayback);
    CHECK(!r.outNaN && r.outPeak <= 1.0f, "output broken");
    CHECK(r.allocPlayback == 0 && r.freePlayback == 0, "allocation/free in the playback callback");
}

// Clip + notification + speech together; old clip buffers must not be freed on the audio thread
void testClipStorm() {
    RunCfg c;
    c.speakers = 5;
    c.seconds = 3;
    c.clipStorm = true;
    auto r = runScenario(c);
    std::printf("  peak %.3f · allocations in playback %llu frees %llu\n", r.outPeak, (unsigned long long)r.allocPlayback,
                (unsigned long long)r.freePlayback);
    CHECK(!r.outNaN && r.outPeak <= 1.0f, "output broken");
    CHECK(r.freePlayback == 0, "a clip buffer was freed on the audio thread (%llu)",
          (unsigned long long)r.freePlayback);
}

// Excess delay drain at engine level: receive→decode delay after a 100 ms network spike
// must return to the level before the spike; dropped frames are chosen from silent parts.
void testDrainEngine() {
    RunCfg c;
    c.speakers = 3;
    c.seconds = 10;
    c.capture = false;
    c.spikeAtSec = 2.0;
    c.spikeMs = 100;
    c.warmupSeconds = 1.0;
    auto all = runScenario(c);      // drain count: the whole time including the spike
    c.warmupSeconds = 6.5;          // delay: from 4.5 s after the spike
    auto r = runScenario(c);
    RunCfg b = c;
    b.spikeAtSec = -1;
    auto base = runScenario(b);
    std::printf("  receive→decode mean: without spike %.1f ms, after spike %.1f ms · drained %llu · capture drops %llu\n",
                base.m.jbDelay.mean / 1e6, r.m.jbDelay.mean / 1e6, (unsigned long long)all.m.jbDrained,
                (unsigned long long)all.m.jbCatchupDrop);
    CHECK(all.m.jbDrained > 0, "no draining happened");
    CHECK(r.m.jbDelay.mean <= base.m.jbDelay.mean + 12e6, "excess delay remained after the spike (%.1f ms)",
          (r.m.jbDelay.mean - base.m.jbDelay.mean) / 1e6);
}

// A-07: does a forced drain (no silence found, ~3 s) produce an audible discontinuity? Continuous 440 Hz
// tone (never silent); a 100 ms network spike inflates the buffer, the drain is FORCED ~3 s later.
// Measure: for a pure sine y[n] - 2cos(w)y[n-1] + y[n-2] = 0 (independent of amplitude/phase). The peak residual at
// the drop point relative to the 99.9th percentile of the area away from the drop (Opus coding residual).
// Return: peak/floor ratio (dB); NaN if there was no drop.
double drainClickDb(double* peakRel = nullptr) {
    constexpr double kF = 440.0, kA = 0.25;
    constexpr int kFrame = k20, kSec = 10;
    // tone packets (continuous encoder state; no loop)
    std::vector<std::vector<uint8_t>> pk;
    {
        int e = 0;
        OpusEncoder* enc = opus_encoder_create(kRate, 1, OPUS_APPLICATION_VOIP, &e);
        opus_encoder_ctl(enc, OPUS_SET_BITRATE(64000));
        std::vector<float> pcm(kFrame);
        for (int f = 0; f < kSec * kRate / kFrame; ++f) {
            for (int i = 0; i < kFrame; ++i)
                pcm[size_t(i)] = float(kA * std::sin(2 * M_PI * kF * double(f * kFrame + i) / kRate));
            uint8_t buf[1500];
            const int n = opus_encode_float(enc, pcm.data(), kFrame, buf, sizeof buf);
            pk.emplace_back(buf, buf + std::max(n, 0));
        }
        opus_encoder_destroy(enc);
    }
    TimerRes tr;
    AudioEngine eng;
    AudioEngine::Config cfg;
    cfg.echoCancel = false;
    cfg.noiseSuppression = false;
    eng.startHeadless(cfg);
    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now() + std::chrono::milliseconds(20);
    const double runSec = 9.0;
    std::atomic<bool> stop{false};
    std::thread net([&] {
        uint8_t buf[1600];
        for (size_t k = 0; k < pk.size() && !stop.load(); ++k) {
            double at = 3.0 + double(k) * 20.0;
            if (at >= 2000.0 && at < 2100.0) at = 2100.0;   // 100 ms spike: arrive together
            sleepUntil(t0 + std::chrono::microseconds(int64_t(at * 1000)));
            proto::putU16(buf, uint16_t(k));
            proto::putU32(buf + 2, uint32_t(k * uint64_t(kFrame)));
            buf[6] = uint8_t(proto::VoiceSpeaking);
            std::copy(pk[k].begin(), pk[k].end(), buf + 7);
            eng.onVoicePacket(100, buf, 7 + pk[k].size());
        }
    });
    std::vector<float> outL;
    outL.reserve(size_t(runSec * kRate) + 1024);
    std::vector<size_t> drops;
    std::vector<float> out(size_t(k10) * 2);
    uint64_t drained = 0;
    for (int b = 0; b < int(runSec * 100); ++b) {
        sleepUntil(t0 + std::chrono::milliseconds(10 * b));
        std::fill(out.begin(), out.end(), 0.0f);
        eng.onPlayback(out.data(), k10);
        for (int i = 0; i < k10; ++i) outL.push_back(out[size_t(i) * 2]);
        const uint64_t dn = eng.metrics().jbDrained;
        if (dn != drained) {
            drops.push_back(outL.size() - size_t(k10));   // start of this block (the drop is inside this block)
            drained = dn;
        }
    }
    stop = true;
    net.join();
    eng.stop();
    const double c2 = 2.0 * std::cos(2 * M_PI * kF / kRate);
    std::vector<double> res(outL.size(), 0.0);
    for (size_t n = 2; n < outL.size(); ++n) res[n] = std::fabs(double(outL[n]) - c2 * outL[n - 1] + outL[n - 2]);
    // excluding the part before sound starts and the buffer fills; around the drop (±30 ms) separate
    std::vector<double> base;
    double peak = 0;
    bool any = false;
    for (size_t n = size_t(kRate); n < res.size(); ++n) {
        bool nearDrop = false;
        for (size_t d : drops) nearDrop |= n + 1440 >= d && n <= d + size_t(k10) + 1440;
        if (nearDrop) {
            peak = std::max(peak, res[n]);
            any = true;
        } else if (std::fabs(outL[n]) > 0.05f) {
            base.push_back(res[n]);
        }
    }
    std::printf("  drained frames %llu (drop blocks %zu)\n", (unsigned long long)drained, drops.size());
    if (!any || base.empty()) return std::nan("");
    std::nth_element(base.begin(), base.begin() + long(base.size() * 999 / 1000), base.end());
    const double floor999 = base[base.size() * 999 / 1000];
    if (peakRel) *peakRel = peak / kA;
    return 20.0 * std::log10(peak / std::max(floor999, 1e-9));
}

void testDrainClick() {
    double rel = 0;
    const double db = drainClickDb(&rel);
    std::printf("  discontinuity on forced drain: peak residual / Opus residual %%99.9 = %.1f dB · peak = %.3f times the tone amplitude\n",
                db, rel);
    CHECK(!std::isnan(db), "forced drain did not happen (not measured)");
    // Measurement (Linux TSan build, deterministic): 63.2 dB without crossfade (peak 0.15 x amplitude),
    // 24.3 dB with 2.5 ms crossfade. The threshold is between: the test fails if the crossfade is removed.
    CHECK(db < 40.0, "click on forced drain: %.1f dB", db);
}

// Device loss recovery (miniaudio null backend: real device path, no sound card).
// Physical removal/return from sleep is SIMULATED here (onDeviceStopped); the WASAPI notification is not verified.
void testDeviceRecovery() {
    AudioEngine::useNullBackendForTesting(true);
    {
        AudioEngine e;
        AudioEngine::Config c;
        // System default selected (empty name). That a named microphone not found does NOT fall back to the default
        // is tested in the A-12 subtest below.
        c.inputDevice.clear();
        std::string err;
        CHECK(e.start(c, &err), "could not start with the null backend: %s", err.c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto m0 = e.metrics();
        std::printf("  null device: capture %llu, playback %llu callbacks / 300 ms\n", (unsigned long long)m0.capture.count,
                    (unsigned long long)m0.playback.count);
        CHECK(m0.capture.count > 5 && m0.playback.count > 5, "no null device callbacks");
        CHECK(!e.recoverDevices(), "reopened although nothing was lost");
        e.onDeviceStopped();                              // driver stream dropped / device removed
        CHECK(e.recoverDevices(), "could not reopen after the loss");
        CHECK(!e.recoverDevices(), "reopened a second time");
        e.resetMetrics();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto m1 = e.metrics();
        CHECK(m1.capture.count > 5 && m1.playback.count > 5, "no data from the reopened device");
        // our own closing (device change, stop) must not count as a loss
        c.inputDevice = "Baska mikrofon";
        e.applyConfig(c);
        e.stop();
        const auto m2 = e.metrics();
        std::printf("  losses %llu, recoveries %llu\n", (unsigned long long)m2.deviceLost,
                    (unsigned long long)m2.deviceRecovered);
        CHECK(m2.deviceLost == 1 && m2.deviceRecovered == 1, "loss/recovery counter %llu/%llu",
              (unsigned long long)m2.deviceLost, (unsigned long long)m2.deviceRecovered);
    }
    // A-12 + microphone safety: while the microphone chosen by name is unplugged there is NO fallback to another (default)
    // microphone: capture closed, no packet is sent even if not muted. When the chosen device is plugged
    // back in it is opened. The user's choice and mute state are kept. If the chosen output is missing
    // the default output is used (no privacy risk).
    {
        const auto names = AudioEngine::inputDevices();
        const auto outs = AudioEngine::outputDevices();
        if (names.empty() || outs.empty()) {
            std::printf("  null backend device list empty: A-12 subtest skipped\n");
        } else {
            AudioEngine::hideNamedDevicesForTesting(true);   // chosen device "removed"
            AudioEngine e;
            AudioEngine::Config c;
            c.inputDevice = names.front();
            c.outputDevice = outs.front();
            c.mode = AudioEngine::VoiceMode::Continuous;
            std::atomic<uint64_t> sent{0};
            CHECK(e.start(c), "could not start");
            e.setSender([&](const uint8_t*, size_t) { sent.fetch_add(1); }, 1);
            e.setTransmitEnabled(true);
            e.setMuted(false);   // not muted: still no sound must go from another microphone
            e.resetMetrics();
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            auto m0 = e.metrics();
            std::printf("  selected microphone missing: capture callbacks %llu · sent %llu · playback %llu\n",
                        (unsigned long long)m0.capture.count, (unsigned long long)sent.load(),
                        (unsigned long long)m0.playback.count);
            CHECK(m0.inputFallback && m0.outputFallback, "missing selected device not flagged");
            CHECK(e.selectedInputMissing(), "missing selected microphone not reported to the UI");
            CHECK(m0.capture.count == 0, "captured from another microphone while the selected one is missing (%llu)",
                  (unsigned long long)m0.capture.count);
            CHECK(sent.load() == 0, "%llu packets sent while the selected microphone is missing", (unsigned long long)sent.load());
            CHECK(m0.playback.count > 5, "default output not playing");
            e.setMuted(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(2800));
            CHECK(!e.recoverDevices(), "reopened while the selected device is missing");
            AudioEngine::hideNamedDevicesForTesting(false);  // chosen device plugged back in
            CHECK(!e.recoverDevices(), "3 s throttle broken");
            std::this_thread::sleep_for(std::chrono::milliseconds(3100));
            CHECK(e.recoverDevices(), "did not return to the selected device");
            const auto m1 = e.metrics();
            std::printf("  A-12: returns %llu · fallback input/output %d/%d · selection '%s' kept %d · sent while muted"
                        "%llu\n",
                        (unsigned long long)m1.devicePreferredRestored, int(m1.inputFallback), int(m1.outputFallback),
                        e.config().inputDevice.c_str(), int(e.config().inputDevice == names.front()),
                        (unsigned long long)sent.load());
            CHECK(m1.devicePreferredRestored == 1, "return counter %llu", (unsigned long long)m1.devicePreferredRestored);
            CHECK(!m1.inputFallback && !m1.outputFallback, "still on the fallback after returning");
            CHECK(!e.selectedInputMissing(), "microphone still considered missing after returning");
            CHECK(e.config().inputDevice == names.front(), "the user's device selection changed");
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            CHECK(sent.load() == 0, "%llu packets sent while muted", (unsigned long long)sent.load());
            CHECK(!e.recoverDevices(), "unnecessary reopen after returning");
            e.setMuted(false);   // when the user unmutes, sound flows from the chosen microphone
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            const uint64_t flowing = sent.load();
            CHECK(flowing > 5, "the selected microphone came back but no audio is sent (%llu)", (unsigned long long)flowing);
            // The chosen microphone is removed mid call: recovery does NOT open another microphone, sending stops
            AudioEngine::hideNamedDevicesForTesting(true);
            e.onDeviceStopped();
            CHECK(e.recoverDevices(), "not reopened after the loss (output only)");
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const uint64_t afterLoss = sent.load();
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            std::printf("  loss mid-call: before %llu, +%llu packets in 400 ms after the loss · missing %d\n",
                        (unsigned long long)flowing, (unsigned long long)(sent.load() - afterLoss),
                        int(e.selectedInputMissing()));
            CHECK(sent.load() == afterLoss, "%llu packets from another microphone after the selected one was removed",
                  (unsigned long long)(sent.load() - afterLoss));
            CHECK(e.selectedInputMissing(), "loss mid-call not reported to the UI");
            AudioEngine::hideNamedDevicesForTesting(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(3100));
            CHECK(e.recoverDevices(), "did not return to the selected microphone after the loss mid-call");
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            CHECK(sent.load() > afterLoss + 5, "audio flow did not continue after replugging");
            e.setSender(nullptr, 0);
            e.stop();
        }
    }
    AudioEngine::useNullBackendForTesting(false);
}

// Deafen: output silent, buffers bounded; then normal playback
void testDeafen() {
    RunCfg c;
    c.speakers = 5;
    c.seconds = 3;
    c.deafen = true;
    auto r = runScenario(c);
    std::printf("  rms %.6f · jb total %d frames / %d remote\n", r.outRms, r.m.jbBufferedFrames, r.m.remotes);
    CHECK(r.outRms < 1e-6, "sound while deafened");
    CHECK(r.m.jbBufferedFrames <= 64 * r.m.remotes, "jitter buffer grew without bound");
}

// AEC: speaker sound returns to the microphone with 20 ms delay, 0.5 gain; near end silent.
// The energy of the sent sound is compared with AEC on/off (ERLE).
double sentEnergyDb(const RunResult& r, double fromSec) {
    int e = 0;
    OpusDecoder* dec = opus_decoder_create(kRate, 1, &e);
    std::vector<float> pcm(5760);
    double acc = 0;
    uint64_t n = 0;
    uint32_t ts0 = 0;
    bool first = true;
    for (const auto& p : r.sent) {
        const Pkt k = parse(p);
        if (first) { ts0 = k.ts; first = false; }
        const int got = opus_decode_float(dec, k.opus.data(), opus_int32(k.opus.size()), pcm.data(), 5760, 0);
        if (double(k.ts - ts0) / kRate < fromSec) continue;
        for (int i = 0; i < got; ++i) acc += double(pcm[size_t(i)]) * pcm[size_t(i)];
        n += size_t(std::max(got, 0));
    }
    opus_decoder_destroy(dec);
    return n ? 10.0 * std::log10(acc / double(n) + 1e-20) : -200.0;
}

void testAec(double driftPpm, double minErleDb) {
#ifdef TELSIZ_HAVE_SPEEXDSP
    auto run = [&](bool aec) {
        RunCfg c;
        c.speakers = 2;
        c.seconds = 7;
        c.echoLoop = true;
        c.nearEnd = false;
        c.echoCancel = aec;
        c.noiseSuppression = false;   // effect of the AEC only
        c.captureDriftPpm = driftPpm;
        c.warmupSeconds = 0.5;
        return runScenario(c, true);
    };
    const auto off = run(false);
    const auto on = run(true);
    const double eOff = sentEnergyDb(off, 3.0), eOn = sentEnergyDb(on, 3.0);
    std::printf("  drift %+.0f ppm: sent energy AEC off %.1f dB, on %.1f dB → ERLE %.1f dB · ref missing %llu"
                "fazla %llu\n",
                driftPpm, eOff, eOn, eOff - eOn, (unsigned long long)on.m.refUnderrun,
                (unsigned long long)on.m.refDiscard);
    CHECK(eOff - eOn >= minErleDb, "ERLE %.1f dB < %.1f dB", eOff - eOn, minErleDb);
    // A-09 experimental compensation is off by default in production: old reference path, no added delay
    CHECK(!AudioEngine::Config{}.aecDriftComp, "aecDriftComp default must be off");
    CHECK(!on.m.aecDriftActive && on.m.refRaisedSamples == 0 && !on.m.captureRateConverged,
          "aligner/rate estimate ran while compensation is off");
#else
    (void)driftPpm;
    (void)minErleDb;
    std::printf("  no SpeexDSP: skipped\n");
#endif
}

// Repeated start/stop + connection drop (traffic while sender/remotes are cleared)
void testStartStop() {
    AudioEngine e;
    AudioEngine::Config c;
    c.mode = AudioEngine::VoiceMode::Continuous;
    std::atomic<bool> stop{false};
    std::thread net([&] {
        RemoteSpeaker s(200, 1);
        uint8_t buf[1600];
        uint64_t k = 0;
        while (!stop.load()) {
            const size_t n = s.bodyFor(k++, buf);
            e.onVoicePacket(200 + uint32_t(k % 3), buf, n);
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
    });
    std::thread dev([&] {
        float in[k10] = {}, out[k10 * 2];
        while (!stop.load()) {
            e.onCapture(in, k10);
            e.onPlayback(out, k10);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    for (int i = 0; i < 40; ++i) {
        c.lowLatency = i % 2;
        c.echoCancel = i % 3 != 0;
        e.startHeadless(c);
        e.setSender([](const uint8_t*, size_t) {}, 1);
        e.setTransmitEnabled(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        e.applyConfig(c);                  // DSP reconfiguration (encoder/AEC rebuilt)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        // connection dropped: AppController order
        e.setSender(nullptr, 0);
        e.setTransmitEnabled(false);
        e.clearRemotes();
        e.stop();
    }
    stop = true;
    net.join();
    dev.join();
    CHECK(!e.running(), "engine did not stop");
}

// 16.2: DSP lifecycle. Without demand (login screen / outside a channel) capture callbacks continue but the DSP
// processes no frames, no packets go; demand from voice channel / mic test / level meter starts the DSP.
void testLifecycle() {
    using clk = std::chrono::steady_clock;
    AudioEngine e;
    AudioEngine::Config c;
    c.mode = AudioEngine::VoiceMode::Continuous;
    e.startHeadless(c);
    std::atomic<uint64_t> pkts{0};
    e.setSender([&](const uint8_t*, size_t) { pkts.fetch_add(1); }, 1);
    SpeechGen g(4);
    float in[k10], out[k10 * 2];
    auto feed = [&](int n) {
        for (int i = 0; i < n; ++i) {
            g.fill(in, k10);
            e.onCapture(in, k10);
            e.onPlayback(out, k10);
        }
    };
    // 1) no demand: callbacks continue, DSP does not run, no packets, level -100
    feed(50);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto m = e.metrics();
    CHECK(!e.dspActive(), "DSP demand at start");
    CHECK(m.dspFrame.count == 0, "DSP processed %llu frames without demand", (unsigned long long)m.dspFrame.count);
    CHECK(m.capture.count == 50, "capture callbacks %llu (the health timestamp must continue)", (unsigned long long)m.capture.count);
    CHECK(m.captureGated == uint64_t(50 * k10), "gate counter %llu", (unsigned long long)m.captureGated);
    CHECK(m.captureOverflow == 0 && pkts.load() == 0, "overflow %llu / packets %llu",
          (unsigned long long)m.captureOverflow, (unsigned long long)pkts.load());
    CHECK(e.inputLevelDb() <= -99.0f, "talep yokken seviye %.1f", e.inputLevelDb());

    // 2) join the voice channel: first packet in the first 20 ms frame
    e.setTransmitEnabled(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));   // wake up and clearing of old data
    for (int i = 0; i < 2; ++i) {
        g.fill(in, k10);
        e.onCapture(in, k10);
        CHECK(waitDspFrames(e, uint64_t(i + 1)), "DSP frame %d was not processed after joining", i);
    }
    for (int i = 0; i < 200 && pkts.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(pkts.load() == 1, "packets in the first 20 ms after joining %llu (expected 1)", (unsigned long long)pkts.load());

    // 3) mute: DSP continues in the channel (AEC continuity), no packets; on unmute the first frame goes
    e.setMuted(true);
    const uint64_t f0 = e.metrics().dspFrame.count, p0 = pkts.load();
    feed(10);
    CHECK(waitDspFrames(e, f0 + 10), "DSP stopped while muted (must continue in the channel)");
    CHECK(pkts.load() == p0, "a packet was sent while muted");
    e.setMuted(false);
    feed(2);
    CHECK(waitDspFrames(e, f0 + 12), "no DSP frame processed after unmuting");
    for (int i = 0; i < 200 && pkts.load() == p0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(pkts.load() == p0 + 1, "first frame not sent after unmuting (%llu)", (unsigned long long)(pkts.load() - p0));

    // 4) leave: DSP sleeps, level reset, no packets
    e.setTransmitEnabled(false);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const uint64_t f1 = e.metrics().dspFrame.count, p1 = pkts.load();
    feed(30);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(e.metrics().dspFrame.count == f1, "DSP ran after leaving (%llu)", (unsigned long long)(e.metrics().dspFrame.count - f1));
    CHECK(pkts.load() == p1, "a packet was sent after leaving");
    CHECK(e.inputLevelDb() <= -99.0f, "stale level after leaving %.1f", e.inputLevelDb());

    // 5) mic test and level meter run the DSP outside a channel, send no packets
    for (int which = 0; which < 2; ++which) {
        if (which == 0) e.setMonitor(true); else e.setLevelMeterDemand(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const uint64_t f2 = e.metrics().dspFrame.count;
        feed(10);
        CHECK(waitDspFrames(e, f2 + 10), "DSP did not run with %s on", which ? "level meter" : "mikrofon testi");
        CHECK(e.inputLevelDb() > -60.0f, "%s: seviye %.1f", which ? "meter" : "test", e.inputLevelDb());
        CHECK(pkts.load() == p1, "a packet was sent outside the channel");
        if (which == 0) e.setMonitor(false); else e.setLevelMeterDemand(false);
    }
    CHECK(!e.dspActive(), "demands closed but DSP demand remained");

    // 6) 200× join/leave: memory constant, old channel data does not leak into the new join, no overflow
    const double rss0 = rssMiB();
    const uint64_t act0 = e.metrics().dspActivations;
    // callbacks 2 ms apart (real device 10 ms; feeding without timeout overflows any engine)
    auto feedPaced = [&](int n) {
        for (int i = 0; i < n; ++i) { feed(1); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    };
    for (int i = 0; i < 200; ++i) {
        e.setTransmitEnabled(true);
        feedPaced(2);
        e.setTransmitEnabled(false);
        feedPaced(3);   // outside a channel: nothing is written to the ring
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    m = e.metrics();
    CHECK(m.captureOverflow == 0 && m.captureLatencyDrop == 0, "join/leave: overflow %llu / latency drop %llu",
          (unsigned long long)m.captureOverflow, (unsigned long long)m.captureLatencyDrop);
    (void)act0;
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    // sanitizer quarantine/shadow memory inflate RSS: report only (threshold applies in a normal build)
    std::printf("  (sanitizer) memory after join/leave +%.2f MiB\n", rssMiB() - rss0);
#else
    CHECK(rssMiB() - rss0 < 2.0, "memory after join/leave +%.2f MiB", rssMiB() - rss0);
#endif
    // last join: only new data is processed (no stale frame leaks from earlier periods)
    e.setTransmitEnabled(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const uint64_t f3 = e.metrics().dspFrame.count;
    feed(2);
    CHECK(waitDspFrames(e, f3 + 2), "DSP did not run in the last join");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(e.metrics().dspFrame.count == f3 + 2, "%llu frames processed in the last join (expected 2: stale data leaked)",
          (unsigned long long)(e.metrics().dspFrame.count - f3));
    e.setTransmitEnabled(false);

    // 7) stop() returns quickly while sleeping (a thread waiting without timeout is woken)
    const auto ts = clk::now();
    e.stop();
    const auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - ts).count();
    CHECK(!e.running() && stopMs < 100, "uyurken stop %lld ms", (long long)stopMs);

    // 8) race: demand changes + callbacks + start/stop from separate threads (for TSan/ASan)
    AudioEngine r;
    std::atomic<bool> quit{false};
    std::thread dev([&] {
        float a[k10] = {}, b[k10 * 2];
        while (!quit.load()) { r.onCapture(a, k10); r.onPlayback(b, k10); std::this_thread::sleep_for(std::chrono::microseconds(300)); }
    });
    std::thread ui([&] {
        for (int i = 0; !quit.load(); ++i) {
            r.setTransmitEnabled(i % 3 == 0);
            r.setLevelMeterDemand(i % 5 == 0);
            r.setMonitor(i % 7 == 0);
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    });
    for (int i = 0; i < 200; ++i) {
        r.startHeadless(c);
        std::this_thread::sleep_for(std::chrono::microseconds(500));
        r.stop();
    }
    quit = true;
    dev.join();
    ui.join();
    CHECK(!r.running(), "race: the engine did not stop");
}

// 17.5: audio engine resilience — combined lifecycle scenarios (synthetic device/network; no real microphone).
// 150 short cycles: join/leave, drop during join (connection order), mic test + channel change,
// mute/deafen, DSP reconfiguration, application shutdown (stop without drop), stale capture data, concurrent network+device.
// Meters: first valid packet delay, callback p99, thread count, RSS. Thresholds only in a build without sanitizers.
int threadCountNow() {
#ifdef _WIN32
    return -1;
#else
    int n = -1;
    if (FILE* f = std::fopen("/proc/self/status", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) if (std::sscanf(line, "Threads: %d", &n) == 1) break;
        std::fclose(f);
    }
    return n;
#endif
}

void testReliability() {
    using clk = std::chrono::steady_clock;
    constexpr int kCycles = 150;
    AudioEngine e;
    AudioEngine::Config c;
    c.mode = AudioEngine::VoiceMode::Continuous;
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> pkts{0};
    std::atomic<int64_t> firstPktNs{0};
    std::thread net([&] {
        RemoteSpeaker s(300, 1);
        uint8_t buf[1600];
        uint64_t k = 0;
        while (!stop.load()) {
            const size_t n = s.bodyFor(k++, buf);
            e.onVoicePacket(300 + uint32_t(k % 3), buf, n);   // arrives while the engine is stopped too (shutdown race)
            std::this_thread::sleep_for(std::chrono::microseconds(700));
        }
    });
    std::thread dev([&] {
        SpeechGen g(9);
        float in[k10], out[k10 * 2];
        while (!stop.load()) {
            g.fill(in, k10);
            e.onCapture(in, k10);
            e.onPlayback(out, k10);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    auto sender = [&](const uint8_t*, size_t) {
        if (pkts.fetch_add(1) == 0) firstPktNs = clk::now().time_since_epoch().count();
    };
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const int thr0 = threadCountNow();
    const double rss0 = rssMiB();
    std::vector<double> firstMs;
    std::mt19937 rng(17);
    uint64_t strayPackets = 0, strayByPrev[6] = {};
    for (int i = 0; i < kCycles; ++i) {
        c.lowLatency = i % 2;
        c.echoCancel = i % 3 != 0;
        e.startHeadless(c);
        // stale capture: outside a channel (no demand) no packet must go
        pkts = 0; firstPktNs = 0;
        e.setSender(sender, 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(6));
        strayPackets += pkts.load();
        strayByPrev[(i + 5) % 6] += pkts.load();
        const int v = i % 6;
        const auto tJoin = clk::now();
        if (v == 1) {                          // connection drop during join (AppController teardown order)
            e.setTransmitEnabled(true);
            e.setSender(nullptr, 0);
            e.setTransmitEnabled(false);
            e.clearRemotes();
        } else if (v == 2) {                   // enter/leave/enter a channel while the mic test is on
            e.setMonitor(true);
            e.setTransmitEnabled(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            e.setTransmitEnabled(false);
            e.setMonitor(false);
            e.setTransmitEnabled(true);
        } else if (v == 3) {                   // mute / deafen fluctuation
            e.setTransmitEnabled(true);
            for (int k = 0; k < 6; ++k) { e.setMuted(k % 2 == 0); e.setDeafened(k % 3 == 0); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
            e.setMuted(false); e.setDeafened(false);
        } else if (v == 4) {                   // DSP reconfiguration + immediate stop
            e.setTransmitEnabled(true);
            e.applyConfig(c);
        } else {
            e.setTransmitEnabled(true);
        }
        if (v == 0 || v == 2 || v == 3 || v == 5) {
            for (int w = 0; w < 400 && pkts.load() == 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (pkts.load()) firstMs.push_back(double(firstPktNs.load() - tJoin.time_since_epoch().count()) / 1e6);
            else CHECK(false, "cycle %d (variant %d): no first packet within 400 ms", i, v);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(rng() % 8));
        if (v != 5) { e.setSender(nullptr, 0); e.setTransmitEnabled(false); e.clearRemotes(); }   // v5: application shutdown without drop
        e.stop();
        e.setTransmitEnabled(false);   // v5: the process closes, a new process starts with a new (off) engine; the flag does not carry to the next cycle
    }
    stop = true;
    net.join();
    dev.join();
    CHECK(!e.running(), "engine did not stop");
    CHECK(strayPackets == 0, "%llu stale/unauthorised packets outside the channel (by previous variant: %llu %llu %llu %llu %llu %llu)",
          (unsigned long long)strayPackets, (unsigned long long)strayByPrev[0], (unsigned long long)strayByPrev[1],
          (unsigned long long)strayByPrev[2], (unsigned long long)strayByPrev[3], (unsigned long long)strayByPrev[4],
          (unsigned long long)strayByPrev[5]);
    std::sort(firstMs.begin(), firstMs.end());
    const double p50 = firstMs.empty() ? 0 : firstMs[firstMs.size() / 2];
    const double p99 = firstMs.empty() ? 0 : firstMs[size_t(double(firstMs.size() - 1) * 0.99)];
    const auto m = e.metrics();
    const int thr1 = threadCountNow();
    std::printf("  %d cycles: first packet p50 %.1f ms p99 %.1f ms max %.1f ms (n=%zu); threads %d -> %d; RSS %+.2f MiB;"
                " yakalama cb p99 %llu us, DSP p99 %llu us\n",
                kCycles, p50, p99, firstMs.empty() ? 0 : firstMs.back(), firstMs.size(), thr0, thr1, rssMiB() - rss0,
                (unsigned long long)(m.capture.p99 / 1000), (unsigned long long)(m.dspFrame.p99 / 1000));
    CHECK(thr0 < 0 || thr1 <= thr0, "thread leak %d -> %d", thr0, thr1);
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
    CHECK(p99 <= 50.0, "first valid packet p99 %.1f ms > 50", p99);
    CHECK(rssMiB() - rss0 < 4.0, "bellek +%.2f MiB", rssMiB() - rss0);
#endif
}

// JitterBuffer clock drift (offline, simulated clock): sender clock differs from receiver by ±ppm.
// In a long call buffer/delay must stay bounded.
struct DriftStats {
    double avgBufMs = 0, maxBufMs = 0, tailAvgBufMs = 0;   // tail: son %25'lik dilim
    uint64_t catchup = 0, plc = 0, lost = 0, empty = 0, drained = 0;
};
// engineDrain: imitates AudioEngine::mixRemote (assumes ~30% of frames silent at request time;
// forced after ~3 s). false: no drain (earlier behaviour).
DriftStats simulateDrift(double ppm, double minutes, double spikeAtSec = -1, int frame = k20,
                         bool engineDrain = true, double spikeMs = 150, double jitterMeanMs = 3.0) {
    JitterBuffer jb;
    const double fMs = frame / 48.0;
    const double sendPeriod = fMs * (1.0 - ppm * 1e-6);  // + ppm: sender fast
    std::vector<uint8_t> payload(60, 1), out, fec;
    DriftStats st;
    double tSend = 0;
    uint64_t k = 0;
    const double endMs = minutes * 60000.0;
    uint64_t samples = 0, tailN = 0;
    double sum = 0, tailSum = 0;
    std::multimap<double, uint64_t> inflight;
    std::mt19937 rng(11);
    std::exponential_distribution<double> ex(1.0 / jitterMeanMs);   // default 3 ms mean jitter
    for (double tPlay = 0; tPlay < endMs; tPlay += fMs) {
        while (tSend <= tPlay + 100) {      // put in flight what is sent up to 100 ms ahead
            double arr = tSend + 30 + ex(rng);
            // spike: what is sent during 150 ms piles up and arrives together
            const double spMs = spikeAtSec * 1000;
            if (spikeAtSec >= 0 && tSend >= spMs && tSend < spMs + spikeMs) arr = spMs + spikeMs + 30 + ex(rng);
            inflight.emplace(arr, k++);
            tSend += sendPeriod;
        }
        while (!inflight.empty() && inflight.begin()->first <= tPlay) {
            const uint64_t q = inflight.begin()->second;
            jb.push(uint16_t(q), uint32_t(q * uint64_t(frame)), payload.data(), payload.size(),
                    uint64_t(inflight.begin()->first * 1000), frame);
            inflight.erase(inflight.begin());
        }
        const auto r = jb.pop(out, fec);
        if (r == JitterBuffer::Result::Empty) ++st.empty;
        if (engineDrain && r == JitterBuffer::Result::Packet && jb.drainRequested() &&
            (jb.drainOverdue() || rng() % 10 < 3)) {
            jb.drainDone();
            (void)jb.pop(out, fec);   // engine: plays the next one in the same period instead of the dropped frame
        }
        const double b = jb.bufferedFrames() * fMs;
        sum += b;
        ++samples;
        if (tPlay >= endMs * 0.75) { tailSum += b; ++tailN; }
        st.maxBufMs = std::max(st.maxBufMs, b);
    }
    st.avgBufMs = sum / double(samples);
    st.tailAvgBufMs = tailN ? tailSum / double(tailN) : 0;
    st.drained = jb.drainedCount();
    st.catchup = jb.catchupDropCount();
    st.plc = jb.underrunPlcCount();
    st.lost = jb.lostCount();
    return st;
}

void testClockDrift() {
    for (double ppm : {-1000.0, -100.0, 0.0, 100.0, 1000.0}) {
        const auto old = simulateDrift(ppm, 30, -1, k20, false);
        const auto s = simulateDrift(ppm, 30);
        std::printf("  %+6.0f ppm, 30 min: buffer mean %.1f ms (without drain %.1f) max %.1f ms · capture drops %llu"
                    "(without drain %llu) · drains %llu · drain PLC %llu · lost %llu · empty %llu\n",
                    ppm, s.avgBufMs, old.avgBufMs, s.maxBufMs, (unsigned long long)s.catchup,
                    (unsigned long long)old.catchup, (unsigned long long)s.drained, (unsigned long long)s.plc,
                    (unsigned long long)s.lost, (unsigned long long)s.empty);
        CHECK(s.maxBufMs <= 64 * 20.0, "buffer unbounded");
        // With clock drift the delay must stay near the target; no big (target+6) drops
        if (ppm > 0) {
            CHECK(s.avgBufMs <= 60.0, "drift %+.0f ppm: mean buffer %.1f ms", ppm, s.avgBufMs);
            CHECK(s.catchup == 0, "drift %+.0f ppm: large capture drop %llu", ppm, (unsigned long long)s.catchup);
        }
    }
}

// Excess delay after a jitter spike: once the spike passes the buffer must return to the target
void testJitterSpikeRecovery() {
    const auto base = simulateDrift(0, 2);
    std::printf("  without spike: mean buffer %.1f ms, last 30 s %.1f ms\n", base.avgBufMs, base.tailAvgBufMs);
    for (double sp : {60.0, 100.0, 150.0}) {
        const auto old = simulateDrift(0, 2, 10.0, k20, false, sp);
        const auto s = simulateDrift(0, 2, 10.0, k20, true, sp);
        std::printf("  %3.0f ms spike: mean buffer in the last 30 s %.1f ms (without drain %.1f) · drains %llu ·"
                    "capture drops %llu (without drain %llu)\n",
                    sp, s.tailAvgBufMs, old.tailAvgBufMs, (unsigned long long)s.drained,
                    (unsigned long long)s.catchup, (unsigned long long)old.catchup);
        // after the spike the buffer must return to the level without spike (≤ 1 frame difference)
        CHECK(s.tailAvgBufMs <= base.tailAvgBufMs + 20.5, "excess delay remained after a %.0f ms spike", sp);
    }
    // The drain must not increase underruns (→ PLC) under high jitter
    for (double jm : {8.0, 15.0, 30.0}) {
        const auto old = simulateDrift(0, 5, -1, k20, false, 0, jm);
        const auto s = simulateDrift(0, 5, -1, k20, true, 0, jm);
        std::printf("  jitter mean %2.0f ms, 5 min: buffer %.1f ms (without drain %.1f) · drain PLC %llu (without drain"
                    "%llu) · lost %llu (%llu) · drains %llu\n",
                    jm, s.avgBufMs, old.avgBufMs, (unsigned long long)s.plc, (unsigned long long)old.plc,
                    (unsigned long long)s.lost, (unsigned long long)old.lost, (unsigned long long)s.drained);
        CHECK(s.plc + s.lost <= (old.plc + old.lost) * 11 / 10 + 3, "draining increased underruns");
    }
}

// ------------------------------------------------- A-09: clock drift compensation
// Rate estimator: virtual device with known drift, exponential callback delay (only ever late),
// 1% large outliers (+20 ms), stall and gap. Error = estimate - truth (ppm).
struct EstRun { double maxErrAfter = 0; double finalErr = 0; bool converged = false; uint64_t resets = 0; };
EstRun runEstimator(double ppm, double jitterMs, bool playback, double seconds, double stallAt = -1, double stallMs = 0,
                    double gapAt = -1, double outlierPct = 0, uint32_t seed = 3) {
    clockdrift::RateEstimator est(playback);
    std::mt19937 rng(seed);
    std::exponential_distribution<double> ex(jitterMs > 0 ? 1.0 / jitterMs : 1.0);
    std::uniform_real_distribution<double> uni(0, 1);
    const double period = 10e6 / (1.0 + ppm * 1e-6);   // ns
    const uint64_t base = 5'000'000'000'000ull;
    EstRun r;
    double gapShift = 0, prevT = 0;
    const uint64_t n = uint64_t(seconds * 1e9 / period);
    for (uint64_t k = 0; k < n; ++k) {
        double t = double(k) * period;
        if (gapAt >= 0 && t >= gapAt * 1e9) gapShift = 1e9;   // 1 s gap (sleep): shifted afterwards
        if (stallAt >= 0 && t >= stallAt * 1e9 && t < stallAt * 1e9 + stallMs * 1e6) t = stallAt * 1e9 + stallMs * 1e6;
        double j = jitterMs > 0 ? std::min(ex(rng), 5 * jitterMs) * 1e6 : 0.0;
        if (outlierPct > 0 && uni(rng) * 100 < outlierPct) j += 20e6;
        // callbacks are serial on the same thread: the one after a late one comes right behind it
        prevT = std::max(prevT, t + j + gapShift);
        est.update(base + uint64_t(prevT), 480);
        const double err = double(est.ppb()) * 1e-3 - ppm;
        if (est.converged()) r.maxErrAfter = std::max(r.maxErrAfter, std::fabs(err));
        r.finalErr = err;
    }
    r.converged = est.converged();
    r.resets = est.resets();
    return r;
}

void testRateEstimator() {
    std::printf("  | drift | jitter | device | max error after convergence | final error | resets |\n");
    for (double ppm : {0.0, 100.0, -300.0})
        for (double jit : {0.2, 1.0, 3.0})
            for (bool pb : {false, true}) {
                const auto r = runEstimator(ppm, jit, pb, 120);
                std::printf("  | %+.0f | %.1f ms | %s | %.2f ppm | %+.2f ppm | %llu |\n", ppm, jit, pb ? "playback" : "yakalama",
                            r.maxErrAfter, r.finalErr, (unsigned long long)r.resets);
                CHECK(r.converged, "did not converge");
                CHECK(r.resets == 0, "unexpected reset");
                const double lim = jit <= 1.0 ? kEstTolPpm : kEstTolPpm3ms;
                CHECK(r.maxErrAfter <= lim, "estimate error %.2f > %.2f ppm", r.maxErrAfter, lim);
            }
    // 1% outliers (+20 ms), 50 ms stall, 1 s gap (return from sleep)
    {
        const auto r = runEstimator(100, 0.2, false, 120, -1, 0, -1, 1.0);
        std::printf("  1%% outliers: max error %.2f ppm, resets %llu\n", r.maxErrAfter, (unsigned long long)r.resets);
        CHECK(r.maxErrAfter <= kEstTolPpm, "outliers broke the estimate (%.2f ppm)", r.maxErrAfter);
    }
    {
        const auto r = runEstimator(100, 0.2, false, 120, 60, 50);
        std::printf("  50 ms stall (second 60): max error %.2f ppm, resets %llu\n", r.maxErrAfter,
                    (unsigned long long)r.resets);
        CHECK(r.resets == 0, "the stall caused a reset");
        CHECK(r.maxErrAfter <= kEstStallTolPpm, "the stall broke the estimate (%.2f ppm)", r.maxErrAfter);
    }
    {
        const auto r = runEstimator(100, 0.2, false, 70, -1, 0, 60);
        std::printf("  1 s gap (second 60): resets %llu, converged at the end %d\n", (unsigned long long)r.resets,
                    int(r.converged));
        CHECK(r.resets == 1, "no reset on the gap");
        CHECK(!r.converged, "counted as 'converged' right after the gap");
    }
    {   // requestReset: the published value becomes invalid at once
        clockdrift::RateEstimator e;
        for (int k = 0; k < 3000; ++k) e.update(1'000'000'000ull + uint64_t(k) * 10'000'000ull, 480);
        CHECK(e.converged(), "not converged after 30 s");
        e.requestReset();
        CHECK(!e.converged() && e.ppb() == 0, "requestReset did not clear the publication");
    }
}

// Fractional resampler: unit response at ratio 1 (+8 samples delay; if the phase does not rotate, old path, no delay);
// at ratio ≠ 1 error against the ideal fractional
// position (sine 1/4/8 kHz).
void testFracResampler() {
    // (a) resampler forced: at ratio 1 the input delayed by 8 samples; (b) default, phase not rotating
    // (ratio unknown / same clock): old path, identical to input (no delay)
    for (const bool forced : {true, false}) {
        clockdrift::EchoRefAligner al;
        al.setAlwaysResample(forced);
        const size_t delay = forced ? 8 : 0;
        SpscRing<float> ring(1 << 14);
        std::vector<float> in(48000), out(48000);
        for (size_t i = 0; i < in.size(); ++i) in[i] = std::sin(0.01 * double(i)) + 0.3f * float((i * 7919) % 13) / 13.0f;
        ring.write(in.data(), 960);
        size_t fed = 960;
        uint64_t u = 0, d = 0;
        double maxDiff = 0;
        for (int f = 0; f < 90; ++f) {
            ring.write(in.data() + fed, 480);
            fed += 480;
            al.pull(ring, out.data() + size_t(f) * 480, 480, 1.0, f >= 45, 0.0, std::nan(""), &u, &d);
        }
        for (size_t i = delay; i < 90 * 480; ++i) maxDiff = std::max(maxDiff, double(std::fabs(out[i] - in[i - delay])));
        std::printf("  ratio 1, %s: max difference %.2e (expected: the input delayed by %zu samples), missing %llu surplus %llu\n",
                    forced ? "resampler" : "phase does not rotate", maxDiff, delay, (unsigned long long)u, (unsigned long long)d);
        CHECK(maxDiff < 1e-6, "not the unit response at ratio 1");
        CHECK(u == 0 && d == 0, "eksik/fazla");
        CHECK(al.resampling() == forced, "resampler state wrong");
    }
    for (double ppm : {100.0, -300.0, 1000.0})
        for (double fHz : {1000.0, 4000.0, 8000.0}) {
            clockdrift::EchoRefAligner al;
            SpscRing<float> ring(1 << 14);
            const double step = 1.0 + ppm * 1e-6;
            auto sig = [&](double x) { return std::sin(2 * M_PI * fHz * x / 48000.0); };
            std::vector<float> chunk(1024);
            uint64_t fed = 0;
            auto feed = [&](size_t n) {
                for (size_t i = 0; i < n; ++i) chunk[i] = float(sig(double(fed + i)));
                ring.write(chunk.data(), n);
                fed += n;
            };
            feed(1000);
            uint64_t u = 0, d = 0;
            double pos = -8.0, es = 0, ee = 0;
            float out[480];
            for (int f = 0; f < 600; ++f) {
                // stay inside the fill band (servo 0): feed as much as consumed
                while (double(fed) - (pos + 8.0) < 1000.0) feed(480);
                al.pull(ring, out, 480, step, true, 0.0, std::nan(""), &u, &d);
                for (int i = 0; i < 480; ++i) {
                    const double x = pos + double(i) * step;
                    if (f >= 20) {
                        const double ideal = sig(x);
                        es += ideal * ideal;
                        ee += (out[i] - ideal) * (out[i] - ideal);
                    }
                }
                pos += 480.0 * step;
            }
            const double errDb = 10.0 * std::log10(ee / es);
            std::printf("  %+5.0f ppm, %4.0f Hz: error %.1f dB (servo %.1f ppm)\n", ppm, fHz, errDb, al.servoPpm());
            CHECK(errDb <= -60.0, "fractional resampling error %.1f dB > -60 dB", errDb);
            CHECK(u == 0 && d == 0, "eksik %llu fazla %llu", (unsigned long long)u, (unsigned long long)d);
        }
}

// Component simulation (virtual time): production ClockDrift + SpeexDSP AEC
void testAecSim() {
#ifdef TELSIZ_HAVE_SPEEXDSP
    auto run = [](double ppm, bool step, bool comp, double delayMs = 20) {
        SimCfg c;
        c.seconds = 120;
        c.ppm = ppm;
        c.stepModel = step;
        c.comp = comp;
        c.jitterMs = 0.2;
        c.echoDelayMs = delayMs;
        return simulateAec(c);
    };
    for (bool step : {false, true}) {
        // At 0 ppm the phase does not rotate, so the aligner must use the old path unchanged → same result as off (including
        // missing/extra). Speex MDF ERLE is sensitive by a few dB to echo delay (measured: off, 20 ms = exactly
        // 2 frames 44.2 dB, shifted ±4-8 samples 39.5-41.4 dB) → five delays; the mean is reported too.
        double m0 = 0, m1 = 0;
        SimResult z1;
        for (double dms : {15.0, 20.0, 25.0, 30.0, 40.0}) {
            const auto a = run(0, step, false, dms), b = run(0, step, true, dms);
            m0 += a.erle2ndHalf / 5;
            m1 += b.erle2ndHalf / 5;
            std::printf("  %s 0 ppm, echo %2.0f ms: ERLE off %.1f / on %.1f dB · raises %llu\n",
                        step ? "step" : "fractional", dms, a.erle2ndHalf, b.erle2ndHalf, (unsigned long long)b.raised);
            if (dms == 20.0) z1 = b;
            CHECK(b.raised == 0, "delay raised with the same clock (%llu samples)", (unsigned long long)b.raised);
            CHECK(b.underrun == a.underrun && b.discard == a.discard, "0 ppm'de ref eksik %llu/%llu fazla %llu/%llu",
                  (unsigned long long)b.underrun, (unsigned long long)a.underrun, (unsigned long long)b.discard,
                  (unsigned long long)a.discard);
            CHECK(std::fabs(b.erle2ndHalf - a.erle2ndHalf) < 0.05, "ERLE at 0 ppm differs from off (%.2f / %.2f)",
                  b.erle2ndHalf, a.erle2ndHalf);
        }
        std::printf("  %s 0 ppm mean: off %.1f / on %.1f dB\n", step ? "step" : "fractional", m0, m1);
        CHECK(m1 >= m0 - 1.0, "compensation lowered the mean ERLE at 0 ppm (%.1f → %.1f)", m0, m1);
        for (double ppm : {100.0, -100.0, 300.0}) {
            const auto a = run(ppm, step, false), b = run(ppm, step, true);
            std::printf("  %s %+.0f ppm: ERLE off %.1f / on %.1f dB (0 ppm/20 ms: %.1f) · estimate %+.2f ppm · ref missing %llu"
                        "surplus %llu stretched %llu raises %llu · fill mean %.0f max %zu · delay %.0f\n",
                        step ? "step" : "fractional", ppm, a.erle2ndHalf, b.erle2ndHalf, z1.erle2ndHalf, b.estPpm,
                        (unsigned long long)b.underrun, (unsigned long long)b.discard, (unsigned long long)b.stretched,
                        (unsigned long long)b.raised, b.fillAvg, b.fillMax, b.lagFinal);
            if (std::getenv("AECSIM_SERIES")) {   // diagnostics: window ERLE series
                std::printf("    ERLE/sn:");
                for (double v : b.erleWin) std::printf(" %.0f", std::isnan(v) ? -1.0 : v);
                std::printf("\n    doluluk min/sn:");
                for (double v : b.fillMinWin) std::printf(" %.0f", v);
                std::printf("\n");
            }
            CHECK(b.active, "compensation did not activate");
            CHECK(std::fabs(b.estPpm - ppm) <= kEstTolPpm, "drift estimate %.2f (true %.0f)", b.estPpm, ppm);
            const double gap = step ? kAecSimGapStepDb : kAecSimGapDb;
            CHECK(b.erle2ndHalf >= m1 - gap, "%+.0f ppm ERLE %.1f, more than %.0f dB below the 0 ppm mean (%.1f)",
                  ppm, b.erle2ndHalf, m1, gap);
            CHECK(b.discard == 0, "reference dropped after convergence");
        }
    }
#else
    std::printf("  no SpeexDSP: skipped\n");
#endif
}

// Long run: 10 min, +100 ± 50 ppm sine, jitter 1 ms — fill bounded, safety net not triggered
void testAecLong() {
#ifdef TELSIZ_HAVE_SPEEXDSP
    SimCfg c;
    c.seconds = 600;
    c.ppm = 100;
    c.rampPpm = 50;
    c.jitterMs = 1.0;
    c.winSec = 10;
    const auto r = simulateAec(c);
    double minLate = 1e9;
    for (size_t w = r.erleWin.size() / 2; w < r.erleWin.size(); ++w)
        if (!std::isnan(r.erleWin[w])) minLate = std::min(minLate, r.erleWin[w]);
    std::printf("  10 min: ERLE second half %.1f dB, worst 10 s window %.1f dB · fill mean %.0f max %zu · missing %llu"
                "surplus %llu · resets %llu\n",
                r.erle2ndHalf, minLate, r.fillAvg, r.fillMax, (unsigned long long)r.underrun,
                (unsigned long long)r.discard, (unsigned long long)r.estResets);
    CHECK(r.discard == 0, "reference dropped (fill limit exceeded)");
    CHECK(r.fillMax <= 480 * 4, "doluluk %zu > 1920", r.fillMax);
    CHECK(r.estResets == 0, "the estimator was reset");
    CHECK(minLate >= kAecLongMinDb, "ERLE fell to %.1f dB in the second half", minLate);
#else
    std::printf("  no SpeexDSP: skipped\n");
#endif
}

// Engine level (real time, AudioEngine): fractional drift model +100 ppm, compensation on
void testAecEngineFrac() {
#ifdef TELSIZ_HAVE_SPEEXDSP
    // 90 s, not 45: the null device is paced by Sleep(), so callback times are quantised to the OS timer
    // (about 15.4 ms on Windows). With a true drift of 0 one rate estimate was off by up to 12.6 ppm after
    // 45 s and 4.9 ppm after 90 s. The limits below compare two such estimates.
    const double sec = 90;
    auto run = [&](bool aec) {
        RunCfg c;
        c.speakers = 2;
        c.seconds = sec;
        c.echoLoop = true;
        c.nearEnd = false;
        c.echoCancel = aec;
        c.noiseSuppression = false;
        c.captureDriftPpm = 100;
        c.driftModel = RunCfg::Drift::Frac;
        c.driftComp = true;   // the experimental compensation (off by default in production) is on in this test
        c.warmupSeconds = 0.5;
        return runScenario(c, true);
    };
    const auto off = run(false);
    const auto on = run(true);
    // measurement: the last 20 s, after convergence (20 s)
    const double eOff = sentEnergyDb(off, sec - 20), eOn = sentEnergyDb(on, sec - 20);
    std::printf("  fractional +100 ppm (engine): ERLE %.1f dB · active %d · estimate capture %+.2f playback %+.2f ppm · ref mean %.0f"
                "· eksik %llu fazla %llu\n",
                eOff - eOn, int(on.m.aecDriftActive), on.m.captureRatePpm, on.m.playbackRatePpm, on.m.refFillAvg,
                (unsigned long long)on.m.refUnderrun, (unsigned long long)on.m.refDiscard);
    CHECK(on.m.aecDriftActive, "compensation did not activate");
    CHECK(std::fabs(on.m.captureRatePpm - on.m.playbackRatePpm - 100.0) <= kEstTolPpm, "drift estimate wrong");
    CHECK(eOff - eOn >= kAecEngineMinDb, "ERLE %.1f dB < %.1f dB", eOff - eOn, kAecEngineMinDb);
#else
    std::printf("  no SpeexDSP: skipped\n");
#endif
}

// A-09 measurement verification: the causality margin formula (ring/playback index, in the same playback stream space)
// is compared with an impulse method independent of the formula: far end impulse train; between the peak in
// the reference given to Speex and the peak in the microphone. Clock ratio, resampler lookahead, fractional position and
// added delay (zero output) are included in this comparison. The measurement must be right before deciding.
void testCausalMeasure() {
#ifdef TELSIZ_HAVE_SPEEXDSP
    struct Case { double ppm; bool comp; RunCfg::Drift model; int echoMs; };
    const Case cases[] = {{0, false, RunCfg::Drift::Frac, 20},   {0, true, RunCfg::Drift::Frac, 20},
                          {200, true, RunCfg::Drift::Frac, 20},  {-200, true, RunCfg::Drift::Frac, 20},
                          {200, false, RunCfg::Drift::Frac, 20}, {100, true, RunCfg::Drift::Frac, 40},
                          {0, false, RunCfg::Drift::Step, 20}};
    for (const auto& k : cases) {
        RunCfg c;
        c.speakers = 0;
        c.seconds = 40;
        c.echoLoop = true;
        c.nearEnd = false;
        c.noiseSuppression = false;
        c.captureDriftPpm = k.ppm;
        c.driftModel = k.model;
        c.driftComp = k.comp;
        c.echoDelayMs = k.echoMs;
        c.impulsePeriod = 4801;   // ~100 ms, not a multiple of the block (the phase moves each impulse)
        c.warmupSeconds = 0.5;
        const auto r = runScenario(c);
        std::vector<double> diff;
        double tMin = 1e18, tMax = -1e18;
        for (const auto& s : r.impulses) {
            diff.push_back(std::fabs(s.trueMargin - s.formula));
            tMin = std::min(tMin, s.trueMargin);
            tMax = std::max(tMax, s.trueMargin);
        }
        std::sort(diff.begin(), diff.end());
        const double med = diff.empty() ? 1e9 : diff[diff.size() / 2];
        const double p95 = diff.empty() ? 1e9 : diff[diff.size() * 95 / 100];
        const double mx = diff.empty() ? 1e9 : diff.back();
        std::printf("  %s %+.0f ppm, echo %d ms, compensation %s: impulses %zu · |true−formula| median %.2f, 95%% %.2f, max"
                    "%.2f samples · true margin %.1f..%.1f\n",
                    k.model == RunCfg::Drift::Frac ? "fractional" : "step", k.ppm, k.echoMs, k.comp ? "on" : "off",
                    r.impulses.size(), med, p95, mx, tMin, tMax);
        CHECK(r.impulses.size() > 200, "too few impulse matches (%zu)", r.impulses.size());
        CHECK(med <= 1.0 && p95 <= 2.0, "causality formula does not match the impulse measurement (median %.2f, 95%% %.2f)", med, p95);
    }
#else
    std::printf("  no SpeexDSP: skipped\n");
#endif
}

#if defined(TELSIZ_RNNOISE_X86_RTCD)
extern "C" int rnn_select_arch(void);
#endif

// 16.3: the RNNoise x86 SIMD path (SSE4.1/AVX2+FMA, run time choice) must give the same result as the generic SSE2 path.
// The same synthetic input (speech-like harmonics + noise) is processed with two separate states; the reference is produced by
// forcing the SSE2 path with TELSIZ_RNN_ARCH=0. Differences from FMA/summation order must stay at rounding level.
void testRnnoiseSimd() {
#if defined(TELSIZ_HAVE_RNNOISE) && defined(TELSIZ_RNNOISE_X86_RTCD)
    auto setArch = [](const char* v) {
#ifdef _WIN32
        _putenv_s("TELSIZ_RNN_ARCH", v);
#else
        if (*v) setenv("TELSIZ_RNN_ARCH", v, 1); else unsetenv("TELSIZ_RNN_ARCH");
#endif
    };
    setArch("");
    const int best = rnn_select_arch();
    std::printf("  selected path: %d (0=SSE2, 1=SSE4.1, 2=AVX2)\n", best);
    constexpr int N = NoiseSuppressor::kFrameSize, kFrames = 600;   // 6 sn
    std::vector<float> in(size_t(N) * kFrames);
    uint32_t rng = 12345;
    for (size_t i = 0; i < in.size(); ++i) {
        rng = rng * 1664525u + 1013904223u;
        const double t = double(i) / 48000.0;
        const double env = 0.5 + 0.5 * std::sin(2 * 3.14159265 * 3.0 * t);   // hece benzeri genlik
        double v = 0;
        for (int h = 1; h <= 8; ++h) v += std::sin(2 * 3.14159265 * 140.0 * h * t) / h;
        const bool speech = (i / 48000) % 2 == 0;                              // 1 s speech, 1 s noise only
        const double noise = double(int32_t(rng >> 8) - (1 << 23)) / double(1 << 23);
        in[i] = float((speech ? 0.12 * env * v : 0.0) + 0.02 * noise);
    }
    // Unaligned buffer: shifted by 1 float
    std::vector<float> scratch(size_t(N) + 1);
    float* un = scratch.data() + 1;
    auto run = [&](const char* arch, std::vector<float>& out, std::vector<float>& vad) {
        setArch(arch);
        NoiseSuppressor ns;
        out.resize(in.size());
        vad.resize(kFrames);
        for (int f = 0; f < kFrames; ++f) {
            std::memcpy(un, &in[size_t(f) * N], sizeof(float) * N);
            vad[size_t(f)] = ns.process(un);
            std::memcpy(&out[size_t(f) * N], un, sizeof(float) * N);
        }
    };
    std::vector<float> ref, vadRef;
    run("0", ref, vadRef);
    for (int arch = 1; arch <= best; ++arch) {
        std::vector<float> out, vadOut;
        const char a[2] = {char('0' + arch), 0};
        run(a, out, vadOut);
        double sig = 0, err = 0, maxAbs = 0, maxVad = 0;
        bool finite = true;
        for (size_t i = 0; i < in.size(); ++i) {
            finite = finite && std::isfinite(out[i]);
            const double d = double(out[i]) - ref[i];
            sig += double(ref[i]) * ref[i];
            err += d * d;
            maxAbs = std::max(maxAbs, std::abs(d));
        }
        for (int f = 0; f < kFrames; ++f)
            maxVad = std::max(maxVad, double(std::abs(vadOut[size_t(f)] - vadRef[size_t(f)])));
        const double snr = err > 0 ? 10 * std::log10(sig / err) : 200.0;
        std::printf("  path %d ↔ SSE2: SNR %.1f dB, largest sample difference %.2e, largest VAD difference %.2e\n", arch, snr,
                    maxAbs, maxVad);
        CHECK(finite, "path %d produced a non-finite sample", arch);
        CHECK(sig > 0, "reference output silent");
        // Thresholds (16.3 measurement, AVX2 ↔ SSE2): MSVC SNR 72.5 dB, sample difference 9.5e-5, VAD difference 7.0e-3; GCC 15 SNR 72.3 dB,
        // sample difference 1.1e-4, VAD difference 1.06e-2. SSE4.1 is bit identical on both compilers. A ~0.01 difference in VAD probability
        // does not affect the voice gate decision (threshold ~0.5).
        CHECK(snr >= 60.0, "yol %d SNR %.1f dB < 60", arch, snr);
        CHECK(maxAbs < 1e-3, "path %d sample difference %.2e", arch, maxAbs);
        CHECK(maxVad < 0.03, "path %d VAD difference %.2e", arch, maxVad);
    }
    setArch("");
    if (best == 0) std::printf("  the processor has no SSE4.1: no SIMD path to compare\n");
#else
    std::printf("  RNNoise x86 runtime selection not compiled, skipped\n");
#endif
}

} // namespace

int main(int argc, char** argv) {
    const std::string only = argc > 1 ? argv[1] : "";
    std::map<std::string, std::function<void()>> tests = {
        {"histogram", testHistogram},
        {"tx20", [] { testTxFraming(false); }},
        {"tx10", [] { testTxFraming(true); }},
        {"vad", testVadOnset},
        {"mix", testMixRealtime},
        {"churn", testChurn},
        {"clip", testClipStorm},
        {"deafen", testDeafen},
        {"drain", testDrainEngine},
        {"drainclick", testDrainClick},
        {"device", testDeviceRecovery},
        {"aec", [] { testAec(0, 10.0); }},
        {"aecdrift", [] { testAec(300, 6.0); }},
        {"startstop", testStartStop},
        {"lifecycle", testLifecycle},
        {"reliab", testReliability},
        {"drift", testClockDrift},
        {"spike", testJitterSpikeRecovery},
        {"ratest", testRateEstimator},
        {"fracres", testFracResampler},
        {"aecsim", testAecSim},
        {"aeclong", testAecLong},
        {"aecfrac", testAecEngineFrac},
        {"aeccausal", testCausalMeasure},
        {"rnnsimd", testRnnoiseSimd},
    };
    for (auto& [name, fn] : tests) {
        if (!only.empty() && only != name) continue;
        const int before = gFail;
        std::printf("[%s]\n", name.c_str());
        std::fflush(stdout);
        fn();
        std::printf("  %s\n", gFail == before ? "PASSED" : "FAILED");
        std::fflush(stdout);
    }
    std::printf("%s (%d errors)\n", gFail ? "FAILED" : "ALL AUDIO TESTS PASSED", gFail);
    return gFail ? 1 : 0;
}
