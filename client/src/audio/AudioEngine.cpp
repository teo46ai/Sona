#include "app/TrNoop.h"
#include "AudioEngine.h"
#include "ClockDrift.h"
#include "SoundSynth.h"

#include "JitterBuffer.h"
#include "NoiseSuppressor.h"
#include "VoiceFilters.h"
#include "Protocol.h"
#include "platform/Platform.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

#include <miniaudio.h>
#ifdef TELSIZ_HAVE_SPEEXDSP
#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>
#endif
#if __has_include(<opus.h>)
#include <opus.h>
#else
#include <opus/opus.h>
#endif

namespace {
constexpr int kRate = proto::kAudioSampleRate;
constexpr int kFrame20 = proto::kAudioFrameSamples; // 960
constexpr int kFrame10 = NoiseSuppressor::kFrameSize; // 480
constexpr int kMaxOpusFrame = 5760;
constexpr int kPrerollMs = 40;     // so leading syllables are not clipped when VAD opens
constexpr int kVadHangoverMs = 300;
constexpr int kEchoTail = 48000 * 150 / 1000; // AEC filter length: 150 ms echo tail
// The server default is 64 users; a limit far above that, so forged UDP userIds
// cannot grow the remote voice maps without bound.
constexpr size_t kMaxRemotes = 256;

float dbFromRms(const float* s, int n) {
    double acc = 0;
    for (int i = 0; i < n; ++i) acc += double(s[i]) * s[i];
    const double rms = std::sqrt(acc / n);
    return rms < 1e-9 ? -100.0f : float(20.0 * std::log10(rms));
}

inline float softClip(float x) {
    const float a = std::fabs(x);
    if (a <= 0.9f) return x;
    const float y = 0.9f + 0.1f * std::tanh((a - 0.9f) / 0.1f);
    return x < 0 ? -y : y;
}

std::atomic<bool> gNullBackend{false};   // tests only
std::atomic<bool> gHideNamed{false};     // tests only: findDevice finds no name
std::atomic<bool> gProAudio{false};      // measurement only (A-10): WASAPI MMCSS "Pro Audio"
std::atomic<bool> gRateTrack{false};     // measurement only: device rate estimate even with compensation off (passive)

bool findDevice(ma_context* ctx, ma_device_type type, const std::string& name, ma_device_id& out) {
    if (name.empty() || gHideNamed.load()) return false;
    ma_device_info* pb = nullptr;
    ma_device_info* cp = nullptr;
    ma_uint32 pbCount = 0, cpCount = 0;
    if (ma_context_get_devices(ctx, &pb, &pbCount, &cp, &cpCount) != MA_SUCCESS) return false;
    ma_device_info* list = type == ma_device_type_playback ? pb : cp;
    const ma_uint32 count = type == ma_device_type_playback ? pbCount : cpCount;
    for (ma_uint32 i = 0; i < count; ++i) {
        if (name == list[i].name) {
            out = list[i].id;
            return true;
        }
    }
    return false;
}

std::vector<std::string> listDevices(bool capture) {
    std::vector<std::string> names;
    ma_context ctx;
    ma_backend nullBackend[] = {ma_backend_null};
    const bool useNull = gNullBackend.load();
    if (ma_context_init(useNull ? nullBackend : nullptr, useNull ? 1 : 0, nullptr, &ctx) != MA_SUCCESS) return names;
    ma_device_info* pb = nullptr;
    ma_device_info* cp = nullptr;
    ma_uint32 pbCount = 0, cpCount = 0;
    if (ma_context_get_devices(&ctx, &pb, &pbCount, &cp, &cpCount) == MA_SUCCESS) {
        ma_device_info* list = capture ? cp : pb;
        const ma_uint32 count = capture ? cpCount : pbCount;
        for (ma_uint32 i = 0; i < count; ++i) names.emplace_back(list[i].name);
    }
    ma_context_uninit(&ctx);
    return names;
}


// Device notification (miniaudio thread). "Stopped": removal, driver stream invalidation
// (AUDCLNT_E_DEVICE_INVALIDATED), return from sleep... or our own close (onDeviceStopped tells them apart).
void notifyCb(const ma_device_notification* n) {
    if (n && n->type == ma_device_notification_type_stopped && n->pDevice && n->pDevice->pUserData)
        static_cast<AudioEngine*>(n->pDevice->pUserData)->onDeviceStopped();
}

void captureCb(ma_device* dev, void*, const void* in, ma_uint32 n) {
    if (in) static_cast<AudioEngine*>(dev->pUserData)->onCapture(static_cast<const float*>(in), n);
}
void playbackCb(ma_device* dev, void* out, const void*, ma_uint32 n) {
    static_cast<AudioEngine*>(dev->pUserData)->onPlayback(static_cast<float*>(out), n);
}
#ifdef _WIN32
void loopbackCb(ma_device* dev, void*, const void* in, ma_uint32 n) {
    if (in) static_cast<AudioEngine*>(dev->pUserData)->onLoopback(static_cast<const float*>(in), n);
}
#endif
} // namespace

// -----------------------------------------------------------------------------
struct AudioEngine::Impl {
    ma_context ctx{};
    bool ctxOk = false;
    ma_device capture{};
    ma_device playback{};
    ma_device loopback{};
    bool captureOk = false;
    bool playbackOk = false;
    bool loopbackOk = false;
    std::string openedIn, openedOut;
    // fallbackIn: the microphone chosen by name is missing -> capture OFF (no sound from another microphone is
    // sent unannounced). fallbackOut: the chosen output is missing -> default output. (written by the UI thread)
    std::atomic<bool> fallbackIn{false}, fallbackOut{false};

    // A-09: clock drift (estimators in device callbacks, aligner on the DSP thread)
    clockdrift::RateEstimator capEst{false}, playEst{true};
    clockdrift::EchoRefAligner aligner;
    std::atomic<bool> alignReset{true};
    bool alignWasComp = false;   // DSP only
    // Tests only (A-09 causality measurement): each frame the DSP writes {capture index, playback index of
    // out[0], step} and the impulse peaks in the reference (capture index). The rings are allocated on first
    // activation (no memory in normal use) and not freed while the engine lives.
    std::atomic<bool> tapOn{false};
    std::atomic<int> stallEvery{0}, stallMs{0};   // tests only: late DSP wakeup
    uint64_t stallCount = 0;                      // DSP only
    std::unique_ptr<SpscRing<double>> tapFrames, tapPeaks;
    // Is A-09 experimental compensation (Config::aecDriftComp) on: when off the callbacks do no
    // rate estimate / reference timestamp work (a single atomic read).
    std::atomic<bool> driftTrack{false};
    // Tests only (Self-Healing fault injection): callbacks skip the work / the next n device opens count as failed
    std::atomic<bool> stallCb{false};
    std::atomic<int> failOpens{0};

    NoiseSuppressor ns;
    HighPassFilter hp;          // desk vibration / hum
    TransientSuppressor ts;     // keyboard, click, knock
    LevelGate gate;             // uzak ses filtresi
    bool hpWasOn = true;
#ifdef TELSIZ_HAVE_SPEEXDSP
    SpeexEchoState* echo = nullptr;
    SpeexPreprocessState* echoPp = nullptr;
#endif
    int encFrame = kFrame20;   // 960 (20 ms) veya 480 (10 ms)
    OpusEncoder* enc = nullptr;
    OpusEncoder* streamEnc = nullptr;
    Config pc; // local settings copy of the processing thread

    std::atomic<float> outVolume{1.0f};
    std::vector<float> scratch = std::vector<float>(48000 * 2);

    // DSP thread packet buffers: no allocation per frame
    static constexpr size_t kMaxVoicePkt = proto::kAudioHeaderSize + 1275;
    std::array<uint8_t, kMaxVoicePkt> txPkt{};
    struct PrerollPkt {
        std::array<uint8_t, kMaxVoicePkt> data{};
        size_t len = 0;
    };
    static constexpr size_t kPrerollCap = 4;   // 40 ms / 10 ms
    std::array<PrerollPkt, kPrerollCap> preroll{};
    size_t prerollHead = 0, prerollCount = 0;

    // --- measurement (AudioMetrics.h): each histogram has one writer, next to the writing thread
    struct MetricState {
        audiometrics::Histogram capture, captureInterval;   // capture callback
        audiometrics::Histogram playback, playbackInterval; // playback callback
        // Writer: the callback concerned; resetMetrics (UI) zeroes -> atomic (relaxed, lock free; TSan race)
        std::atomic<uint64_t> lastCapNs{0};
        std::atomic<uint64_t> lastPlayNs{0};
        audiometrics::Histogram loopback;                // system sound callback
        audiometrics::Histogram dspFrame, captureToSend; // DSP
        audiometrics::Histogram stage[kStageCount];      // DSP
        audiometrics::Histogram jbDelay, playLockWait, playLockHold; // playback
        audiometrics::Histogram netLockWait, netLockHold;            // network
        audiometrics::Histogram ctlLockHold;                         // UI
        audiometrics::Counter captureOverflow;                       // yakalama
        audiometrics::Counter captureGated, dspActivations;          // 16.2: DSP demand gate
        audiometrics::Counter jbDrained;                             // playback: frames dropped while draining
        audiometrics::Counter loopbackOverflow;                      // sistem sesi
        audiometrics::Counter captureLatencyDrop, refUnderrun, refDiscard, captureRingMax, refRingMax,
            packetsSent, bytesSent;                                  // DSP
        std::atomic<bool> stageTiming{false};
        std::atomic<uint64_t> deviceLost{0}, deviceRecovered{0};     // multiple writers: fetch_add
        std::atomic<uint64_t> preferredRestored{0};                  // UI
        std::atomic<int64_t> aecStepPpb{0}, aecServoPpb{0}, refFillAvg{0};   // DSP
        std::atomic<uint64_t> refStretch{0};                                 // DSP
        std::atomic<uint64_t> refWriteNs{0};    // playback: callback time of the last AEC reference write
        std::atomic<uint32_t> lastRefBlockA{480};
        std::atomic<int64_t> refLag{0};                       // DSP
        std::atomic<uint64_t> refRaised{0};                   // DSP
        std::atomic<uint64_t> refRaiseEv{0}, refDropEv{0};    // DSP
        std::atomic<bool> aecDriftActive{false};                             // DSP
        // A-09 diagnostics: difference between the playback stream sample index and the reference ring index
        uint64_t playWritten = 0;                             // playback only: total samples played
        std::atomic<int64_t> refPlayOffset{0};                // playback writes, DSP reads

        // Capture→send latency: the capture thread records on every callback the total samples written to the
        // ring and the time; the DSP finds when the last sample of a frame entered.
        static constexpr size_t kCapHist = 64;
        std::array<std::atomic<uint64_t>, kCapHist> capEnd{}, capTime{};
        std::atomic<uint64_t> capIdx{0};
        uint64_t capWritten = 0;   // capture thread only
        uint64_t dspConsumed = 0;  // DSP only: samples read from the ring + dropped
    } m;
    // Jitter buffer totals of removed remote voices (under remoteMutex_): so Performance Monitor
    // counters do not go backwards when a remote voice leaves (monotonic session total).
    struct JbTotals { uint64_t lost = 0, late = 0, underrunPlc = 0, fecOk = 0, plc = 0; } retired;
};

struct AudioEngine::Remote {
    JitterBuffer jb;
    OpusDecoder* dec = nullptr;
    std::vector<float> pcm = std::vector<float>(kMaxOpusFrame * 2);
    int pcmLen = 0;
    int pcmPos = 0;
    float volume = 1.0f;
    uint64_t lastVoiceUs = 0;
    std::vector<uint8_t> pkt, fec;
    // A-07: head of the frame dropped while draining (continuous with the previous output); the next frame's first
    // kXfade samples crossfade from it (fixed array: no allocation in the playback callback).
    static constexpr int kXfade = 120;   // 2.5 ms
    std::array<float, kXfade * 2> xfade{};
    bool xfadePending = false;
    uint64_t fecOk = 0, plc = 0;   // lost frames: recovered with FEC / concealed with PLC (under remoteMutex_, written by playback)

    Remote() {
        int e = 0;
        dec = opus_decoder_create(kRate, 2, &e); // mono streams are decoded to stereo too
        // pop() COPIES FEC data into fec: without reserved capacity the playback callback
        // allocates on the first loss (only fec is needed because pkt is swapped).
        fec.reserve(JitterBuffer::kMaxPayload);
        pkt.reserve(JitterBuffer::kMaxPayload);
    }
    ~Remote() {
        if (dec) opus_decoder_destroy(dec);
    }
};

// -----------------------------------------------------------------------------
AudioEngine::AudioEngine() : d(std::make_unique<Impl>()) {
    frame20_.assign(kFrame20, 0.0f);
}

AudioEngine::~AudioEngine() { stop(); }

std::vector<std::string> AudioEngine::inputDevices() { return listDevices(true); }
std::vector<std::string> AudioEngine::outputDevices() { return listDevices(false); }

bool AudioEngine::loopbackSupported() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

bool AudioEngine::noiseSuppressionAvailable() { return NoiseSuppressor::available(); }

bool AudioEngine::echoCancelAvailable() {
#ifdef TELSIZ_HAVE_SPEEXDSP
    return true;
#else
    return false;
#endif
}

bool AudioEngine::start(const Config& cfg, std::string* err) {
    stop();
    {
        std::lock_guard lk(cfgMutex_);
        cfg_ = cfg;
    }
    d->outVolume = cfg.outputVolume;
    d->driftTrack.store(cfg.aecDriftComp || gRateTrack.load(), std::memory_order_relaxed);
    cfgDirty_ = true;

    ma_backend nullBackend[] = {ma_backend_null};
    const bool useNull = gNullBackend.load();
    if (ma_context_init(useNull ? nullBackend : nullptr, useNull ? 1 : 0, nullptr, &d->ctx) != MA_SUCCESS) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Ses alt sistemi başlatılamadı");
        return false;
    }
    d->ctxOk = true;

    running_ = true;
    procThread_ = std::thread(&AudioEngine::processLoop, this);

    if (!openDevices(err)) {
        stop();
        return false;
    }
    return true;
}

bool AudioEngine::startHeadless(const Config& cfg) {
    stop();
    {
        std::lock_guard lk(cfgMutex_);
        cfg_ = cfg;
    }
    d->outVolume = cfg.outputVolume;
    d->driftTrack.store(cfg.aecDriftComp || gRateTrack.load(), std::memory_order_relaxed);
    cfgDirty_ = true;
    resetDriftEstimators();
    running_ = true;
    procThread_ = std::thread(&AudioEngine::processLoop, this);
    return true;
}

void AudioEngine::stop() {
    stopStreamAudio();
    closeDevices();
    if (running_.exchange(false)) {
        procSem_.release();
        if (procThread_.joinable()) procThread_.join();
    }
    if (d->enc) { opus_encoder_destroy(d->enc); d->enc = nullptr; }
    if (d->streamEnc) { opus_encoder_destroy(d->streamEnc); d->streamEnc = nullptr; }
#ifdef TELSIZ_HAVE_SPEEXDSP
    if (d->echoPp) { speex_preprocess_state_destroy(d->echoPp); d->echoPp = nullptr; }
    if (d->echo) { speex_echo_state_destroy(d->echo); d->echo = nullptr; }
#endif
    aecActive_ = false;
    if (d->ctxOk) { ma_context_uninit(&d->ctx); d->ctxOk = false; }
}

void AudioEngine::resetDriftEstimators() {
    // Called while devices are closed (or at headless start): new device = new clock
    d->capEst.requestReset();
    d->playEst.requestReset();
    d->alignReset.store(true, std::memory_order_release);
}

bool AudioEngine::openDevices(std::string* err) {
    const Config c = config();
    resetDriftEstimators();
    d->stallCb.store(false, std::memory_order_relaxed);   // test: reopening the device removes the silent stall

    ma_device_id inId{}, outId{};
    const bool hasIn = findDevice(&d->ctx, ma_device_type_capture, c.inputDevice, inId);
    const bool hasOut = findDevice(&d->ctx, ma_device_type_playback, c.outputDevice, outId);
    d->fallbackIn = !c.inputDevice.empty() && !hasIn;
    d->fallbackOut = !c.outputDevice.empty() && !hasOut;
    nextPreferredCheckUs_ = platform::monotonicUs() + 3'000'000;

    // --- Microphone. If the microphone chosen by name is missing there is NO fallback to the default: sound must not be
    // sent from another microphone without the user knowing. Capture stays off; recoverDevices waits for it.
    ma_device_config dc = ma_device_config_init(ma_device_type_capture);
    dc.capture.pDeviceID = hasIn ? &inId : nullptr;
    dc.capture.format = ma_format_f32;
    dc.capture.channels = 1;
    dc.sampleRate = kRate;
    dc.periodSizeInMilliseconds = 10;
    dc.performanceProfile = ma_performance_profile_low_latency;
    dc.dataCallback = captureCb;
    dc.notificationCallback = notifyCb;
    if (gProAudio.load()) dc.wasapi.usage = ma_wasapi_usage_pro_audio;   // A-10 measurement; not the default
    dc.pUserData = this;
    auto takeInjectedFail = [&] {
        int n = d->failOpens.load(std::memory_order_relaxed);
        while (n > 0 && !d->failOpens.compare_exchange_weak(n, n - 1)) {}
        return n > 0;
    };
    if (d->fallbackIn.load()) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Seçili mikrofon bulunamadı");
    } else if (takeInjectedFail()) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Mikrofon açılamadı");
    } else if (ma_device_init(&d->ctx, &dc, &d->capture) == MA_SUCCESS && ma_device_start(&d->capture) == MA_SUCCESS) {
        d->captureOk = true;
    } else {
        devicesClosing_ = true;
        ma_device_uninit(&d->capture);
        devicesClosing_ = false;
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Mikrofon açılamadı");
    }

    // --- Speaker / headset
    ma_device_config pc = ma_device_config_init(ma_device_type_playback);
    pc.playback.pDeviceID = hasOut ? &outId : nullptr;
    pc.playback.format = ma_format_f32;
    pc.playback.channels = 2;
    pc.sampleRate = kRate;
    pc.periodSizeInMilliseconds = 10;
    pc.performanceProfile = ma_performance_profile_low_latency;
    pc.noPreSilencedOutputBuffer = MA_TRUE; // we zero it ourselves anyway
    pc.dataCallback = playbackCb;
    pc.notificationCallback = notifyCb;
    if (gProAudio.load()) pc.wasapi.usage = ma_wasapi_usage_pro_audio;
    pc.pUserData = this;
    if (takeInjectedFail()) {
        if (err) *err = d->captureOk ? QT_TRANSLATE_NOOP("Engine", "Ses çıkış cihazı açılamadı") : QT_TRANSLATE_NOOP("Engine", "Ses cihazları açılamadı");
    } else if (ma_device_init(&d->ctx, &pc, &d->playback) == MA_SUCCESS && ma_device_start(&d->playback) == MA_SUCCESS) {
        d->playbackOk = true;
    } else {
        devicesClosing_ = true;
        ma_device_uninit(&d->playback);
        devicesClosing_ = false;
        if (err) *err = d->captureOk ? QT_TRANSLATE_NOOP("Engine", "Ses çıkış cihazı açılamadı") : QT_TRANSLATE_NOOP("Engine", "Ses cihazları açılamadı");
    }

    d->openedIn = c.inputDevice;
    d->openedOut = c.outputDevice;
    openedNs_ = audiometrics::nowNs();   // callback age is counted from now (an old stamp must not mislead on reopen)
    return d->captureOk || d->playbackOk;
}

void AudioEngine::closeDevices() {
    devicesClosing_ = true;   // the "stopped" notice of uninit must not count as device loss
    if (d->captureOk) { ma_device_uninit(&d->capture); d->captureOk = false; }
    if (d->playbackOk) { ma_device_uninit(&d->playback); d->playbackOk = false; }
    devicesClosing_ = false;
}

// Every device that should be open is: capture being off without the chosen microphone is expected
bool AudioEngine::devicesUsable() const { return (d->captureOk || d->fallbackIn.load()) && d->playbackOk; }
bool AudioEngine::selectedInputMissing() const { return d->ctxOk && d->fallbackIn.load(); }

AudioEngine::DeviceHealth AudioEngine::deviceHealth() const {
    DeviceHealth h;
    h.up = running_.load() && d->ctxOk;
    h.usable = devicesUsable();
    h.lost = deviceLost_.load();
    h.capOpen = d->captureOk;
    h.playOpen = d->playbackOk;
    h.fallbackIn = d->fallbackIn.load();
    const uint64_t now = audiometrics::nowNs();
    auto age = [&](uint64_t last) -> int64_t {
        const uint64_t ref = std::max(last, openedNs_);
        return now > ref ? int64_t((now - ref) / 1'000'000) : 0;
    };
    if (h.capOpen) h.capAgeMs = age(d->m.lastCapNs.load(std::memory_order_relaxed));
    if (h.playOpen) h.playAgeMs = age(d->m.lastPlayNs.load(std::memory_order_relaxed));
    return h;
}

void AudioEngine::requestDeviceRecovery() {
    if (d->ctxOk) deviceLost_ = true;   // the existing A-08 path (recoverDevices; 2 s rate limit) reopens
}

void AudioEngine::stallCallbacksForTesting(bool on) { d->stallCb.store(on, std::memory_order_relaxed); }
void AudioEngine::failOpensForTesting(int n) { d->failOpens.store(n, std::memory_order_relaxed); }

void AudioEngine::useNullBackendForTesting(bool on) { gNullBackend = on; }
void AudioEngine::hideNamedDevicesForTesting(bool on) { gHideNamed = on; }
void AudioEngine::useProAudioForTesting(bool on) { gProAudio = on; }
void AudioEngine::trackRatesForTesting(bool on) { gRateTrack = on; }
void AudioEngine::setEchoTapForTesting(bool on) {
    if (on && !d->tapFrames) {   // the DSP reads tapOn with acquire: the rings are visible before it
        d->tapFrames = std::make_unique<SpscRing<double>>(1 << 16);
        d->tapPeaks = std::make_unique<SpscRing<double>>(1 << 12);
    }
    d->tapOn.store(on && d->tapFrames, std::memory_order_release);
}
void AudioEngine::setAlignerParamsForTesting(const clockdrift::AlignerParams& p) { d->aligner.setParams(p); }
void AudioEngine::setDspStallForTesting(int every, int ms) {
    d->stallMs.store(ms, std::memory_order_relaxed);
    d->stallEvery.store(every, std::memory_order_relaxed);
}
size_t AudioEngine::readEchoTapFrames(double* out, size_t maxRecords) {
    if (!d->tapFrames) return 0;
    const size_t n = std::min(maxRecords, d->tapFrames->available() / 3);
    return d->tapFrames->read(out, n * 3) / 3;
}
size_t AudioEngine::readEchoTapPeaks(double* out, size_t max) { return d->tapPeaks ? d->tapPeaks->read(out, max) : 0; }

void AudioEngine::onDeviceStopped() {
    if (devicesClosing_.load()) return;
    deviceLost_ = true;
    d->m.deviceLost.fetch_add(1, std::memory_order_relaxed);   // capture and playback threads
}

bool AudioEngine::recoverDevices() {
    if (!d->ctxOk) return false;
    const uint64_t now = platform::monotonicUs();
    if (!deviceLost_.load()) {
        // A-12: if the chosen microphone is missing (capture off) or output fell back to the default,
        // open the chosen device when it is plugged back in
        if (!(d->fallbackIn.load() || d->fallbackOut.load()) || now < nextPreferredCheckUs_) return false;
        nextPreferredCheckUs_ = now + 3'000'000;
        const Config c = config();
        ma_device_id id{};
        const bool back = (d->fallbackIn.load() && findDevice(&d->ctx, ma_device_type_capture, c.inputDevice, id)) ||
                          (d->fallbackOut.load() && findDevice(&d->ctx, ma_device_type_playback, c.outputDevice, id));
        if (!back) return false;
        closeDevices();
        openDevices(nullptr);
        const bool ok = devicesUsable();
        if (ok) d->m.preferredRestored.fetch_add(1, std::memory_order_relaxed);
        else deviceLost_ = true;   // could not open: hand over to the loss recovery path
        return ok;
    }
    if (now < nextRecoverUs_) return false;
    nextRecoverUs_ = now + 2'000'000;
    deviceLost_ = false;
    closeDevices();
    openDevices(nullptr);   // without the chosen microphone capture stays off; without the chosen output the default
    const bool ok = devicesUsable();
    if (ok) d->m.deviceRecovered.fetch_add(1, std::memory_order_relaxed);
    else deviceLost_ = true;   // the device is not there yet: again on the next attempt
    return ok;
}

void AudioEngine::applyConfig(const Config& cfg) {
    bool devicesChanged = false;
    {
        std::lock_guard lk(cfgMutex_);
        devicesChanged = cfg.inputDevice != d->openedIn || cfg.outputDevice != d->openedOut;
        cfg_ = cfg;
    }
    d->outVolume = cfg.outputVolume;
    d->driftTrack.store(cfg.aecDriftComp || gRateTrack.load(), std::memory_order_relaxed);
    cfgDirty_ = true;
    if (devicesChanged && d->ctxOk) {
        closeDevices();
        openDevices(nullptr);
    }
}

AudioEngine::Config AudioEngine::config() const {
    std::lock_guard lk(cfgMutex_);
    return cfg_;
}

void AudioEngine::setSender(PacketSender s, uint32_t localUserId) {
    std::lock_guard lk(senderMutex_);
    sender_ = std::move(s);
    localUserId_ = localUserId;
}

// ----------------------------------------------------------------- yakalama
void AudioEngine::onCapture(const float* in, uint32_t frames) {
    if (d->stallCb.load(std::memory_order_relaxed)) return;   // test: silent callback stall
    auto& m = d->m;
    const uint64_t t0 = audiometrics::nowNs();
    const uint64_t prevCap = m.lastCapNs.exchange(t0, std::memory_order_relaxed);
    if (prevCap && t0 > prevCap) m.captureInterval.record(t0 - prevCap);
    if (d->driftTrack.load(std::memory_order_relaxed)) d->capEst.update(t0, frames);
    // 16.2: without DSP demand do not write the ring or wake the DSP (timestamps above are updated: health H2 unaffected)
    if (dspDemand_.load(std::memory_order_relaxed) == 0) {
        capGated_.store(true, std::memory_order_relaxed);
        m.captureGated.add(frames);
        m.capture.record(audiometrics::nowNs() - t0);
        return;
    }
    if (capGated_.exchange(false, std::memory_order_relaxed))
        capActiveStart_.store(captureRing_.writeIndex(), std::memory_order_release);   // a new demand period starts here
    const size_t w = captureRing_.write(in, frames);
    if (w < frames) m.captureOverflow.add(frames - w);
    // for the capture→send measurement: total samples and time at the end of this callback
    m.capWritten += w;
    const uint64_t k = m.capIdx.load(std::memory_order_relaxed);
    m.capTime[k % m.kCapHist].store(t0, std::memory_order_relaxed);
    m.capEnd[k % m.kCapHist].store(m.capWritten, std::memory_order_release);
    m.capIdx.store(k + 1, std::memory_order_release);
    procSem_.release();
    m.capture.record(audiometrics::nowNs() - t0);
}

void AudioEngine::onLoopback(const float* in, uint32_t frames) {
    if (!loopbackActive_.load(std::memory_order_relaxed)) return;
    const uint64_t t0 = audiometrics::nowNs();
    const size_t n = size_t(frames) * 2;
    const size_t w = loopbackRing_.write(in, n);
    if (w < n) d->m.loopbackOverflow.add(n - w);
    procSem_.release();
    d->m.loopback.record(audiometrics::nowNs() - t0);
}

void AudioEngine::rebuildEncoder() {
    d->pc = config();
    const Config& c = d->pc;
    if (c.highPass && !d->hpWasOn) d->hp.reset();
    d->hpWasOn = c.highPass;
    d->ts.setLevel(c.transientLevel);
    d->gate.set(c.distanceGate, c.distanceGateDb);
    const int newFrame = c.lowLatency ? kFrame10 : kFrame20;
    if (newFrame != d->encFrame) {
        d->encFrame = newFrame;
        frame20Fill_ = 0;
        d->prerollCount = 0;
    }
#ifdef TELSIZ_HAVE_SPEEXDSP
    if (c.echoCancel && !d->echo) {
        d->echo = speex_echo_state_init(kFrame10, kEchoTail);
        int rate = kRate;
        speex_echo_ctl(d->echo, SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
        d->echoPp = speex_preprocess_state_init(kFrame10, kRate);
        int off = 0;
        speex_preprocess_ctl(d->echoPp, SPEEX_PREPROCESS_SET_DENOISE, &off); // RNNoise does the noise suppression
        speex_preprocess_ctl(d->echoPp, SPEEX_PREPROCESS_SET_AGC, &off);
        speex_preprocess_ctl(d->echoPp, SPEEX_PREPROCESS_SET_DEREVERB, &off);
        speex_preprocess_ctl(d->echoPp, SPEEX_PREPROCESS_SET_ECHO_STATE, d->echo);
        int suppress = -45, suppressActive = -15;           // suppress residual echo (dB)
        speex_preprocess_ctl(d->echoPp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS, &suppress);
        speex_preprocess_ctl(d->echoPp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS_ACTIVE, &suppressActive);
        refRing_.discard(refRing_.available());
        d->aligner.reset();
    } else if (!c.echoCancel && d->echo) {
        speex_preprocess_state_destroy(d->echoPp);
        speex_echo_state_destroy(d->echo);
        d->echoPp = nullptr;
        d->echo = nullptr;
    }
    aecActive_ = d->echo != nullptr;
#endif
    if (d->enc) opus_encoder_destroy(d->enc);
    int e = 0;
    d->enc = opus_encoder_create(kRate, 1, c.musicMode ? OPUS_APPLICATION_AUDIO : OPUS_APPLICATION_VOIP, &e);
    if (!d->enc) return;
    opus_encoder_ctl(d->enc, OPUS_SET_BITRATE(std::clamp(c.bitrateKbps, 8, 256) * 1000));
    opus_encoder_ctl(d->enc, OPUS_SET_VBR(1));
    opus_encoder_ctl(d->enc, OPUS_SET_COMPLEXITY(10));
    opus_encoder_ctl(d->enc, OPUS_SET_INBAND_FEC(c.fec ? 1 : 0));
    opus_encoder_ctl(d->enc, OPUS_SET_PACKET_LOSS_PERC(c.fec ? std::clamp(c.expectedLossPct, 1, 30) : 0));
    opus_encoder_ctl(d->enc, OPUS_SET_SIGNAL(c.musicMode ? OPUS_SIGNAL_MUSIC : OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(d->enc, OPUS_SET_BANDWIDTH(OPUS_BANDWIDTH_FULLBAND));
    opus_encoder_ctl(d->enc, OPUS_SET_DTX(0));
    appliedLossPct_ = -2;   // new encoder: the adaptive loss estimate will be reapplied
}

void AudioEngine::setDspDemand(uint32_t bit, bool on) {
    const uint32_t prev = on ? dspDemand_.fetch_or(bit, std::memory_order_acq_rel)
                             : dspDemand_.fetch_and(~bit, std::memory_order_acq_rel);
    // 0→≠0: wake the sleeping DSP thread (lock free). ≠0→0: the thread sleeps by itself on the next turn.
    if (prev == 0 && on) procSem_.release();
}

void AudioEngine::processLoop() {
    platform::setCurrentThreadName("telsiz-audio-dsp");
    platform::setCurrentThreadPriority(platform::ThreadPriority::High);

    float frame10[kFrame10];
    std::vector<float> stereo(size_t(kFrame20) * 2);

    bool dspWasActive = false;
    while (running_.load()) {
        // 16.2: without demand (voice channel / mic test / level meter / stream sound) wait without a timeout:
        // no polling. Wakers: demand 0→1 (setDspDemand), the stream sound callback, stop().
        const bool active = dspDemand_.load(std::memory_order_acquire) != 0;
        const bool loopOn = loopbackActive_.load(std::memory_order_relaxed);
        if (!active && dspWasActive) {
            // running→sleep: indicator/speaking state must not stay stale
            levelDb_.store(-100.0f, std::memory_order_relaxed);
            localSpeaking_.store(false, std::memory_order_relaxed);
        }
        if (active && !dspWasActive) {
            // sleep→running: drop the old AEC reference (single consumer: this thread), reset the aligner.
            // The Speex AEC filter and RNNoise state are kept (same echo path). Stale capture data is dropped below.
            auto& m = d->m;
            refRing_.discard(refRing_.available());
            d->alignReset.store(true, std::memory_order_release);
            frame20Fill_ = 0;
            m.dspActivations.add(1);
        }
        dspWasActive = active;
        if (!active) {
            // no demand: everything in the ring is stale (new data only in a new demand period, flagged)
            const size_t stale = captureRing_.available();
            captureRing_.discard(stale);
            d->m.dspConsumed += stale;
            if (!loopOn) {
                procSem_.acquire();
                continue;   // running_ and demand are checked again
            }
        } else {
            // drop data left from earlier demand periods (the thread may have missed the transition)
            const size_t start = capActiveStart_.load(std::memory_order_acquire);
            const size_t rd = captureRing_.readIndex();
            if (start != rd && start - rd < (size_t(1) << 31)) {
                const size_t stale = std::min(start - rd, captureRing_.available());
                captureRing_.discard(stale);
                d->m.dspConsumed += stale;
            }
        }
        // Wait if there is no data (at most 20 ms). Extra tokens only cause one more empty turn.
        if (running_.load() && captureRing_.available() < size_t(kFrame10) &&
            loopbackRing_.available() < stereo.size())
            (void)procSem_.try_acquire_for(std::chrono::milliseconds(20));
        if (!running_.load()) break;
        if (const int ev = d->stallEvery.load(std::memory_order_relaxed); ev > 0 && ++d->stallCount % uint64_t(ev) == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(d->stallMs.load(std::memory_order_relaxed)));
        if (cfgDirty_.exchange(false)) rebuildEncoder();

        auto& m = d->m;
        // Latency guard: if more than 120 ms piles up (e.g. the thread slept) drop the excess
        const size_t capAvail = captureRing_.available();
        m.captureRingMax.max(capAvail);
        if (capAvail > size_t(kRate / 1000 * 120)) {
            const size_t drop = capAvail - size_t(kFrame20);
            captureRing_.discard(drop);
            m.captureLatencyDrop.add(drop);
            m.dspConsumed += drop;
        }

        while (active && captureRing_.available() >= size_t(kFrame10)) {
            captureRing_.read(frame10, kFrame10);
            m.dspConsumed += kFrame10;
            const uint64_t t0 = audiometrics::nowNs();
            processFrame10(frame10);
            m.dspFrame.recordOver(audiometrics::nowNs() - t0, 10'000'000);
        }
        // loopbackRing_ single consumer rule: discard/read only on the DSP thread
        // (the UI used to discard inside startStreamAudio -> tail_ race).
        if (loopbackReset_.exchange(false, std::memory_order_relaxed))
            loopbackRing_.discard(loopbackRing_.available());
        if (loopbackActive_.load(std::memory_order_relaxed)) {
            while (loopbackRing_.available() >= stereo.size()) {
                loopbackRing_.read(stereo.data(), stereo.size());
                processLoopbackFrame(stereo.data());
            }
        }
    }
}

void AudioEngine::processEcho(float* f) {
#ifdef TELSIZ_HAVE_SPEEXDSP
    if (!d->echo) return;
    auto& m = d->m;
    m.refRingMax.max(refRing_.available());
    // Bound the reference delay: echo must always arrive AFTER the reference (causal).
    // With compensation on, the reference is resampled to the capture clock (A-09, ClockDrift.h).
    float ref[kFrame10];
    uint64_t under = 0, disc = 0;
    const bool comp = d->pc.aecDriftComp;
    if (d->alignReset.exchange(false, std::memory_order_acquire) || comp != d->alignWasComp) d->aligner.reset();
    d->alignWasComp = comp;
    if (comp) {
        double step = 1.0, unc = 0.0;
        const bool ok = clockdrift::driftStep(d->capEst, d->playEst, &step, &unc);
        // Phase independent delay: timestamps of both callbacks + fill of both rings. If a callback came
        // in between while reading (counter/time changed) this frame does not enter the estimate (NaN).
        double lag = std::nan("");
        const uint64_t k1 = m.capIdx.load(std::memory_order_acquire);
        const uint64_t tw1 = m.refWriteNs.load(std::memory_order_acquire);
        const size_t refAvail = refRing_.available();
        const size_t capPending = captureRing_.available();
        const uint64_t tw2 = m.refWriteNs.load(std::memory_order_acquire);
        const uint64_t k2 = m.capIdx.load(std::memory_order_acquire);
        if (k1 == k2 && tw1 == tw2 && k1 > 0 && tw1 > 0) {
            const uint64_t tc = m.capTime[(k1 - 1) % m.kCapHist].load(std::memory_order_relaxed);
            lag = clockdrift::EchoRefAligner::refLag(
                refAvail, int(m.lastRefBlockA.load(std::memory_order_relaxed)), int64_t(tc) - int64_t(tw1),
                capPending, 48e-6 * (1.0 + double(d->playEst.ppb()) * 1e-9));
        }
        d->aligner.pull(refRing_, ref, kFrame10, step, ok, unc, lag, &under, &disc);
        const double applied = ok ? (step * (1.0 + d->aligner.servoPpm() * 1e-6) - 1.0) * 1e9 : 0.0;
        m.aecStepPpb.store(int64_t(applied), std::memory_order_relaxed);
        m.aecServoPpb.store(int64_t(d->aligner.servoPpm() * 1000.0), std::memory_order_relaxed);
        m.aecDriftActive.store(ok, std::memory_order_relaxed);
        m.refFillAvg.store(int64_t(d->aligner.fillAvg()), std::memory_order_relaxed);
        m.refStretch.store(d->aligner.stretchedFrames(), std::memory_order_relaxed);
        m.refLag.store(int64_t(d->aligner.lag()), std::memory_order_relaxed);
        m.refRaised.store(d->aligner.raisedSamples(), std::memory_order_relaxed);
        m.refRaiseEv.store(d->aligner.raiseEvents(), std::memory_order_relaxed);
        m.refDropEv.store(d->aligner.dropEvents(), std::memory_order_relaxed);
    } else {
        clockdrift::pullLegacy(refRing_, ref, kFrame10, &under, &disc);
        m.aecDriftActive.store(false, std::memory_order_relaxed);
    }
    if (d->tapOn.load(std::memory_order_acquire)) {
        // ring index of out[0]: from the aligner with compensation on; the first sample read on the old path
        const double pos0 = comp ? d->aligner.outPos0() : double(refRing_.readIndex()) - double(kFrame10 - int(under));
        const double step = comp ? d->aligner.lastStep() : 1.0;
        const double cap0 = double(m.dspConsumed - kFrame10);
        const double rec[3] = {cap0, pos0 + double(m.refPlayOffset.load(std::memory_order_relaxed)), step};
        if (d->tapFrames->freeSpace() >= 3) d->tapFrames->write(rec, 3);
        int im = 0;
        for (int i = 1; i < kFrame10; ++i)
            if (std::fabs(ref[i]) > std::fabs(ref[im])) im = i;
        if (std::fabs(ref[im]) > 0.1f && im > 0 && im < kFrame10 - 1) {
            const double a = ref[im - 1], b = ref[im], c = ref[im + 1];
            const double den = a - 2 * b + c;
            const double pk = cap0 + double(im) + (std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0);
            if (d->tapPeaks->freeSpace() >= 1) d->tapPeaks->write(&pk, 1);
        }
    }
    if (under) m.refUnderrun.add(under);
    if (disc) m.refDiscard.add(disc);
    spx_int16_t rec[kFrame10], play[kFrame10], out[kFrame10];
    for (int i = 0; i < kFrame10; ++i) {
        rec[i] = spx_int16_t(std::clamp(f[i] * 32767.0f, -32768.0f, 32767.0f));
        play[i] = spx_int16_t(std::clamp(ref[i] * 32767.0f, -32768.0f, 32767.0f));
    }
    speex_echo_cancellation(d->echo, rec, play, out);
    speex_preprocess_run(d->echoPp, out);
    constexpr float inv = 1.0f / 32768.0f;
    for (int i = 0; i < kFrame10; ++i) f[i] = float(out[i]) * inv;
#else
    (void)f;
#endif
}

void AudioEngine::processFrame10(float* f) {
    const Config& c = d->pc;
    // Stage times only when asked (benchmark): a single atomic read when off
    const bool st = d->m.stageTiming.load(std::memory_order_relaxed);
    uint64_t lapT = st ? audiometrics::nowNs() : 0;
    auto lap = [&](int stage) {
        if (!st) return;
        const uint64_t t = audiometrics::nowNs();
        d->m.stage[stage].record(t - lapT);
        lapT = t;
    };
    if (c.echoCancel) processEcho(f);
    lap(StageAec);
    if (c.inputGain != 1.0f)
        for (int i = 0; i < kFrame10; ++i) f[i] *= c.inputGain;
    // Order: vibration/hum (high pass) → transients (keyboard, click) → RNNoise → remote voice gate
    if (c.highPass) d->hp.process(f, kFrame10);
    lap(StageHighPass);
    d->ts.process(f, kFrame10);   // seviye 0 ise dokunmaz
    lap(StageTransient);
    if (c.noiseSuppression && NoiseSuppressor::available()) {
        d->ns.setStrength(c.noiseStrength);
        d->ns.process(f);
    }
    lap(StageNoise);

    // Level meter (before the gate, so thresholds can be set from the user's real voice): fast rise, slow fall
    const float db = dbFromRms(f, kFrame10);
    const float prev = levelDb_.load(std::memory_order_relaxed);
    levelDb_.store(db > prev ? db : std::max(db, prev - 1.5f), std::memory_order_relaxed);
    d->gate.process(f, kFrame10);
    lap(StageLevelGate);

    std::memcpy(frame20_.data() + frame20Fill_, f, sizeof(float) * kFrame10);
    frame20Fill_ += kFrame10;
    if (frame20Fill_ >= size_t(d->encFrame)) {
        frame20Fill_ = 0;
        processFrame20();
    }
}

void AudioEngine::processFrame20() {
    const Config& c = d->pc;
    const int n = d->encFrame;                  // 480 or 960 samples
    const int hangFrames = kVadHangoverMs * 48 / n;
    const size_t prerollFrames = size_t(kPrerollMs * 48 / n);
    const float db = dbFromRms(frame20_.data(), n);

    bool active = false;
    switch (c.mode) {
    case VoiceMode::VoiceActivity:
        if (db > c.vadThresholdDb) vadHangover_ = hangFrames;
        active = vadHangover_ > 0;
        if (vadHangover_ > 0 && db <= c.vadThresholdDb) --vadHangover_;
        break;
    case VoiceMode::PushToTalk: {
        const uint64_t now = platform::monotonicUs();
        const bool pressed = pttPressedUi_.load() || platform::isNativeKeyDown(c.pttNativeKey);
        if (pressed) pttReleaseAtUs_ = now + uint64_t(c.pttReleaseMs) * 1000;
        active = now < pttReleaseAtUs_;
        break;
    }
    case VoiceMode::Continuous:
        active = true;
        break;
    }

    // Microphone test: play the gated sound back to the user
    if (monitor_.load()) {
        if (monitorRing_.freeSpace() >= size_t(n)) {
            if (active) {
                monitorRing_.write(frame20_.data(), size_t(n));
            } else {
                static const std::vector<float> zeros(kFrame20, 0.0f);
                monitorRing_.write(zeros.data(), size_t(n));
            }
        }
    }

    PacketSender sender;
    {
        std::lock_guard lk(senderMutex_);
        sender = sender_;
    }
    const bool canTx = transmitEnabled_.load() && !muted_.load() && !deafened_.load() && sender && d->enc;
    const bool tx = canTx && active;
    localSpeaking_ = tx;

    const uint32_t ts = voiceTs_;
    voiceTs_ += uint32_t(n);
    if (!canTx) {
        wasTransmitting_ = false;
        d->prerollCount = 0;
        return;
    }

    // Encode even when not talking so encoder state stays continuous (≈1% CPU)
    uint8_t* pkt = d->txPkt.data();
    {
        // Adaptive FEC: measured loss + margin. Stay robust to single packet losses with 3% even without loss.
        const int net = netLossPct_.load(std::memory_order_relaxed);
        const Config& c = d->pc;   // cfg_ is written on the UI thread; the DSP reads only its own copy
        if (c.fec && net >= 0) {
            const int want = std::clamp(net * 3 / 2 + 3, 3, 40);
            if (std::abs(want - appliedLossPct_) >= 2) {
                opus_encoder_ctl(d->enc, OPUS_SET_PACKET_LOSS_PERC(want));
                appliedLossPct_ = want;
            }
        }
    }
    const bool st = d->m.stageTiming.load(std::memory_order_relaxed);
    const uint64_t te = st ? audiometrics::nowNs() : 0;
    const int bytes = opus_encode_float(d->enc, frame20_.data(), n, pkt + proto::kAudioHeaderSize, 1275);
    if (st) d->m.stage[StageEncode].record(audiometrics::nowNs() - te);
    if (bytes <= 0) return;
    const size_t len = proto::kAudioHeaderSize + size_t(bytes);
    proto::writeUdpHeader(pkt, proto::Udp::Voice, localUserId_.load());
    proto::putU32(pkt + proto::kUdpHeaderSize + 2, ts);
    pkt[proto::kUdpHeaderSize + 6] = uint8_t(proto::VoiceSpeaking | (n == kFrame10 ? proto::VoiceFrame10ms : 0));

    if (tx) {
        if (!wasTransmitting_) {
            for (size_t i = 0; i < d->prerollCount; ++i) {
                auto& p = d->preroll[(d->prerollHead + i) % Impl::kPrerollCap];
                proto::putU16(p.data.data() + proto::kUdpHeaderSize, voiceSeq_++);
                sender(p.data.data(), p.len);
                d->m.packetsSent.add(1);
                d->m.bytesSent.add(p.len);
            }
            d->prerollCount = 0;
        }
        proto::putU16(pkt + proto::kUdpHeaderSize, voiceSeq_++);
        sender(pkt, len);
        d->m.packetsSent.add(1);
        d->m.bytesSent.add(len);
        recordCaptureToSend();
    } else if (prerollFrames > 0) {
        // Preroll ring: keep the last prerollFrames packets (overwrite the oldest)
        const size_t cap = std::min(prerollFrames, Impl::kPrerollCap);
        if (d->prerollCount >= cap) {
            d->prerollHead = (d->prerollHead + 1) % Impl::kPrerollCap;
            --d->prerollCount;
        }
        auto& slot = d->preroll[(d->prerollHead + d->prerollCount) % Impl::kPrerollCap];
        std::memcpy(slot.data.data(), pkt, len);
        slot.len = len;
        ++d->prerollCount;
    }
    wasTransmitting_ = tx;
}

void AudioEngine::processLoopbackFrame(const float* stereo) {
    if (!loopbackActive_.load()) return;
    if (!d->streamEnc) {
        int e = 0;
        d->streamEnc = opus_encoder_create(kRate, 2, OPUS_APPLICATION_AUDIO, &e);
        if (!d->streamEnc) return;
        opus_encoder_ctl(d->streamEnc, OPUS_SET_BITRATE(128000));
        opus_encoder_ctl(d->streamEnc, OPUS_SET_COMPLEXITY(8));
        opus_encoder_ctl(d->streamEnc, OPUS_SET_INBAND_FEC(1));
        opus_encoder_ctl(d->streamEnc, OPUS_SET_PACKET_LOSS_PERC(5));
        opus_encoder_ctl(d->streamEnc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    }
    PacketSender sender;
    {
        std::lock_guard lk(senderMutex_);
        sender = sender_;
    }
    if (!sender) return;

    uint8_t pkt[proto::kAudioHeaderSize + 1500];
    const int n = opus_encode_float(d->streamEnc, stereo, kFrame20, pkt + proto::kAudioHeaderSize, 1500);
    const uint32_t ts = streamTs_;
    streamTs_ += kFrame20;
    if (n <= 0) return;
    proto::writeUdpHeader(pkt, proto::Udp::StreamAudio, localUserId_.load());
    proto::putU16(pkt + proto::kUdpHeaderSize, streamSeq_++);
    proto::putU32(pkt + proto::kUdpHeaderSize + 2, ts);
    pkt[proto::kUdpHeaderSize + 6] = 0;
    sender(pkt, proto::kAudioHeaderSize + size_t(n));
    d->m.packetsSent.add(1);
    d->m.bytesSent.add(proto::kAudioHeaderSize + size_t(n));
}

// DSP: in which capture callback did the last sample of the frame now being sent (dspConsumed)
// enter the ring? Time since that moment = capture→send.
void AudioEngine::recordCaptureToSend() {
    auto& m = d->m;
    const uint64_t idx = m.capIdx.load(std::memory_order_acquire);
    const uint64_t want = m.dspConsumed;
    uint64_t found = 0;
    bool ok = false;
    for (uint64_t j = idx; j > 0 && idx - j < m.kCapHist; --j) {
        const size_t slot = size_t((j - 1) % m.kCapHist);
        if (m.capEnd[slot].load(std::memory_order_acquire) < want) break;
        found = m.capTime[slot].load(std::memory_order_relaxed);
        ok = true;
    }
    if (ok) {
        const uint64_t now = audiometrics::nowNs();
        if (now > found) m.captureToSend.recordOver(now - found, 5'000'000);   // over: > 5 ms (A-11)
    }
}

bool AudioEngine::startStreamAudio(std::string* err) {
#ifdef _WIN32
    if (loopbackActive_) return true;
    if (!d->ctxOk) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Ses motoru çalışmıyor");
        return false;
    }
    auto tryInit = [&](bool excludeSelf) {
        ma_device_config dc = ma_device_config_init(ma_device_type_loopback);
        dc.capture.pDeviceID = nullptr; // sound of the default output device
        dc.capture.format = ma_format_f32;
        dc.capture.channels = 2;
        dc.sampleRate = kRate;
        dc.periodSizeInMilliseconds = 10;
        dc.dataCallback = loopbackCb;
        dc.pUserData = this;
        if (excludeSelf) {
            // Do not mix Telsiz's own output (voice chat) into the stream -> no echo
            dc.wasapi.loopbackProcessID = GetCurrentProcessId();
            dc.wasapi.loopbackProcessExclude = MA_TRUE;
        }
        return ma_device_init(&d->ctx, &dc, &d->loopback) == MA_SUCCESS;
    };
    if (!tryInit(true) && !tryInit(false)) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Sistem sesi yakalanamadı");
        return false;
    }
    // The old leftover is dropped on the DSP thread (single consumer); the ring is not touched here.
    loopbackReset_ = true;
    loopbackActive_ = true;
    if (ma_device_start(&d->loopback) != MA_SUCCESS) {
        loopbackActive_ = false;
        ma_device_uninit(&d->loopback);
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "Sistem sesi yakalama başlatılamadı");
        return false;
    }
    d->loopbackOk = true;
    return true;
#else
    if (err) *err = QT_TRANSLATE_NOOP("Engine", "Yayın sesi yalnızca Windows'ta desteklenir");
    return false;
#endif
}

void AudioEngine::stopStreamAudio() {
    loopbackActive_ = false;
    if (d->loopbackOk) {
        ma_device_uninit(&d->loopback);
        d->loopbackOk = false;
    }
}

// ------------------------------------------------------------------ receive
AudioEngine::Remote& AudioEngine::remoteFor(std::unordered_map<uint32_t, std::unique_ptr<Remote>>& map, uint32_t id) {
    auto it = map.find(id);
    if (it != map.end()) return *it->second;
    auto r = std::make_unique<Remote>();
    if (&map == &voices_) {
        auto v = userVolumes_.find(id);
        if (v != userVolumes_.end()) r->volume = v->second;
    } else {
        auto v = streamVolumes_.find(id);
        if (v != streamVolumes_.end()) r->volume = v->second;
    }
    auto& ref = *r;
    map.emplace(id, std::move(r));
    return ref;
}

void AudioEngine::onVoicePacket(uint32_t userId, const uint8_t* body, size_t len) {
    if (len < 8 || userId == localUserId_.load()) return;
    const uint16_t seq = proto::getU16(body);
    const uint32_t ts = proto::getU32(body + 2);
    const uint8_t flags = body[6];
    const uint64_t now = platform::monotonicUs();
    const uint64_t t0 = audiometrics::nowNs();
    uint64_t t1 = 0;
    {
        std::lock_guard lk(remoteMutex_);
        t1 = audiometrics::nowNs();
        if (!voices_.count(userId) && voices_.size() >= kMaxRemotes) return;
        Remote& r = remoteFor(voices_, userId);
        r.jb.push(seq, ts, body + 7, len - 7, now, (flags & proto::VoiceFrame10ms) ? kFrame10 : kFrame20);
        if (flags & proto::VoiceSpeaking) r.lastVoiceUs = now;
    }
    d->m.netLockWait.record(t1 - t0);
    d->m.netLockHold.record(audiometrics::nowNs() - t1);
}

void AudioEngine::onStreamAudioPacket(uint32_t userId, const uint8_t* body, size_t len) {
    if (len < 8) return;
    const uint16_t seq = proto::getU16(body);
    const uint32_t ts = proto::getU32(body + 2);
    const uint64_t t0 = audiometrics::nowNs();
    uint64_t t1 = 0;
    {
        std::lock_guard lk(remoteMutex_);
        t1 = audiometrics::nowNs();
        if (!streams_.count(userId) && streams_.size() >= kMaxRemotes) return;
        Remote& r = remoteFor(streams_, userId);
        r.jb.push(seq, ts, body + 7, len - 7, platform::monotonicUs());
    }
    d->m.netLockWait.record(t1 - t0);
    d->m.netLockHold.record(audiometrics::nowNs() - t1);
}

namespace {
// measures how long the UI thread holds the lock (RAII): construct after taking the lock
struct HoldTimer {
    audiometrics::Histogram& h;
    uint64_t t0 = audiometrics::nowNs();
    ~HoldTimer() { h.record(audiometrics::nowNs() - t0); }
};
} // namespace

void AudioEngine::retire(const Remote& r) {   // under remoteMutex_
    auto& t = d->retired;
    t.lost += r.jb.lostCount();
    t.late += r.jb.lateCount();
    t.underrunPlc += r.jb.underrunPlcCount();
    t.fecOk += r.fecOk;
    t.plc += r.plc;
}

void AudioEngine::removeRemote(uint32_t userId) {
    std::lock_guard lk(remoteMutex_);
    HoldTimer ht{d->m.ctlLockHold};
    if (auto it = voices_.find(userId); it != voices_.end()) {
        retire(*it->second);
        voices_.erase(it);
    }
}

void AudioEngine::removeStreamAudio(uint32_t userId) {
    std::lock_guard lk(remoteMutex_);
    HoldTimer ht{d->m.ctlLockHold};
    if (auto it = streams_.find(userId); it != streams_.end()) {
        retire(*it->second);
        streams_.erase(it);
    }
}

void AudioEngine::clearRemotes() {
    std::lock_guard lk(remoteMutex_);
    HoldTimer ht{d->m.ctlLockHold};
    for (auto& [id, v] : voices_) retire(*v);
    for (auto& [id, v] : streams_) retire(*v);
    voices_.clear();
    streams_.clear();
}

void AudioEngine::setUserVolume(uint32_t userId, float v) {
    std::lock_guard lk(remoteMutex_);
    HoldTimer ht{d->m.ctlLockHold};
    userVolumes_[userId] = v;
    auto it = voices_.find(userId);
    if (it != voices_.end()) it->second->volume = v;
}

void AudioEngine::setStreamVolume(uint32_t userId, float v) {
    std::lock_guard lk(remoteMutex_);
    HoldTimer ht{d->m.ctlLockHold};
    streamVolumes_[userId] = v;
    auto it = streams_.find(userId);
    if (it != streams_.end()) it->second->volume = v;
}

std::vector<uint32_t> AudioEngine::speakingUsers() const {
    std::vector<uint32_t> out;
    const uint64_t now = platform::monotonicUs();
    std::lock_guard lk(remoteMutex_);
    HoldTimer ht{d->m.ctlLockHold};
    for (const auto& [id, r] : voices_)
        if (r->lastVoiceUs && now - r->lastVoiceUs < 300'000 && r->jb.playing()) out.push_back(id);
    return out;
}

AudioEngine::Stats AudioEngine::stats() const {
    Stats s;
    std::lock_guard lk(remoteMutex_);
    HoldTimer ht{d->m.ctlLockHold};
    int n = 0;
    for (const auto& [id, r] : voices_) {
        s.jitterTargetMs += r->jb.targetMs();
        ++n;
    }
    if (n) s.jitterTargetMs /= n;
    s.remoteCount = n;
    return s;
}

// ------------------------------------------------------------------- playback
void AudioEngine::mixRemote(Remote& r, float* out, uint32_t frames, float gain, uint64_t nowUs) {
    uint32_t written = 0;
    while (written < frames) {
        if (r.pcmPos >= r.pcmLen) {
            const auto res = r.jb.pop(r.pkt, r.fec);
            int n = 0;
            if (res == JitterBuffer::Result::Packet) {
                n = opus_decode_float(r.dec, r.pkt.data(), opus_int32(r.pkt.size()), r.pcm.data(), kMaxOpusFrame, 0);
                const uint64_t arr = r.jb.lastPopArrivalUs();
                if (nowUs > arr) d->m.jbDelay.record((nowUs - arr) * 1000);
                // Draining excess delay: the frame is DECODED so decoder state stays continuous,
                // and dropped unplayed if silent (below ≈-45 dBFS) or the request has waited ~3 s.
                if (n > 0 && r.jb.drainRequested()) {
                    double e = 0;
                    for (int i = 0; i < n * 2; ++i) e += double(r.pcm[size_t(i)]) * r.pcm[size_t(i)];
                    if (r.jb.drainOverdue() || e < 3.2e-5 * double(n * 2)) {
                        r.jb.drainDone();
                        d->m.jbDrained.add(1);
                        const int k = std::min(n, Remote::kXfade);
                        std::copy_n(r.pcm.data(), size_t(k) * 2, r.xfade.data());
                        std::fill(r.xfade.begin() + k * 2, r.xfade.end(), 0.0f);
                        r.xfadePending = true;
                        r.pcmLen = r.pcmPos = 0;
                        continue;
                    }
                }
            } else if (res == JitterBuffer::Result::Lost) {
                const int fs = r.jb.frameSamples();
                if (!r.fec.empty()) {
                    n = opus_decode_float(r.dec, r.fec.data(), opus_int32(r.fec.size()), r.pcm.data(), fs, 1);
                    if (n > 0) ++r.fecOk;
                } else {
                    n = opus_decode_float(r.dec, nullptr, 0, r.pcm.data(), fs, 0); // PLC
                    if (n > 0) ++r.plc;
                }
            } else {
                return; // empty: the rest is silent
            }
            if (n <= 0) return;
            if (r.xfadePending) {
                // Raised cosine crossfade (sum 1) from the continuation of the dropped frame to the new one
                r.xfadePending = false;
                const int k = std::min(n, Remote::kXfade);
                for (int i = 0; i < k; ++i) {
                    const float w = 0.5f - 0.5f * std::cos(3.14159265f * (float(i) + 0.5f) / float(Remote::kXfade));
                    for (int c = 0; c < 2; ++c) {
                        float& y = r.pcm[size_t(i) * 2 + size_t(c)];
                        y = w * y + (1.0f - w) * r.xfade[size_t(i) * 2 + size_t(c)];
                    }
                }
            }
            r.pcmLen = n;
            r.pcmPos = 0;
        }
        const uint32_t take = std::min<uint32_t>(frames - written, uint32_t(r.pcmLen - r.pcmPos));
        const float* src = r.pcm.data() + size_t(r.pcmPos) * 2;
        float* dst = out + size_t(written) * 2;
        for (uint32_t i = 0; i < take * 2; ++i) dst[i] += src[i] * gain;
        r.pcmPos += int(take);
        written += take;
    }
}

void AudioEngine::onPlayback(float* out, uint32_t frames) {
    if (d->stallCb.load(std::memory_order_relaxed)) { std::memset(out, 0, size_t(frames) * 2 * sizeof(float)); return; }   // test
    auto& m = d->m;
    const uint64_t tStart = audiometrics::nowNs();
    const uint64_t prevPlay = m.lastPlayNs.exchange(tStart, std::memory_order_relaxed);
    if (prevPlay && tStart > prevPlay) m.playbackInterval.record(tStart - prevPlay);
    const bool drift = d->driftTrack.load(std::memory_order_relaxed);
    if (drift) d->playEst.update(tStart, frames);
    const size_t samples = size_t(frames) * 2;
    std::memset(out, 0, samples * sizeof(float));
    const float vol = d->outVolume.load(std::memory_order_relaxed);

    if (!deafened_.load(std::memory_order_relaxed)) {
        const uint64_t nowUs = tStart / 1000;   // same clock: platform::monotonicUs == steady_clock
        const uint64_t tw = audiometrics::nowNs();
        std::lock_guard lk(remoteMutex_);
        const uint64_t th = audiometrics::nowNs();
        m.playLockWait.record(th - tw);
        for (auto& [id, r] : voices_) mixRemote(*r, out, frames, r->volume * vol, nowUs);
        for (auto& [id, r] : streams_) mixRemote(*r, out, frames, r->volume * vol, nowUs);
        m.playLockHold.record(audiometrics::nowNs() - th);
    }

    float* tmp = d->scratch.data();
    const size_t maxTmp = d->scratch.size();

    // mikrofon testi
    if (monitor_.load(std::memory_order_relaxed)) {
        if (monitorRing_.available() > size_t(kFrame20) * 4) monitorRing_.discard(monitorRing_.available() - kFrame20);
        const size_t got = monitorRing_.read(tmp, std::min<size_t>(frames, maxTmp));
        for (size_t i = 0; i < got; ++i) {
            out[i * 2] += tmp[i] * vol;
            out[i * 2 + 1] += tmp[i] * vol;
        }
    } else if (monitorRing_.available()) {
        monitorRing_.discard(monitorRing_.available());
    }

    // notification clip (picker preview or the chosen notification sound)
    {
        std::unique_lock lk(clipMutex_, std::try_to_lock);
        if (lk.owns_lock() && clipNew_) {
            auto old = std::move(clipCur_);
            clipCur_ = std::move(clipPending_);
            clipGain_ = clipPendingGain_;
            clipPos_ = 0;
            clipNew_ = false;
            // Do not free the old buffer on the real time thread; the main thread collects it.
            std::unique_lock tl(clipTrashMutex_, std::try_to_lock);
            if (tl.owns_lock() && clipTrashN_ < 4) clipTrash_[clipTrashN_++] = std::move(old);
            // if the lock cannot be taken or the array is full (very rare) the old buffer is freed here
        }
    }
    if (clipCur_ && clipPos_ < clipCur_->size()) {
        const float g = clipGain_ * std::min(vol, 1.0f);
        const size_t n = std::min(samples, clipCur_->size() - clipPos_);
        const float* src = clipCur_->data() + clipPos_;
        for (size_t i = 0; i < n; ++i) out[i] += src[i] * g;
        clipPos_ += n;
    }

    // bildirim sesleri
    if (cueRing_.available()) {
        const size_t got = cueRing_.read(tmp, std::min(samples, maxTmp));
        for (size_t i = 0; i < got; ++i) out[i] += tmp[i] * std::min(vol, 1.0f);
    }

    for (size_t i = 0; i < samples; ++i) out[i] = softClip(out[i]);

    // AEC reference: mono copy of what goes to the speaker (16.2: only while the DSP runs; ring drained on wake)
    if (aecActive_.load(std::memory_order_relaxed) && dspDemand_.load(std::memory_order_relaxed) != 0) {
        const size_t n = std::min<size_t>(frames, maxTmp);
        for (size_t i = 0; i < n; ++i) tmp[i] = 0.5f * (out[i * 2] + out[i * 2 + 1]);
        if (drift) m.lastRefBlockA.store(uint32_t(n), std::memory_order_relaxed);
        // sample at ring index h = playback index h + offset (before the write, visible with the release write)
        if (d->tapOn.load(std::memory_order_relaxed))
            m.refPlayOffset.store(int64_t(m.playWritten) - int64_t(refRing_.writeIndex()), std::memory_order_relaxed);
        refRing_.write(tmp, n);
        // AFTER the write (release): a DSP that sees this time sees the block too; consistency check in processEcho
        if (drift) m.refWriteNs.store(tStart, std::memory_order_release);
    }
    m.playWritten += frames;
    // budget: the time this callback plays (frames / 48 kHz)
    m.playback.recordOver(audiometrics::nowNs() - tStart, uint64_t(frames) * 1'000'000'000ull / kRate);
}

namespace {
struct JbTotalsLocal {
    uint64_t lost, late, underrunPlc, fecOk, plc;
    template <class R> void add(const R& r) {
        lost += r.jb.lostCount();
        late += r.jb.lateCount();
        underrunPlc += r.jb.underrunPlcCount();
        fecOk += r.fecOk;
        plc += r.plc;
    }
};
}  // namespace

AudioEngine::Metrics AudioEngine::metrics() const {
    const auto& m = d->m;
    Metrics r;
    r.capture = m.capture.summary();
    r.playback = m.playback.summary();
    r.loopback = m.loopback.summary();
    r.captureInterval = m.captureInterval.summary();
    r.playbackInterval = m.playbackInterval.summary();
    r.dspFrame = m.dspFrame.summary();
    r.captureToSend = m.captureToSend.summary();
    r.jbDelay = m.jbDelay.summary();
    r.playLockWait = m.playLockWait.summary();
    r.playLockHold = m.playLockHold.summary();
    r.netLockWait = m.netLockWait.summary();
    r.netLockHold = m.netLockHold.summary();
    r.ctlLockHold = m.ctlLockHold.summary();
    for (int i = 0; i < kStageCount; ++i) r.stage[i] = m.stage[i].summary();
    r.captureOverflow = m.captureOverflow.get();
    r.captureGated = m.captureGated.get();
    r.dspActivations = m.dspActivations.get();
    r.captureLatencyDrop = m.captureLatencyDrop.get();
    r.loopbackOverflow = m.loopbackOverflow.get();
    r.refUnderrun = m.refUnderrun.get();
    r.refDiscard = m.refDiscard.get();
    r.captureRingMax = m.captureRingMax.get();
    r.refRingMax = m.refRingMax.get();
    r.packetsSent = m.packetsSent.get();
    r.jbDrained = m.jbDrained.get();
    r.deviceLost = m.deviceLost.load(std::memory_order_relaxed);
    r.deviceRecovered = m.deviceRecovered.load(std::memory_order_relaxed);
    r.devicePreferredRestored = m.preferredRestored.load(std::memory_order_relaxed);
    r.inputFallback = d->fallbackIn.load();
    r.outputFallback = d->fallbackOut.load();
    r.bytesSent = m.bytesSent.get();
    r.captureRatePpm = double(d->capEst.ppb()) * 1e-3;
    r.playbackRatePpm = double(d->playEst.ppb()) * 1e-3;
    r.captureRateConverged = d->capEst.converged();
    r.playbackRateConverged = d->playEst.converged();
    r.rateEstimatorResets = d->capEst.resets() + d->playEst.resets();
    r.aecDriftActive = m.aecDriftActive.load(std::memory_order_relaxed);
    r.aecDriftPpm = double(m.aecStepPpb.load(std::memory_order_relaxed)) * 1e-3;
    r.aecServoPpm = double(m.aecServoPpb.load(std::memory_order_relaxed)) * 1e-3;
    r.refFillAvg = double(m.refFillAvg.load(std::memory_order_relaxed));
    r.refStretchFrames = m.refStretch.load(std::memory_order_relaxed);
    r.refLag = double(m.refLag.load(std::memory_order_relaxed));
    r.refRaisedSamples = m.refRaised.load(std::memory_order_relaxed);
    r.refRaiseEvents = m.refRaiseEv.load(std::memory_order_relaxed);
    r.refDropEvents = m.refDropEv.load(std::memory_order_relaxed);
    std::lock_guard lk(remoteMutex_);
    for (const auto& [id, v] : voices_) {
        r.jbLost += v->jb.lostCount();
        r.jbLate += v->jb.lateCount();
        r.jbCatchupDrop += v->jb.catchupDropCount();
        r.jbUnderrunPlc += v->jb.underrunPlcCount();
        r.jbBufferedFrames += v->jb.bufferedFrames();
    }
    r.remotes = int(voices_.size());
    // Session total (monotonic): removed + voices + stream sound. Only addition under the lock.
    JbTotalsLocal tot{d->retired.lost, d->retired.late, d->retired.underrunPlc, d->retired.fecOk, d->retired.plc};
    for (const auto& [id, v] : voices_) tot.add(*v);
    for (const auto& [id, v] : streams_) tot.add(*v);
    r.jbLostAll = tot.lost;
    r.jbLateAll = tot.late;
    r.jbUnderrunPlcAll = tot.underrunPlc;
    r.jbFecRecoveredAll = tot.fecOk;
    r.jbPlcAll = tot.plc;
    return r;
}

AudioEngine::PerfHists AudioEngine::perfHistograms() const {
    const auto& m = d->m;
    return {&m.capture, &m.playback, &m.captureInterval, &m.playbackInterval, &m.dspFrame, &m.jbDelay};
}

AudioEngine::PerfCounters AudioEngine::perfCounters() const {
    const auto& m = d->m;
    PerfCounters r;
    r.playOver = m.playback.overCount();
    r.captureOverflow = m.captureOverflow.get();
    r.refUnderrun = m.refUnderrun.get();
    r.bytesSent = m.bytesSent.get();
    r.packetsSent = m.packetsSent.get();
    r.deviceLost = m.deviceLost.load(std::memory_order_relaxed);
    r.deviceRecovered = m.deviceRecovered.load(std::memory_order_relaxed);
    r.inputFallback = d->fallbackIn.load();
    r.outputFallback = d->fallbackOut.load();
    std::lock_guard lk(remoteMutex_);
    JbTotalsLocal tot{d->retired.lost, d->retired.late, d->retired.underrunPlc, d->retired.fecOk, d->retired.plc};
    int buffered = 0;
    for (const auto& [id, v] : voices_) {
        tot.add(*v);
        buffered += v->jb.bufferedFrames();
    }
    for (const auto& [id, v] : streams_) tot.add(*v);
    r.jbLost = tot.lost;
    r.jbLate = tot.late;
    r.jbUnderrunPlc = tot.underrunPlc;
    r.jbFec = tot.fecOk;
    r.jbPlc = tot.plc;
    r.remotes = int(voices_.size());
    r.jbBufferedFrames = buffered;
    return r;
}

void AudioEngine::resetMetrics() {
    auto& m = d->m;
    m.lastCapNs.store(0, std::memory_order_relaxed);
    m.lastPlayNs.store(0, std::memory_order_relaxed);
    for (auto* h : {&m.capture, &m.captureInterval, &m.playbackInterval, &m.playback, &m.loopback, &m.dspFrame, &m.captureToSend, &m.jbDelay,
                    &m.playLockWait, &m.playLockHold, &m.netLockWait, &m.netLockHold, &m.ctlLockHold})
        h->reset();
    for (auto& h : m.stage) h.reset();
    for (auto* c : {&m.captureOverflow, &m.captureGated, &m.dspActivations, &m.jbDrained, &m.loopbackOverflow, &m.captureLatencyDrop, &m.refUnderrun,
                    &m.refDiscard, &m.captureRingMax, &m.refRingMax, &m.packetsSent, &m.bytesSent})
        c->reset();
}

void AudioEngine::setStageTiming(bool on) { d->m.stageTiming.store(on, std::memory_order_relaxed); }

void AudioEngine::playCue(Cue c) { playCue(c, cueTheme_.load(), cueGain_.load()); }

void AudioEngine::playClip(std::shared_ptr<const std::vector<float>> pcm, float gain) {
    std::lock_guard lk(clipMutex_);
    {
        // Free on the main thread the old buffers released by the audio thread
        std::lock_guard tl(clipTrashMutex_);
        for (int i = 0; i < clipTrashN_; ++i) clipTrash_[i].reset();
        clipTrashN_ = 0;
    }
    clipPending_ = std::move(pcm);
    clipPendingGain_ = std::clamp(gain, 0.0f, 1.5f);
    clipNew_ = true;
}

void AudioEngine::playCue(Cue c, int theme, float gain) {
    if (gain <= 0.001f) return;
    const auto buf = sound::synthesize(sound::Event(int(c)), sound::Theme(std::clamp(theme, 0, sound::kThemeCount - 1)),
                                       std::clamp(gain, 0.0f, 1.0f));
    std::lock_guard lk(cueMutex_);
    cueRing_.write(buf.data(), buf.size());
}
