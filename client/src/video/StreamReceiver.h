#pragma once
// =============================================================================
//  StreamReceiver - receives one broadcaster's video
//    UDP chunks → frame assembly → FEC (XOR) recovery → NACK re-request from the server
//    → ordered delivery (short wait for a lost frame) → keyframe request as last resort
//    → decoder thread (D3D11VA / VAAPI / VideoToolbox, else software)
//    → QVideoFrame (NV12/YUV420P, color conversion on the GPU by Qt)
// =============================================================================

#include <QObject>
#include <QPointer>
#include <QVariantMap>
#include <QVideoFrame>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "VideoMetrics.h"

class QVideoSink;
struct AVFrame;

class StreamReceiver : public QObject {
    Q_OBJECT
public:
    explicit StreamReceiver(uint32_t userId, QObject* parent = nullptr);
    ~StreamReceiver() override;

    uint32_t userId() const { return userId_; }
    void setVideoSink(QVideoSink* sink);

    using NackSink = std::function<void(const uint8_t*, size_t)>;
    // Callback that sends NACK packets to the server (called on the network thread)
    void setNackSink(NackSink s, uint32_t selfId) { nackSink_ = std::move(s); selfId_ = selfId; }
    void setRttMs(int ms) { rttMs_ = ms > 0 ? ms : 0; }
    // Stop drawing frames while the window is dragged (decoding continues, the latest frame is kept)
    void setPresentationPaused(bool p);
    // Resource management (E1/E2): the stream is invisible (window minimized/in tray or stage hidden). Presentation pauses; decoding
    // CONTINUES (reference chain, IDR, server request, H5 counters unaffected). throttleTransfer: with hardware decoding the GPU->CPU
    // transfer happens at most every 250 ms, the last skipped frame is held and presented at once when visible (no old picture).
    void setHiddenPaused(bool hidden, bool throttleTransfer);

    // Called from the network thread
    void onPacket(const uint8_t* body, size_t len);
    // From the network thread every ~20 ms: NACK/timeout handled even without packets
    void tick();

    QVariantMap stats() const;
    // Feedback to the broadcaster: persistent frame loss in the last interval (per mille), receive rate,
    // raw packet loss (before recovery, per mille) and queue delay (ms, delay based congestion detection)
    void feedbackSample(int& lossPermille, int& rxKbps, int& rawLossPermille, int& queueDelayMs);
    bool hasFrame() const { return gotFirstFrame_.load(); }
    // Low cost path counters (cumulative; read by Performance Monitor / benchmark)
    const videometrics::ReceiverMetrics& metrics() const { return metrics_; }
    // Performance Monitor: read only counters (NOT DESTRUCTIVE; does not move the base like feedbackSample()).
    // Fields are separate relaxed reads: not fully synchronous with each other.
    struct Counters {
        uint64_t bytesRx = 0, framesDecoded = 0, framesLost = 0, keyRequests = 0;
        uint64_t fecRecovered = 0, nackSent = 0, rtxReceived = 0, fragsTotal = 0, fragsMissing = 0;
        int width = 0, height = 0, queueDelayMs = 0;
        int hwDecode = -1;    // -1 not opened yet, 0 software, 1 hardware
    };
    Counters counters() const;
    // Object identity (unique even if the address is reused): Self-Healing tells a new receiver from the old one
    uint64_t serial() const { return serial_; }
    // Tests only: drops packets going to the decoder and asks for IDR (fault: data arrives but no decoded frame)
    void stallDecodeForTesting(bool on) { stallDecode_.store(on, std::memory_order_relaxed); }
    std::string decoderName() const;   // copy under statMutex_; call only while the panel is open

signals:
    void keyframeNeeded(quint32 userId);
    void firstFrameReceived(quint32 userId);

private:
    struct Partial {
        uint16_t count = 0;
        uint16_t received = 0;
        uint16_t highestIdx = 0;
        bool key = false;
        bool retransmitted = false;
        uint16_t lastSize = 0;
        uint32_t ptsMs = 0;
        uint64_t firstUs = 0, lastPktUs = 0;
        std::vector<uint8_t> data;
        std::vector<uint8_t> have;
        // FEC
        uint8_t fecK = 0;
        std::map<uint16_t, std::vector<uint8_t>> parity;   // group -> [u16 length XOR][XOR bytes]
        // NACK
        int nackRounds = 0;
        uint64_t lastNackUs = 0;
        std::vector<uint8_t> nacked;                         // for raw loss counting (those requested for the first time)
        std::vector<uint8_t> recovered;                      // repaired with FEC (the count is corrected if the real packet arrives later)
    };
    struct MissingFrame { uint64_t noticedUs = 0, lastNackUs = 0; int rounds = 0; };
    struct Encoded {
        std::vector<uint8_t> data;
        bool key = false;
        uint32_t ptsMs = 0;       // broadcaster's send timestamp (ms)
        uint64_t enqUs = 0;       // entry into the queue (measurement)
    };

    void decodeLoop();
    void requestKeyframe();
    void storeData(Partial& p, uint16_t idx, const uint8_t* payload, size_t plen);
    void tryRecover(Partial& p, uint16_t group);
    void process(uint64_t now);
    void sendNacks(uint64_t now);
    void deliverFrame(uint32_t frameId, Partial& p, uint64_t now);
    void dropFrame(uint32_t frameId, Partial& p);
    uint64_t maxWaitUs() const;
    uint64_t nackIntervalUs() const;
    void deliver(AVFrame* f, uint32_t ptsMs, bool countDecoded = true);
    void flushToSink();

    const uint32_t userId_;

    // assembly (network thread)
    std::map<uint32_t, Partial> partials_;
    std::map<uint32_t, MissingFrame> missing_;     // frames with no packet at all
    NackSink nackSink_;
    uint32_t selfId_ = 0;
    std::atomic<int> rttMs_{60};
    uint64_t lastTickUs_ = 0;
    // queue delay estimate (increase of one way delay over its base value)
    int32_t delayBucketMin_[10];
    int delayBucketIdx_ = -1;
    uint64_t delayBucketStartUs_ = 0;
    double queueDelayMs_ = 0;
    uint32_t lastDelivered_ = 0;
    bool haveDelivered_ = false;
    bool waitingKey_ = true;
    std::atomic<bool> forceWaitKey_{false};
    static uint64_t nextSerial() { static std::atomic<uint64_t> n{0}; return ++n; }
    const uint64_t serial_ = nextSerial();
    std::atomic<bool> stallDecode_{false};   // tests only (Self-Healing fault injection)
    std::atomic<uint64_t> lastKeyReqUs_{0};

    // decode queue
    std::mutex qMutex_;
    std::condition_variable qCv_;
    std::deque<Encoded> queue_;
    size_t queueBytes_ = 0;           // under qMutex_
    std::thread decodeThread_;
    std::atomic<bool> running_{true};

    // sunum
    std::mutex frameMutex_;
    QVideoFrame latest_;
    uint32_t latestPtsMs_ = 0;
    bool deliverPending_ = false;
    bool presentPaused_ = false;
    uint8_t pauseBits_ = 0;           // under frameMutex_: 1 window moving, 2 stream invisible
    void setPauseBit(uint8_t bit, bool on);
    std::atomic<bool> xferThrottle_{false};   // E2: the GUI writes, the decode thread reads
    std::atomic<bool> heldRequest_{false};    // became visible: the decode thread presents the held frame
    QPointer<QVideoSink> sink_;
    std::atomic<bool> gotFirstFrame_{false};

    // istatistik
    std::atomic<int> width_{0}, height_{0};
    std::atomic<uint64_t> bytesRx_{0};
    std::atomic<int> framesDecoded_{0};
    std::atomic<int> framesLost_{0};
    std::atomic<int> keyRequests_{0};
    mutable std::mutex statMutex_;
    mutable uint64_t statLastUs_ = 0;
    mutable uint64_t statLastBytes_ = 0;
    mutable int statLastFrames_ = 0;
    mutable double fps_ = 0, kbps_ = 0;
    uint64_t fbLastUs_ = 0, fbLastBytes_ = 0;
    int fbLastLost_ = 0, fbLastDecoded_ = 0;
    // Loss EVENTS for feedback: one skip/timeout = 1 event (framesLost_ holds the number of skipped frames and also
    // counts the complete frames behind a single missing chunk; the ratio was inflated by that). Read by feedbackSample only.
    std::atomic<int> lossEvents_{0};
    int fbLastEvents_ = 0;
    std::atomic<int> recentLoss_{0};
    // raw loss / recovery statistics
    std::atomic<uint64_t> fragsTotal_{0}, fragsMissing_{0};
    std::atomic<int> fecRecovered_{0}, nackSent_{0}, rtxReceived_{0};
    std::atomic<int> queueDelayAtomic_{0};
    uint64_t fbLastFrags_ = 0, fbLastMissing_ = 0;
    std::string decoderName_;
    std::atomic<int> hwDecode_{-1};   // decodeLoop yazar
    videometrics::ReceiverMetrics metrics_;
};
