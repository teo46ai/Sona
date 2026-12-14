#pragma once
// =============================================================================
//  AudioEngine - low latency audio engine
//
//  Microphone (miniaudio, 10 ms period) ──► SPSC ring ──► processing thread:
//      gain → RNNoise → level/VAD → 20 ms Opus (FEC) → UDP
//
//  UDP receive ──► adaptive jitter buffer per user
//  Speaker callback: jitter buffer → Opus decode (FEC/PLC) → mix → limiter
//
//  Stream sound (Windows): WASAPI loopback, EXCLUDING Telsiz's own sound,
//  as stereo 128 kbps Opus "StreamAudio" packets.
// =============================================================================

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <semaphore>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "AudioMetrics.h"
#include "RingBuffer.h"

namespace clockdrift { struct AlignerParams; }

class AudioEngine {
public:
    enum class VoiceMode : int { VoiceActivity = 0, PushToTalk = 1, Continuous = 2 };
    enum class Cue { Join, Leave, Mute, Unmute, Connect, Disconnect, StreamStart, Message, Mention };

    struct Config {
        std::string inputDevice;   // empty = system default
        std::string outputDevice;
        float inputGain = 1.0f;    // 0..2
        float outputVolume = 1.0f; // 0..2
        bool noiseSuppression = true;
        float noiseStrength = 1.0f; // 0..1
        VoiceMode mode = VoiceMode::VoiceActivity;
        float vadThresholdDb = -50.0f;
        int bitrateKbps = 64;
        bool fec = true;
        int expectedLossPct = 10;
        bool musicMode = false;     // Opus AUDIO application (for music/instruments)
        uint32_t pttNativeKey = 0;
        int pttReleaseMs = 200;
        bool echoCancel = true;     // cancel sound returning from speaker to microphone (AEC)
        bool lowLatency = false;    // 10 ms Opus frames (≈10-20 ms less latency)
        bool highPass = true;       // cut below 80 Hz: desk vibration, hum, rumble
        int transientLevel = 1;     // keyboard/click/knock suppression: 0 off, 1 medium, 2 strong
        bool distanceGate = false;  // remote voice filter (level gate)
        float distanceGateDb = -45.0f;
        // A-09 (EXPERIMENTAL, off by default): resample the AEC reference fractionally by the microphone/speaker
        // clock drift. Not a persistent setting (no QSettings); for benchmark/test A/B.
        // Off: the old exact reference path (pullLegacy). When on, with a short echo path (≤ ~10 ms)
        // the causality margin was measured to go negative and make ERLE worse than off (KNOWN_ISSUES A-09).
        bool aecDriftComp = false;
    };

    using PacketSender = std::function<void(const uint8_t*, size_t)>;

    AudioEngine();
    ~AudioEngine();

    static std::vector<std::string> inputDevices();
    static std::vector<std::string> outputDevices();
    static bool loopbackSupported();
    static bool noiseSuppressionAvailable();
    static bool echoCancelAvailable();

    bool start(const Config& cfg, std::string* err = nullptr);
    // Starts only the DSP thread without opening devices (test/benchmark): the caller drives the callbacks
    // (onCapture/onPlayback). The same path as production code runs.
    bool startHeadless(const Config& cfg);
    void stop();
    bool running() const { return running_.load(); }

    // Reopens devices if the device changed, applies the other settings at once
    void applyConfig(const Config& cfg);
    // Device loss recovery (UI thread, periodic): reopens devices if the microphone/speaker was removed or
    // the driver invalidated the stream (return from sleep etc.). Without the chosen output it falls
    // back to the system default; without the MICROPHONE chosen by name capture stays off (no sound is sent
    // unannounced from another microphone). Tries at most every 2 s. true if reopened.
    // A-12: a missing chosen device is looked for at most every 3 s; opened when plugged back. The user's
    // choice (Config) is never changed; muting (setMuted) is an engine flag independent of the device,
    // kept across reopen.
    bool recoverDevices();
    // The microphone chosen by name was not found, capture is off (for the UI notice; UI thread)
    bool selectedInputMissing() const;
    // Self-Healing Engine input (UI thread; lock free). Ages: ms since the last callback (or device open);
    // -1 if the device is closed. Silence/mute/PTT do not stop callbacks: only a real stream stall ages.
    struct DeviceHealth {
        bool up = false, usable = true, lost = false, capOpen = false, playOpen = false, fallbackIn = false;
        int64_t capAgeMs = -1, playAgeMs = -1;
    };
    DeviceHealth deviceHealth() const;
    // If a device that should be open stayed closed it triggers the existing A-08 path (recoverDevices); selects no
    // other device, changes no mute/PTT/setting.
    void requestDeviceRecovery();
    // Tests only: callbacks skip the work (stop without notice) / the next n device opens count as failed
    void stallCallbacksForTesting(bool on);
    void failOpensForTesting(int n);
    // Test: miniaudio "null" backend (device path without a real sound card). Before start().
    static void useNullBackendForTesting(bool on);
    static void hideNamedDevicesForTesting(bool on);   // test: the device chosen by name is "not plugged in"
    static void useProAudioForTesting(bool on);
    // Measurement only: device rate estimate from callback timestamps even with aecDriftComp off
    // (Metrics::captureRatePpm/playbackRatePpm; to see the physical clock difference). Effective at the next start/applyConfig.
    static void trackRatesForTesting(bool on);
    // Tests only (A-09 causality measurement). When on, for each frame the DSP writes a {capture sample index,
    // playback stream index (fractional) of the out[0] sample of the reference given to Speex, step} record and
    // the capture index of the impulse peaks in the reference. Reader: a single test thread.
    void setEchoTapForTesting(bool on);
    size_t readEchoTapFrames(double* out, size_t maxRecords);   // record = 3 doubles
    size_t readEchoTapPeaks(double* out, size_t max);
    // Tests only: the DSP thread sleeps 'ms' on every 'every'th wakeup (late wakeup / double frame
    // processing). Does not touch the callbacks. every = 0 off.
    void setDspStallForTesting(int every, int ms);
    // Tests only: delay parameters of the AEC reference aligner (A-09 candidate screening). Before start().
    void setAlignerParamsForTesting(const clockdrift::AlignerParams& p);        // measurement (A-10): WASAPI MMCSS "Pro Audio"; off by default
    Config config() const;

    void setSender(PacketSender s, uint32_t localUserId);
    void setTransmitEnabled(bool on) { transmitEnabled_ = on; setDspDemand(DemandVoice, on); } // true while in a voice channel
    void setMuted(bool m) { muted_ = m; }
    void setDeafened(bool d) { deafened_ = d; }
    void setPttPressed(bool p) { pttPressedUi_ = p; }
    // Measured network loss (%): the Opus loss estimate is set from it (FEC efficiency depends on it directly)
    void setNetworkLoss(int pct) { netLossPct_ = pct; }
    void setMonitor(bool on) { monitor_ = on; setDspDemand(DemandMicTest, on); }   // microphone test: hear your own voice
    // 16.2: capture DSP (AEC/RNNoise/gate/encoding) runs only while a consumer wants it. Consumers:
    // voice channel (setTransmitEnabled), microphone test (setMonitor), level meter in settings (this).
    // Without demand devices stay OPEN (callbacks and health timestamps continue), the DSP thread blocks without
    // a timeout, capture/AEC reference rings are not written; the level is -100 dB.
    void setLevelMeterDemand(bool on) { setDspDemand(DemandLevelMeter, on); }
    bool dspActive() const { return dspDemand_.load(std::memory_order_relaxed) != 0; }

    float inputLevelDb() const { return levelDb_.load(); }
    bool localSpeaking() const { return localSpeaking_.load(); }

    // Called from the network thread
    void onVoicePacket(uint32_t userId, const uint8_t* body, size_t len);
    void onStreamAudioPacket(uint32_t userId, const uint8_t* body, size_t len);

    void removeRemote(uint32_t userId);
    void removeStreamAudio(uint32_t userId);
    void clearRemotes();
    void setUserVolume(uint32_t userId, float v);
    void setStreamVolume(uint32_t userId, float v);
    std::vector<uint32_t> speakingUsers() const;

    // Stream sound (system sound) capture
    bool startStreamAudio(std::string* err = nullptr);
    void stopStreamAudio();
    bool streamAudioActive() const { return loopbackActive_.load(); }

    void playCue(Cue c);
    void playCue(Cue c, int theme, float gain);   // for preview
    void setCueTheme(int t, float gain) { cueTheme_ = t; cueGain_ = gain; }
    // Play a ready sound clip (48 kHz stereo). Cuts the playing clip: browsing fast in the picker does not stack sounds.
    void playClip(std::shared_ptr<const std::vector<float>> pcm, float gain);

    struct Stats {
        int jitterTargetMs = 0;
        double lossPct = 0;
        int remoteCount = 0;
    };
    Stats stats() const;   // NOTE: lossPct is never assigned (always 0) — do not use; use metrics() to measure

    // Performance Monitor: read-only state getters (atomic, lock free)
    bool echoCancelActive() const { return aecActive_.load(std::memory_order_relaxed); }
    bool micMuted() const { return muted_.load(std::memory_order_relaxed); }
    bool deafened() const { return deafened_.load(std::memory_order_relaxed); }
    bool transmitEnabled() const { return transmitEnabled_.load(std::memory_order_relaxed); }

    // For measurement (Performance Monitor / Adaptive Engine and benchmarks).
    // Collection is real time safe: relaxed atomics, no lock/allocation (AudioMetrics.h).
    // Times are nanoseconds. metrics() is called from the UI/test thread (remoteMutex_ held briefly).
    enum Stage { StageAec, StageHighPass, StageTransient, StageNoise, StageLevelGate, StageEncode, kStageCount };
    struct Metrics {
        using Sum = audiometrics::Histogram::Summary;
        Sum capture;        // capture callback duration
        Sum playback;       // playback callback duration (over: period budget exceeded)
        Sum loopback;       // system sound callback
        Sum captureInterval, playbackInterval;   // time between consecutive callbacks (OS scheduling jitter)
        Sum dspFrame;       // 10 ms DSP processing (encoding included; over: more than 10 ms)
        Sum captureToSend;  // last sample of the frame entered the ring → packet sent (over: > 5 ms)
        Sum jbDelay;        // packet arrival → decoded and mixed (receive→playback, device buffer excluded)
        Sum playLockWait, playLockHold;   // onPlayback: remoteMutex_ bekleme/tutma
        Sum netLockWait, netLockHold;     // network thread (onVoicePacket/onStreamAudioPacket)
        Sum ctlLockHold;                  // UI thread (remove/clear/volume/speaking/stats)
        Sum stage[kStageCount];           // only while setStageTiming(true)
        uint64_t captureOverflow = 0;     // ring full: samples dropped
        uint64_t captureGated = 0;        // 16.2: capture samples not written to the ring without DSP demand
        uint64_t dspActivations = 0;      // 16.2: DSP sleep→running transitions
        uint64_t captureLatencyDrop = 0;  // 120 ms latency guard: samples dropped
        uint64_t loopbackOverflow = 0;
        uint64_t refUnderrun = 0;         // AEC reference missing: samples filled with zero
        uint64_t refDiscard = 0;          // AEC reference surplus: samples dropped
        uint64_t captureRingMax = 0, refRingMax = 0;     // highest fill observed (samples)
        uint64_t packetsSent = 0, bytesSent = 0;         // voice packets (header included, UDP/IP excluded)
        uint64_t jbLost = 0, jbLate = 0, jbCatchupDrop = 0, jbUnderrunPlc = 0; // total of the current remote voices
        uint64_t jbDrained = 0;           // frames dropped unplayed while draining excess delay (total)
        int jbBufferedFrames = 0;         // current buffer total of remote voices
        // Session total (MONOTONIC; includes removed remote voices and stream sound). Performance Monitor uses these.
        uint64_t jbLostAll = 0, jbLateAll = 0, jbUnderrunPlcAll = 0;
        uint64_t jbFecRecoveredAll = 0;   // lost frame recovered with the FEC data of the next packet
        uint64_t jbPlcAll = 0;            // lost frame concealed with PLC (there was no FEC data)
        int remotes = 0;
        uint64_t deviceLost = 0, deviceRecovered = 0;   // device loss / successful reopen
        uint64_t devicePreferredRestored = 0;            // A-12: the chosen device came back, switched to it
        // inputFallback: chosen microphone missing -> capture OFF (no sound sent; no fallback to default)
        // outputFallback: chosen output missing -> default output in use
        bool inputFallback = false, outputFallback = false;
        // A-09 clock drift compensation (ClockDrift.h)
        double captureRatePpm = 0, playbackRatePpm = 0;   // device rate estimate (relative to nominal 48 kHz)
        bool captureRateConverged = false, playbackRateConverged = false;
        uint64_t rateEstimatorResets = 0;                 // reset on gap/outlier/invalid rate
        bool aecDriftActive = false;      // reference resampled by the estimated ratio
        double aecDriftPpm = 0;           // applied step - 1 (servo included), ppm
        double aecServoPpm = 0;           // fill servo contribution
        double refFillAvg = 0;            // AEC reference ring fill (~30 s average, samples)
        uint64_t refStretchFrames = 0;    // frames consumed flexibly on a missing reference (instead of zero fill)
        double refLag = 0;                // phase independent reference delay (samples; low percentile of ~1-2 s)
        uint64_t refRaisedSamples = 0;    // total delay increase to avoid starvation (samples)
        uint64_t refRaiseEvents = 0, refDropEvents = 0;   // delay jumps (increase / one-off reduction)
    };
    Metrics metrics() const;
    // Performance Monitor: metrics() computes 25 percentiles; light path for observation.
    // Histograms are read lock free (writer on its own thread); references are valid for the engine's life.
    struct PerfHists {
        const audiometrics::Histogram *capture, *playback, *captureInterval, *playbackInterval, *dspFrame, *jbDelay;
    };
    PerfHists perfHistograms() const;
    struct PerfCounters {
        uint64_t playOver = 0, captureOverflow = 0, refUnderrun = 0;
        uint64_t jbLost = 0, jbLate = 0, jbUnderrunPlc = 0, jbFec = 0, jbPlc = 0;   // session total (monotonic)
        uint64_t bytesSent = 0, packetsSent = 0, deviceLost = 0, deviceRecovered = 0;
        int remotes = 0, jbBufferedFrames = 0;
        bool inputFallback = false, outputFallback = false;
    };
    PerfCounters perfCounters() const;   // remoteMutex_ held briefly: only addition under the lock
    void resetMetrics();                  // test/benchmark only: while callbacks are idle
    void setStageTiming(bool on);         // DSP stage times (cost when off: 1 atomic read)

    // miniaudio callbacks (internal)
    void onDeviceStopped();   // the device stopped without our request (notification callback)
    void onCapture(const float* in, uint32_t frames);
    void onPlayback(float* out, uint32_t frames);
    void onLoopback(const float* in, uint32_t frames);

private:
    struct Impl;
    struct Remote;

    void retire(const Remote& r);   // under remoteMutex_: add the jitter buffer counters to the session total
    bool openDevices(std::string* err);
    void resetDriftEstimators();
    void closeDevices();
    bool devicesUsable() const;
    void processLoop();
    void processFrame10(float* frame);
    void processFrame20();
    void processEcho(float* frame10);
    void processLoopbackFrame(const float* stereo);
    void rebuildEncoder();
    void mixRemote(Remote& r, float* out, uint32_t frames, float gain, uint64_t nowUs);
    void recordCaptureToSend();
    Remote& remoteFor(std::unordered_map<uint32_t, std::unique_ptr<Remote>>& map, uint32_t id);

    std::unique_ptr<Impl> d;

    mutable std::mutex cfgMutex_;
    Config cfg_;
    std::atomic<bool> cfgDirty_{true};
    std::atomic<int> netLossPct_{-1};
    std::atomic<int> cueTheme_{0};
    std::atomic<float> cueGain_{0.7f};
    int appliedLossPct_ = -2;

    std::atomic<bool> running_{false};
    std::atomic<bool> transmitEnabled_{false};
    std::atomic<bool> muted_{false};
    std::atomic<bool> deafened_{false};
    std::atomic<bool> pttPressedUi_{false};
    std::atomic<bool> monitor_{false};
    enum : uint32_t { DemandVoice = 1u, DemandMicTest = 2u, DemandLevelMeter = 4u };
    std::atomic<uint32_t> dspDemand_{0};   // 16.2: bit mask of DSP consumers (single lifecycle state)
    // 16.2: on the gate→open transition the capture callback marks the captureRing_ write index; the DSP drops data
    // before that index (stale, from the previous demand period). capGated_ is written only in the capture callback.
    std::atomic<size_t> capActiveStart_{0};
    std::atomic<bool> capGated_{true};
    void setDspDemand(uint32_t bit, bool on);
    std::atomic<bool> localSpeaking_{false};
    std::atomic<float> levelDb_{-100.0f};
    std::atomic<bool> loopbackActive_{false};
    std::atomic<bool> loopbackReset_{false};   // UI request flag; only the DSP clears the ring
    std::atomic<bool> devicesClosing_{false};  // the "stopped" notice of our own close must not count as loss
    std::atomic<bool> deviceLost_{false};
    uint64_t nextRecoverUs_ = 0;               // UI thread
    uint64_t openedNs_ = 0;                    // UI thread: last opening of the devices (audiometrics::nowNs)
    uint64_t nextPreferredCheckUs_ = 0;        // UI thread (A-12)

    // send
    std::mutex senderMutex_;
    PacketSender sender_;
    std::atomic<uint32_t> localUserId_{0};

    // capture -> processing
    SpscRing<float> captureRing_{1 << 15};
    SpscRing<float> loopbackRing_{1 << 16};
    SpscRing<float> monitorRing_{1 << 15};
    SpscRing<float> cueRing_{1 << 18};
    // clip player: the main thread places the pending clip, the audio thread takes it without waiting (try_lock).
    // The old buffer is not freed on the audio thread: moved into a fixed size garbage array,
    // the main thread cleans it on the next playClip.
    std::mutex clipMutex_;
    std::shared_ptr<const std::vector<float>> clipPending_, clipCur_;
    std::mutex clipTrashMutex_;
    std::shared_ptr<const std::vector<float>> clipTrash_[4];
    int clipTrashN_ = 0;
    float clipPendingGain_ = 1.0f, clipGain_ = 1.0f;
    bool clipNew_ = false;
    size_t clipPos_ = 0;
    SpscRing<float> refRing_{1 << 14};      // AEC reference: mono copy of the sound going to the speaker
    std::atomic<bool> aecActive_{false};
    std::mutex cueMutex_; // so cueRing has a single producer
    std::thread procThread_;
    // A-11: DSP wakeup. It used to be condition_variable::notify_one without a lock: a notification arriving between
    // the DSP predicate check and going to sleep was lost and the frame was delayed by one period (~10 ms)
    // (bench_audio wakeup: 4 times in 60 s, max 10.2 ms). A semaphore token persists: no loss;
    // release() is lock free (no waiting in the real time callback).
    std::counting_semaphore<> procSem_{0};

    // processing thread state
    std::vector<float> frame20_;
    size_t frame20Fill_ = 0;
    uint16_t voiceSeq_ = 0;
    uint32_t voiceTs_ = 0;
    int vadHangover_ = 0;
    uint64_t pttReleaseAtUs_ = 0;
    bool wasTransmitting_ = false;
    uint16_t streamSeq_ = 0;
    uint32_t streamTs_ = 0;

    // uzak sesler
    mutable std::mutex remoteMutex_;
    std::unordered_map<uint32_t, std::unique_ptr<Remote>> voices_;
    std::unordered_map<uint32_t, std::unique_ptr<Remote>> streams_;
    std::unordered_map<uint32_t, float> userVolumes_;
    std::unordered_map<uint32_t, float> streamVolumes_;
};
