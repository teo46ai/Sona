#pragma once
// =============================================================================
//  StreamSender - screen streaming pipeline
//
//   [capture thread] capture → (GPU NV12 | swscale multithreaded) → AVFrame pool
//          │  "latest frame" mailbox (if the encoder falls behind the old frame is dropped,
//          ▼   delay never accumulates)
//   [encoder thread] H.264 (NVENC → AMF → QSV → MediaFoundation → x264 → OpenH264)
//          │  low latency: no B frames, CBR, VBV ≈ 3 frames, IDR on demand
//          ▼
//   packetizer: ≤1200 B UDP chunks + adaptive XOR FEC (K data : 1 parity)
//          │
//          ▼
//   [pacer thread] token bucket (≈2.5× target bitrate): keyframe bursts do not overflow router
//                 buffers, the encoder thread never waits
//
//   Adaptation: persistent frame loss, raw packet loss and queue delay (one way delay
//   increase) arrive from viewers. Delay increase shows congestion BEFORE loss -> bitrate is lowered early.
// =============================================================================

#include <atomic>
#include <chrono>
#include <unordered_map>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ScreenCapture.h"
#include "Protocol.h"
#include "VideoMetrics.h"
#include "QualityController.h"

struct AVFrame;

class StreamSender {
public:
    struct Config {
        CaptureSource source;
        int targetHeight = 1080;   // 0 = native resolution
        int fps = 60;
        int bitrateKbps = 8000;
        std::string encoder = "auto"; // auto|nvenc|amf|qsv|mf|x264|openh264
        bool drawCursor = true;
        // Experimental GPU path (Windows + NVENC + D3D11 VideoProcessor capture only): the captured NV12 texture is given to the
        // encoder without reading it to the CPU. If it cannot be set up it silently falls to the CPU path (Stats::gpuPath = false).
        bool gpuEncode = false;
    };

    struct Stats {
        int width = 0, height = 0;
        double fps = 0;
        double kbps = 0;
        double encodeMs = 0;
        std::string encoder;
        std::string capture;
        bool gpuPath = false;   // the encoder is fed with a GPU frame
    };

    using PacketSink = std::function<void(const uint8_t*, size_t)>;
    using ErrorSink = std::function<void(const std::string&)>;

    StreamSender();
    ~StreamSender();

    bool start(const Config& cfg, uint32_t userId, PacketSink sink, ErrorSink onError, std::string* err);
    void stop();
    bool running() const { return running_.load(); }

    void requestKeyframe() { keyRequested_ = true; mailCv_.notify_one(); }
    void setBitrate(int kbps) { pendingBitrate_ = kbps; }

    // ---- adaptive quality (main thread)
    struct Quality { int kbps = 0; int fps = 0; bool degraded = false; int worstLossPermille = 0; int fecK = 0; int queueDelayMs = 0;
                     bool policyLimited = false; int ceilKbps = 0; int ceilFps = 0;
                     // diagnostics: chosen target, actual encoder output, limit reason (quality::Reason), mode
                     int userKbps = 0; int sentKbps = 0; int reason = 0; int mode = 0; bool insufficient = false;
                     int weakViewers = 0; int validViewers = 0; int feedbackAgeMs = -1; int pacerWaitMs = 0; };
    // 0 = Quality First (default), 1 = Constant Quality, 2 = Balanced (old algorithm). Callable before/after start().
    void setQualityMode(int mode) { qmode_ = mode; }
    void onViewerFeedback(uint32_t viewerId, int lossPermille, int rxKbps, int rawLossPermille = 0, int queueDelayMs = 0);
    // called about every 2 s; returns true if quality changed
    bool adaptTick();
    // TEMPORARY ceiling of the Adaptive Engine (0 = none). adaptTick stays the only writer of bitrate/FPS; the ceiling is only
    // an upper limit (does not exceed the user's target, persistent settings unchanged). GUI thread; start()/stop() clear it.
    void setPolicyCeiling(int kbps, int fps) { ceilKbps_ = kbps > 0 ? kbps : 0; ceilFps_ = fps > 0 ? fps : 0; }
    Quality quality() const;
    // ---- Self-Healing Engine (prepared by the GUI thread, used by the encoder thread)
    // With a token, on consecutive fatal encoder errors the encoder is reopened in place (same parameters/kind) ONCE.
    // Without a token the behaviour is as before (onError_ + the stream ends). start()/stop() reset it.
    void grantFatalReopen() { fatalTokens_ = 1; }
    // HC-1: when the mode leaves Active (Shadow/Off) the given token is withdrawn; Shadow's "record only" contract.
    void revokeFatalReopen() { fatalTokens_ = 0; }
    int fatalReopenTokens() const { return fatalTokens_.load(); }
    uint64_t fatalRecoveries() const { return fatalRecoveries_.load(std::memory_order_relaxed); }
    // Tests only: the next n send_frame calls count as fatal errors
    void injectEncodeErrorsForTesting(int n) { injectEncErr_ = n; }
    // User target (the Adaptive Engine does not exceed it): values of start()
    int userMaxKbps() const { return maxKbps_; }
    int userFps() const { return cfg_.fps; }

    Stats stats() const;
    int outputWidth() const { return outW_; }
    int outputHeight() const { return outH_; }

    // Low cost path counters (cumulative; read by Performance Monitor / benchmark)
    const videometrics::SenderMetrics& metrics() const { return metrics_; }

    // List of available encoders (for the settings screen)
    static std::vector<std::string> availableEncoders();

private:
    struct Impl;
    void captureLoop();
    void encodeLoop();
    void submit(AVFrame* f);
    void sendEncoded(const uint8_t* data, size_t size, bool key);
    void pacerLoop();
    void enqueue(const uint8_t* p, size_t n);

    std::unique_ptr<Impl> d;
    Config cfg_;
    uint32_t userId_ = 0;
    PacketSink sink_;
    ErrorSink onError_;

    std::atomic<bool> running_{false};
    bool mediaActive_ = false;   // platform::beginMediaActivity was called (start/stop thread)
    std::atomic<bool> keyRequested_{true};
    static constexpr uint64_t kMinKeyIntervalUs = 250'000;   // minimum time between forced IDRs
    uint64_t minKeyUs_ = kMinKeyIntervalUs;                  // changed by TELSIZ_MIN_IDR_MS for measurement (start)
    uint64_t lastKeyUs_ = 0;                                 // encoder thread
    std::atomic<int> pendingBitrate_{0};
    std::atomic<int> pendingFps_{0};
    std::atomic<int> fatalTokens_{0};
    std::atomic<uint64_t> fatalRecoveries_{0};
    std::atomic<int> injectEncErr_{0};
    std::atomic<int> fps_{60};             // current capture/encode rate
    int maxKbps_ = 8000;
    std::atomic<int> ceilKbps_{0}, ceilFps_{0};   // Adaptive Engine ceiling (0 = none)
    int targetKbps_ = 8000;
    std::chrono::steady_clock::time_point lastDecrease_{};
    struct Feedback { int loss = 0; int kbps = 0; int raw = 0; int qdelay = 0; std::chrono::steady_clock::time_point at; };
    std::unordered_map<uint32_t, Feedback> feedback_;
    mutable std::mutex fbMutex_;
    int lastWorst_ = 0, lastQueueDelay_ = 0;
    std::atomic<int> fecK_{0};            // 0 = FEC off
    std::atomic<int> qmode_{0};           // quality::Mode
    quality::Controller qc_;              // main thread only (adaptTick/quality)
    quality::Output qlast_;               // last decision (read under fbMutex_)
    int lastFeedbackAgeMs_ = -1, lastPacerWaitMs_ = 0, lastSentKbps_ = 0;
    std::atomic<uint64_t> paceWaitMaxUs_{0};   // the pacer thread writes, adaptTick reads and resets (the sender's own wait time)

    // pacer
    struct PacedPkt { uint16_t len = 0; uint64_t enqUs = 0; uint8_t data[proto::kMaxUdpPacket]; };
    // Preallocated bounded ring (was std::deque: block allocation + 2 copies per packet in MSVC, unbounded).
    // Producer: encoder thread (writes into an empty slot under paceMutex_); consumer: pacer, sends slots [head, head+n)
    // without a lock (they are still counted, so the producer cannot overwrite them).
    static constexpr size_t kPaceSlots = 4096;   // ≈5 MB; ≈0.3 s backlog at 125 Mbps pacing rate
    std::vector<PacedPkt> paceRing_;
    size_t paceHead_ = 0, paceCount_ = 0;
    std::mutex paceMutex_;
    std::condition_variable paceCv_;
    std::thread paceThread_;
    std::atomic<int> paceKbps_{20000};
    bool reopenEncoder(int kbps, int fps);
    int encKbps_ = 0, encFps_ = 0;
    std::thread captureThread_, encodeThread_;

    std::mutex mailMutex_;
    std::condition_variable mailCv_;
    AVFrame* mail_ = nullptr;

    int outW_ = 0, outH_ = 0;
    uint32_t frameId_ = 0;
    std::vector<uint8_t> pktBuf_;

    mutable std::mutex statsMutex_;
    Stats stats_;
    videometrics::SenderMetrics metrics_;
};
