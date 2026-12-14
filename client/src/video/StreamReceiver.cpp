#include <QCoreApplication>
#include "StreamReceiver.h"

#include "Protocol.h"
#include "platform/Platform.h"

#include <QMetaObject>
#include <QVideoFrameFormat>
#include <QVideoSink>
#include <QtGlobal>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QAbstractVideoBuffer>
#define TELSIZ_AVFRAME_VIDEO_BUFFER 1
#endif

#include <algorithm>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

namespace {
constexpr uint64_t kKeyRequestIntervalUs = 300'000;
// Decoder queue limits. NACK recovery holds the head frame ~1 RTT; once complete, the frames waiting
// behind it (~20 at RTT 300 ms, 60 fps) are delivered at once. That burst is not "the decoder is
// behind": the old 6 frame count limit turned it into a queue flush + keyframe wait (V-05).
// The real criterion is age: if the head frame has waited longer than kMaxQueueAgeUs the decoder really cannot keep up.
// The count/byte limits are only memory protection (no 64 × 9.6 MB from malicious giant frames).
constexpr size_t kMaxQueue = 64;
constexpr size_t kMaxQueueBytes = 48u << 20;
constexpr uint64_t kMaxQueueAgeUs = 300'000;
// Most chunks in one frame: 8192 * 1176 B ≈ 9.6 MB. Plenty for 4K keyframes;
// prevents a broken/malicious count field in the header from inflating memory.
constexpr uint16_t kMaxFrameFragments = 8192;
constexpr size_t kMaxPartials = 90;

// Pool of buffers that hardware frames are transferred into system memory with. Before, every frame
// av_hwframe_transfer_data allocated a new buffer (1080p 3 MB, 4K 12 MB; large allocations are zeroed
// new pages each frame = page faults). Pool buffers return when the QVideoFrame is released
// (AVBufferPool is thread safe; the pool lives until the last buffer returns).
struct FramePool {
    AVBufferPool* pool = nullptr;
    int w = 0, h = 0;
    AVPixelFormat fmt = AV_PIX_FMT_NONE;
    int linesize[4] = {};
    size_t planeOff[4] = {};

    ~FramePool() { reset(); }
    void reset() {
        if (pool) av_buffer_pool_uninit(&pool);
        w = h = 0;
        fmt = AV_PIX_FMT_NONE;
    }
    // NV12 / YUV420P only (H.264 8 bit 4:2:0). nullptr on failure.
    AVFrame* get(AVPixelFormat f, int fw, int fh) {
        if (f != AV_PIX_FMT_NV12 && f != AV_PIX_FMT_YUV420P) return nullptr;
        if (!pool || f != fmt || fw != w || fh != h) {
            reset();
            if (av_image_fill_linesizes(linesize, f, fw) < 0) return nullptr;
            const int planes = f == AV_PIX_FMT_NV12 ? 2 : 3;
            size_t off = 0;
            for (int i = 0; i < planes; ++i) {
                linesize[i] = (linesize[i] + 63) & ~63;   // SIMD alignment
                planeOff[i] = off;
                off += size_t(linesize[i]) * size_t(i == 0 ? fh : (fh + 1) / 2);
            }
            pool = av_buffer_pool_init(off + 64, av_buffer_alloc);
            if (!pool) return nullptr;
            fmt = f;
            w = fw;
            h = fh;
        }
        AVFrame* out = av_frame_alloc();
        if (!out) return nullptr;
        out->buf[0] = av_buffer_pool_get(pool);
        if (!out->buf[0]) {
            av_frame_free(&out);
            return nullptr;
        }
        out->format = fmt;
        out->width = w;
        out->height = h;
        const int planes = fmt == AV_PIX_FMT_NV12 ? 2 : 3;
        for (int i = 0; i < planes; ++i) {
            out->data[i] = out->buf[0]->data + planeOff[i];
            out->linesize[i] = linesize[i];
        }
        return out;
    }
};

#ifdef TELSIZ_AVFRAME_VIDEO_BUFFER
// Wraps a reference counted AVFrame into a QVideoFrame without copy (Qt 6.8+ public QAbstractVideoBuffer).
// The frame is immutable: only read mapping is allowed (software decoder frames are reference frames).
class AvFrameVideoBuffer final : public QAbstractVideoBuffer {
public:
    AvFrameVideoBuffer(AVFrame* f, const QVideoFrameFormat& fmt) : f_(f), fmt_(fmt) {
        videometrics::live().presentFrames.fetch_add(1, std::memory_order_relaxed);
    }
    ~AvFrameVideoBuffer() override {
        av_frame_free(&f_);
        videometrics::live().presentFrames.fetch_sub(1, std::memory_order_relaxed);
    }
    MapData map(QVideoFrame::MapMode mode) override {
        MapData m;
        if (mode != QVideoFrame::MapMode::ReadOnly) return m;   // no writing
        m.planeCount = f_->format == AV_PIX_FMT_NV12 ? 2 : 3;
        for (int i = 0; i < m.planeCount; ++i) {
            const int rows = i == 0 ? f_->height : (f_->height + 1) / 2;
            m.bytesPerLine[i] = f_->linesize[i];
            m.data[i] = f_->data[i];
            m.dataSize[i] = f_->linesize[i] * rows;
        }
        return m;
    }
    QVideoFrameFormat format() const override { return fmt_; }

private:
    AVFrame* f_;
    QVideoFrameFormat fmt_;
};
#endif

enum AVPixelFormat getHwFormat(AVCodecContext* ctx, const enum AVPixelFormat* fmts) {
    const auto wanted = static_cast<AVPixelFormat>(reinterpret_cast<intptr_t>(ctx->opaque));
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == wanted) return *p;
    return avcodec_default_get_format(ctx, fmts); // software if the hardware does not support it
}

struct Decoder {
    AVCodecContext* ctx = nullptr;
    AVBufferRef* hwDevice = nullptr;
    AVPixelFormat hwFmt = AV_PIX_FMT_NONE;
    std::string name;
    bool counted = false;   // live().decoders

    ~Decoder() { close(); }

    void close() {
        if (ctx) {
            avcodec_free_context(&ctx);
            if (counted) videometrics::live().decoders.fetch_sub(1, std::memory_order_relaxed);
            counted = false;
        }
        if (hwDevice) av_buffer_unref(&hwDevice);
        hwFmt = AV_PIX_FMT_NONE;
    }

    bool open(bool tryHardware) {
        close();
        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
        if (!codec) return false;
        ctx = avcodec_alloc_context3(codec);
        if (!ctx) return false;

        if (tryHardware) {
            const AVHWDeviceType types[] = {
#if defined(_WIN32)
                AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_DXVA2,
#elif defined(__APPLE__)
                AV_HWDEVICE_TYPE_VIDEOTOOLBOX,
#else
                AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA,
#endif
            };
            for (AVHWDeviceType t : types) {
                AVPixelFormat pf = AV_PIX_FMT_NONE;
                for (int i = 0;; ++i) {
                    const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
                    if (!cfg) break;
                    if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == t) {
                        pf = cfg->pix_fmt;
                        break;
                    }
                }
                if (pf == AV_PIX_FMT_NONE) continue;
                // TELSIZ_D3D_DEBUG=1: D3D11 debug layer (live object report; slow)
                AVDictionary* hwOpts = nullptr;
                if (t == AV_HWDEVICE_TYPE_D3D11VA && qEnvironmentVariableIntValue("TELSIZ_D3D_DEBUG") == 1)
                    av_dict_set(&hwOpts, "debug", "1", 0);
                const int hr = av_hwdevice_ctx_create(&hwDevice, t, nullptr, hwOpts, 0);
                av_dict_free(&hwOpts);
                if (hr < 0) continue;
                hwFmt = pf;
                ctx->hw_device_ctx = av_buffer_ref(hwDevice);
                ctx->opaque = reinterpret_cast<void*>(intptr_t(pf));
                ctx->get_format = getHwFormat;
                name = std::string("h264 (") + av_hwdevice_get_type_name(t) + ")";
                break;
            }
        }
        if (hwFmt == AV_PIX_FMT_NONE) {
            name = QCoreApplication::translate("Engine", "h264 (yazılım)").toStdString();
            ctx->thread_count = 0;
            ctx->thread_type = FF_THREAD_SLICE; // FRAME threading gecikme ekler
        }
        ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        ctx->flags2 |= AV_CODEC_FLAG2_FAST;
        if (avcodec_open2(ctx, codec, nullptr) < 0) {
            close();
            return false;
        }
        videometrics::live().decoders.fetch_add(1, std::memory_order_relaxed);
        counted = true;
        return true;
    }
};
} // namespace

// -----------------------------------------------------------------------------
StreamReceiver::StreamReceiver(uint32_t userId, QObject* parent) : QObject(parent), userId_(userId) {
    videometrics::live().receivers.fetch_add(1, std::memory_order_relaxed);
    platform::beginMediaActivity();   // P-01: 1 ms timing while watching (lifetime = object)
    decodeThread_ = std::thread(&StreamReceiver::decodeLoop, this);
}

StreamReceiver::~StreamReceiver() {
    running_ = false;
    qCv_.notify_all();
    if (decodeThread_.joinable()) decodeThread_.join();
    videometrics::live().receivers.fetch_sub(1, std::memory_order_relaxed);
    platform::endMediaActivity();
}

void StreamReceiver::setVideoSink(QVideoSink* sink) {
    sink_ = sink;
    std::lock_guard lk(frameMutex_);
    if (sink && latest_.isValid()) sink->setVideoFrame(latest_);
}

void StreamReceiver::requestKeyframe() {
    const uint64_t now = platform::monotonicUs();
    uint64_t last = lastKeyReqUs_.load();
    if (now - last < kKeyRequestIntervalUs) return;
    if (!lastKeyReqUs_.compare_exchange_strong(last, now)) return;
    keyRequests_.fetch_add(1);
    QMetaObject::invokeMethod(this, [this] { emit keyframeNeeded(userId_); }, Qt::QueuedConnection);
}

// -----------------------------------------------------------------------------
// Loss recovery
//  1) FEC: the sender adds 1 XOR parity packet to K data packets -> a single loss in a group is repaired without waiting an RTT.
//  2) NACK: the remaining gaps are requested from the server (it caches the last ~2 s of packets). The extra delay
//     exists only on loss and is about 1 RTT.
//  3) Frames are delivered in order; a missing frame is waited for at most maxWait. When the time runs out (or a
//     complete keyframe lies after it) it is skipped and a keyframe is requested if needed.
// -----------------------------------------------------------------------------
uint64_t StreamReceiver::nackIntervalUs() const {
    const uint64_t rtt = uint64_t(std::max(10, rttMs_.load())) * 1000;
    // Round interval: the retransmission arrives ≈ 1 RTT + jitter later. A +10 ms margin only fired the 2nd round
    // before the answer of the 1st at high RTT (needless retransmission, the round budget runs out early).
    return std::max<uint64_t>(rtt + std::max<uint64_t>(10'000, rtt / 8), 20'000);
}

uint64_t StreamReceiver::maxWaitUs() const {
    const uint64_t rtt = uint64_t(std::max(10, rttMs_.load())) * 1000;
    // enough for 3 NACK rounds (each ≈ 1 RTT); only active on loss.
    // Upper limit 450 ms, but at high RTT at least 2 rounds must fit (round interval nackIntervalUs, see sendNacks):
    // otherwise at RTT>200 ms the frame drops after one round and a keyframe is requested (longer freeze).
    // Measurement (scripts/bench-recovery.py): permanent frame loss at RTT 300 ms / 5% loss was 20/300 before.
    // the answer of the 2nd round must fit: round interval same as nackIntervalUs (a separate computation wasted the 2nd round)
    const uint64_t twoRounds = 2 * nackIntervalUs() + 60'000;
    const uint64_t cap = std::min<uint64_t>(std::max<uint64_t>(450'000, twoRounds), 1'000'000);
    return std::clamp<uint64_t>(rtt * 3 + 50'000, 100'000, cap);
}

void StreamReceiver::setPresentationPaused(bool p) { setPauseBit(1, p); }

void StreamReceiver::setPauseBit(uint8_t bit, bool on) {
    bool flush = false;
    {
        std::lock_guard lk(frameMutex_);
        pauseBits_ = on ? uint8_t(pauseBits_ | bit) : uint8_t(pauseBits_ & ~bit);
        presentPaused_ = pauseBits_ != 0;
        flush = !presentPaused_ && latest_.isValid() && !deliverPending_;
        if (flush) deliverPending_ = true;
    }
    if (flush) QMetaObject::invokeMethod(this, [this] { flushToSink(); }, Qt::QueuedConnection);
}

void StreamReceiver::setHiddenPaused(bool hidden, bool throttleTransfer) {
    const bool thr = hidden && throttleTransfer;
    if (xferThrottle_.exchange(thr, std::memory_order_relaxed) && !thr) {
        // throttling ended: the decode thread downloads and presents the held last frame (no old/empty picture when visible)
        heldRequest_.store(true, std::memory_order_release);
        { std::lock_guard lk(qMutex_); }   // avoid a lost wakeup
        qCv_.notify_one();
    }
    setPauseBit(2, hidden);
}

void StreamReceiver::storeData(Partial& p, uint16_t idx, const uint8_t* payload, size_t plen) {
    // Grow per chunk: no preallocation from the count field off the network (prevents remote memory inflation)
    const size_t need = (size_t(idx) + 1) * proto::kVideoMaxFragment;
    if (p.data.size() < need) p.data.resize(need);
    std::memcpy(p.data.data() + size_t(idx) * proto::kVideoMaxFragment, payload, plen);
    p.have[idx] = 1;
    if (idx == p.count - 1) p.lastSize = uint16_t(plen);
    if (idx > p.highestIdx) p.highestIdx = idx;
    ++p.received;
}

void StreamReceiver::tryRecover(Partial& p, uint16_t group) {
    if (p.fecK == 0) return;
    auto pit = p.parity.find(group);
    if (pit == p.parity.end()) return;
    const size_t start = size_t(group) * p.fecK;
    const size_t end = std::min<size_t>(start + p.fecK, p.count);
    if (start >= end) return;
    int missing = -1, missCount = 0;
    for (size_t i = start; i < end; ++i)
        if (!p.have[i]) { missing = int(i); ++missCount; }
    if (missCount != 1) {
        if (missCount == 0) p.parity.erase(pit);
        return;
    }
    const std::vector<uint8_t>& par = pit->second;
    if (par.size() < 2) return;
    uint16_t len = proto::getU16(par.data());
    uint8_t buf[proto::kVideoMaxFragment] = {};
    std::memcpy(buf, par.data() + 2, std::min(par.size() - 2, sizeof(buf)));
    for (size_t i = start; i < end; ++i) {
        if (int(i) == missing) continue;
        const size_t li = (i == size_t(p.count) - 1) ? p.lastSize : proto::kVideoMaxFragment;
        const uint8_t* src = p.data.data() + i * proto::kVideoMaxFragment;
        for (size_t k = 0; k < li; ++k) buf[k] ^= src[k];
        len ^= uint16_t(li);
    }
    if (len == 0 || len > proto::kVideoMaxFragment) return;
    if (size_t(missing) != size_t(p.count) - 1 && len != proto::kVideoMaxFragment) return;   // inconsistent
    storeData(p, uint16_t(missing), buf, len);
    p.parity.erase(pit);
    fecRecovered_.fetch_add(1, std::memory_order_relaxed);
    p.recovered[size_t(missing)] = 1;
    if (!p.nacked[size_t(missing)]) fragsMissing_.fetch_add(1, std::memory_order_relaxed);
}

void StreamReceiver::onPacket(const uint8_t* body, size_t len) {
    if (len < proto::kVideoHeaderSize - proto::kUdpHeaderSize) return;
    const uint32_t frameId = proto::getU32(body);
    const uint16_t idx = proto::getU16(body + 4);
    const uint16_t count = proto::getU16(body + 6);
    const uint8_t flags = body[8];
    const uint8_t rsv = body[9];
    const uint32_t ptsMs = proto::getU32(body + 10);
    const bool key = (flags & proto::VideoKeyframe) != 0;
    const bool fec = (flags & proto::VideoFec) != 0;
    const uint8_t* payload = body + 14;
    const size_t plen = len - 14;
    if (count == 0 || count > kMaxFrameFragments) return;
    if (fec ? (idx >= count || plen < 3 || plen > proto::kVideoMaxFragment + 2 || rsv == 0)
            : (idx >= count || plen == 0 || plen > proto::kVideoMaxFragment)) return;
    bytesRx_.fetch_add(len, std::memory_order_relaxed);
    if (flags & proto::VideoRetransmit) rtxReceived_.fetch_add(1, std::memory_order_relaxed);

    if (forceWaitKey_.exchange(false)) waitingKey_ = true;
    if (haveDelivered_ && !proto::seq32Newer(frameId, lastDelivered_)) {   // late / duplicate
        metrics_.lateFragments.add(1);
        if (flags & proto::VideoRetransmit) metrics_.lateRtx.add(1);
        return;
    }

    const uint64_t now = platform::monotonicUs();
    missing_.erase(frameId);
    auto [it, inserted] = partials_.try_emplace(frameId);
    Partial& p = it->second;
    if (inserted) {
        p.count = count;
        p.key = key;
        p.firstUs = now;
        p.ptsMs = ptsMs;
        p.have.assign(count, 0);
        p.nacked.assign(count, 0);
        p.recovered.assign(count, 0);
    }
    if (p.count != count) return;
    if (partials_.size() > kMaxPartials) {   // drop the oldest as new frames are added
        auto oldest = partials_.begin();
        if (oldest != it) {
            fragsTotal_.fetch_add(oldest->second.count, std::memory_order_relaxed);
            partials_.erase(oldest);
        }
    }
    p.lastPktUs = now;
    if (flags & proto::VideoRetransmit) p.retransmitted = true;

    // FEC repair only once the loss is "proven": a data packet after the group arrived. For the last group
    // (no packet follows) the decision is made in sendNacks by time/next frame. So out of order arrivals
    // produce no needless repair and no inflated loss measurement.
    auto recoverProven = [&]() {
        if (!p.fecK) return;
        const uint16_t lastGroupDone = uint16_t(p.highestIdx / p.fecK);
        for (auto pit = p.parity.begin(); pit != p.parity.end();) {
            const uint16_t g = pit->first;
            ++pit;   // tryRecover may erase the item
            if (g < lastGroupDone) tryRecover(p, g);
        }
    };
    if (fec) {
        if (p.fecK == 0) p.fecK = rsv;
        if (p.fecK == rsv && !p.parity.count(idx)) {
            p.parity[idx].assign(payload, payload + plen);
            recoverProven();
        }
    } else if (!p.have[idx]) {
        storeData(p, idx, payload, plen);
        recoverProven();
    } else if (p.recovered[idx]) {
        // the parity packet arrived before the real one (out of order): it was not a loss, correct the count
        p.recovered[idx] = 0;
        fecRecovered_.fetch_sub(1, std::memory_order_relaxed);
        if (!p.nacked[idx] && fragsMissing_.load() > 0) fragsMissing_.fetch_sub(1, std::memory_order_relaxed);
    }
    process(now);
}

void StreamReceiver::tick() {
    const uint64_t now = platform::monotonicUs();
    if (now - lastTickUs_ < 15'000) return;
    lastTickUs_ = now;
    if (!partials_.empty() || !missing_.empty()) process(now);
}

void StreamReceiver::deliverFrame(uint32_t frameId, Partial& p, uint64_t now) {
    fragsTotal_.fetch_add(p.count, std::memory_order_relaxed);
    Encoded e;
    e.key = p.key;
    e.ptsMs = p.ptsMs;
    e.data = std::move(p.data);
    e.data.resize(size_t(p.count - 1) * proto::kVideoMaxFragment + p.lastSize);
    lastDelivered_ = frameId;
    haveDelivered_ = true;

    // queue delay: increase of the (arrival - send) difference over its 10 s base value.
    // Keyframes (naturally long transmission) and retransmissions do not enter the measurement.
    if (!p.key && !p.retransmitted) {
        const int32_t d = int32_t(uint32_t(p.lastPktUs / 1000) - p.ptsMs);
        if (delayBucketIdx_ < 0 || now - delayBucketStartUs_ >= 1'000'000) {
            delayBucketIdx_ = (delayBucketIdx_ + 1) % 10;
            if (delayBucketStartUs_ == 0) for (auto& b : delayBucketMin_) b = d;
            delayBucketMin_[delayBucketIdx_] = d;
            delayBucketStartUs_ = now;
        } else {
            delayBucketMin_[delayBucketIdx_] = std::min(delayBucketMin_[delayBucketIdx_], d);
        }
        int32_t base = delayBucketMin_[0];
        for (int32_t b : delayBucketMin_) base = std::min(base, b);
        const double q = double(std::max<int32_t>(0, d - base));
        queueDelayMs_ = queueDelayMs_ * 0.9 + q * 0.1;
        queueDelayAtomic_ = int(queueDelayMs_ + 0.5);
    }

    metrics_.assembleUs.record(now > p.firstUs ? now - p.firstUs : 0);
    if (p.nackRounds > 0) {
        (p.nackRounds == 1 ? metrics_.nackRound1 : p.nackRounds == 2 ? metrics_.nackRound2 : metrics_.nackRound3).add(1);
        metrics_.nackRecoverUs.record(now > p.firstUs ? now - p.firstUs : 0);
    }
    if (e.key) {
        waitingKey_ = false;
    } else if (waitingKey_) {
        metrics_.discardWaitKey.add(1);
        requestKeyframe();
        return;   // reference missing: wait for a keyframe instead of a broken picture
    }
    {
        std::lock_guard lk(qMutex_);
        const bool behind = !queue_.empty() && now > queue_.front().enqUs && now - queue_.front().enqUs > kMaxQueueAgeUs;
        if (behind || queue_.size() >= kMaxQueue || queueBytes_ + e.data.size() > kMaxQueueBytes) {
            // the decoder fell behind (or memory limit): flush the queue, continue from a clean keyframe
            metrics_.dropQueueFull.add(queue_.size() + 1);
            queue_.clear();
            queueBytes_ = 0;
            waitingKey_ = true;
            requestKeyframe();
            return;
        }
        e.enqUs = now;
        queueBytes_ += e.data.size();
        queue_.push_back(std::move(e));
        metrics_.decodeQueueMax.max(queue_.size());
    }
    metrics_.framesComplete.add(1);
    qCv_.notify_one();
}

void StreamReceiver::dropFrame(uint32_t frameId, Partial& p) {
    uint64_t lostFrags = 0;
    for (size_t i = 0; i < p.count; ++i)
        if (!p.have[i] && !p.nacked[i]) ++lostFrags;
    fragsTotal_.fetch_add(p.count, std::memory_order_relaxed);
    fragsMissing_.fetch_add(lostFrags, std::memory_order_relaxed);
    framesLost_.fetch_add(1, std::memory_order_relaxed);
    lossEvents_.fetch_add(1, std::memory_order_relaxed);
    metrics_.dropTimeout.add(1);
    lastDelivered_ = frameId;
    haveDelivered_ = true;
    waitingKey_ = true;
    requestKeyframe();
}

void StreamReceiver::process(uint64_t now) {
    const uint64_t wait = maxWaitUs();
    for (int guard = 0; guard < 512 && !partials_.empty(); ++guard) {
        auto it = partials_.begin();
        const uint32_t fid = it->first;
        Partial& p = it->second;
        if (haveDelivered_ && !proto::seq32Newer(fid, lastDelivered_)) {
            partials_.erase(it);
            continue;
        }
        // If a complete keyframe lies ahead the leading incomplete frames are not needed: skip
        auto jumpToKey = [&]() -> bool {
            for (auto k = std::next(it); k != partials_.end(); ++k) {
                if (k->second.key && k->second.received == k->second.count) {
                    // Number of skipped frames: frames with missing chunks + frames with no packet at all
                    // (counting only partial frames showed less loss than there was)
                    uint32_t skipped = 0;
                    if (haveDelivered_) skipped = std::min<uint32_t>(k->first - lastDelivered_ - 1, 1000);
                    uint32_t partialCount = 0;
                    for (auto d = partials_.begin(); d != k;) {
                        ++partialCount;
                        fragsTotal_.fetch_add(d->second.count, std::memory_order_relaxed);
                        d = partials_.erase(d);
                    }
                    skipped = std::max(skipped, partialCount);
                    framesLost_.fetch_add(int(skipped), std::memory_order_relaxed);
                    lossEvents_.fetch_add(1, std::memory_order_relaxed);   // tek atlama = tek olay (geri bildirim)
                    metrics_.dropJumpToKey.add(skipped);
                    for (auto m = missing_.begin(); m != missing_.end();)
                        m = proto::seq32Newer(k->first, m->first) ? missing_.erase(m) : std::next(m);
                    lastDelivered_ = k->first - 1;
                    haveDelivered_ = true;
                    return true;
                }
            }
            return false;
        };

        const uint32_t expected = lastDelivered_ + 1;
        if (haveDelivered_ && fid != expected) {
            // none of the frames in [expected, fid) had any packet
            if (jumpToKey()) continue;
            if (now - p.firstUs > wait) {
                const uint32_t gap = fid - expected;
                framesLost_.fetch_add(int(std::min<uint32_t>(gap, 1000)), std::memory_order_relaxed);
                lossEvents_.fetch_add(1, std::memory_order_relaxed);
                metrics_.dropGap.add(std::min<uint32_t>(gap, 1000));
                // Delete only recorded missing frames; do not walk [expected, fid) one by one
                // (frameId comes from the network, the range can be billions)
                for (auto m = missing_.begin(); m != missing_.end();) {
                    if (m->first != fid && proto::seq32Newer(fid, m->first)) m = missing_.erase(m);
                    else ++m;
                }
                lastDelivered_ = fid - 1;
                waitingKey_ = true;
                requestKeyframe();
                continue;
            }
            for (uint32_t f = expected; f != fid && missing_.size() < 16; ++f) missing_.try_emplace(f, MissingFrame{now, 0, 0});
            break;
        }
        if (p.received == p.count) {
            deliverFrame(fid, p, now);
            partials_.erase(it);
            continue;
        }
        if (jumpToKey()) continue;
        if (now - p.firstUs > wait || partials_.size() > 90) {
            dropFrame(fid, p);
            partials_.erase(it);
            continue;
        }
        break;
    }
    if (!haveDelivered_ && waitingKey_ && partials_.empty()) requestKeyframe();
    sendNacks(now);
}

void StreamReceiver::sendNacks(uint64_t now) {
    if (!nackSink_) return;
    const uint64_t rtt = uint64_t(std::max(10, rttMs_.load())) * 1000;
    const uint64_t interval = nackIntervalUs();
    uint8_t pkt[proto::kUdpHeaderSize + 10 + proto::kMaxNackEntries * 2];
    auto sendOne = [&](uint32_t frameId, const std::vector<uint16_t>& idx) {
        if (idx.empty()) return;
        proto::writeUdpHeader(pkt, proto::Udp::VideoNack, selfId_);
        uint8_t* b = pkt + proto::kUdpHeaderSize;
        proto::putU32(b, userId_);
        proto::putU32(b + 4, frameId);
        proto::putU16(b + 8, uint16_t(idx.size()));
        for (size_t i = 0; i < idx.size(); ++i) proto::putU16(b + 10 + i * 2, idx[i]);
        nackSink_(pkt, proto::kUdpHeaderSize + 10 + idx.size() * 2);
        nackSent_.fetch_add(1, std::memory_order_relaxed);
    };

    int budget = 8;   // at most 8 NACK packets at once
    // frames with no packet at all: request everything
    for (auto it = missing_.begin(); it != missing_.end();) {
        const uint32_t fid = it->first;
        MissingFrame& m = it->second;
        if (m.rounds >= 3) {   // after 3 rounds no wait record is kept for this frame
            it = missing_.erase(it);
            continue;
        }
        if (budget <= 0) break;
        if ((m.lastNackUs && now - m.lastNackUs < interval) || now - m.noticedUs < 3'000) {
            ++it;
            continue;
        }
        sendOne(fid, {proto::kNackWholeFrame});
        m.lastNackUs = now;
        ++m.rounds;
        --budget;
        ++it;
    }
    const uint32_t newest = partials_.empty() ? 0 : partials_.rbegin()->first;
    std::vector<uint16_t> idx;
    for (auto& [fid, p] : partials_) {
        if (budget <= 0) break;
        if (p.received == p.count || p.nackRounds >= 3) continue;
        if (p.lastNackUs && now - p.lastNackUs < interval) continue;
        // Proof of a gap: ≥4 ms since the frame's last packet (FEC parities arrive too)
        // or a packet of a later frame arrived.
        const bool followed = fid != newest;
        if (!followed && now - p.lastPktUs < 4'000) continue;
        // the loss is now certain: try to repair with waiting parities; if complete no NACK needed
        if (p.fecK) {
            for (auto pit = p.parity.begin(); pit != p.parity.end();) {
                const uint16_t g = pit->first;
                ++pit;
                tryRecover(p, g);
            }
            if (p.received == p.count) continue;
        }
        idx.clear();
        const uint16_t upto = followed || now - p.lastPktUs > 8'000 ? p.count : p.highestIdx;
        for (uint16_t i = 0; i < upto && idx.size() < proto::kMaxNackEntries; ++i) {
            if (p.have[i]) continue;
            // do not request if FEC can recover (one missing in the group and the parity arrived)
            if (p.fecK) {
                const uint16_t g = uint16_t(i / p.fecK);
                if (p.parity.count(g)) {
                    int miss = 0;
                    const size_t s0 = size_t(g) * p.fecK, s1 = std::min<size_t>(s0 + p.fecK, p.count);
                    for (size_t k = s0; k < s1; ++k) miss += p.have[k] ? 0 : 1;
                    if (miss <= 1) continue;
                }
            }
            idx.push_back(i);
            if (!p.nacked[i]) {
                p.nacked[i] = 1;
                fragsMissing_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (idx.empty()) continue;
        sendOne(fid, idx);
        p.lastNackUs = now;
        ++p.nackRounds;
        --budget;
    }
}

void StreamReceiver::decodeLoop() {
    platform::setCurrentThreadName("telsiz-decode");
    platform::setCurrentThreadPriority(platform::ThreadPriority::AboveNormal);

    Decoder dec;
    bool hw = true;
    // TELSIZ_VIDEO_SWDECODE=1: skip the hardware decoder (fallback path test / troubleshooting)
    if (qEnvironmentVariableIntValue("TELSIZ_VIDEO_SWDECODE") == 1 || !dec.open(true)) {
        hw = false;
        dec.open(false);
    }
    {
        std::lock_guard lk(statMutex_);
        decoderName_ = dec.name;
    }
    hwDecode_.store(hw ? 1 : 0, std::memory_order_relaxed);
    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    FramePool swPool;
    int errors = 0;

    // Resource management (E2): for an invisible stream thin the GPU->CPU transfer. Decoding does NOT stop; the last skipped hardware
    // frame is held (only this thread touches it) and downloaded and presented once when visible.
    constexpr uint64_t kHiddenXferIntervalUs = 250'000;
    AVFrame* held = av_frame_alloc();
    bool haveHeld = false;
    uint32_t heldPts = 0;
    uint64_t lastXferUs = 0;
    auto dropHeld = [&] {
        if (haveHeld) { av_frame_unref(held); haveHeld = false; }
    };
    auto deliverHeld = [&] {
        if (!haveHeld) return;
        haveHeld = false;
        const uint64_t tt0 = platform::monotonicUs();
        AVPixelFormat swFmt = AV_PIX_FMT_NV12;
        if (held->hw_frames_ctx) swFmt = reinterpret_cast<AVHWFramesContext*>(held->hw_frames_ctx->data)->sw_format;
        AVFrame* sw = swPool.get(swFmt, held->width, held->height);
        const int tr = sw ? av_hwframe_transfer_data(sw, held, 0) : -1;
        if (tr < 0) {
            av_frame_free(&sw);
            av_frame_unref(held);
            return;
        }
        metrics_.transferUs.record(platform::monotonicUs() - tt0);
        sw->color_range = held->color_range;
        av_frame_unref(held);
        deliver(sw, heldPts, false);   // the counter had increased at skip time
    };

    while (running_.load()) {
        if (heldRequest_.exchange(false, std::memory_order_acq_rel)) deliverHeld();
        Encoded e;
        {
            std::unique_lock lk(qMutex_);
            qCv_.wait_for(lk, std::chrono::milliseconds(100), [&] {
                return !queue_.empty() || !running_.load() || heldRequest_.load(std::memory_order_relaxed);
            });
            if (!running_.load()) break;
            if (queue_.empty()) continue;
            e = std::move(queue_.front());
            queue_.pop_front();
            queueBytes_ -= std::min(queueBytes_, e.data.size());
        }
        if (!dec.ctx) continue;
        if (stallDecode_.load(std::memory_order_relaxed)) {   // test: data arrives, no frame comes out, the decoder asks for IDR
            requestKeyframe();
            continue;
        }

        // FFmpeg wants AV_INPUT_BUFFER_PADDING_SIZE zero bytes at the end of the input
        e.data.resize(e.data.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
        pkt->data = e.data.data();
        pkt->size = int(e.data.size() - AV_INPUT_BUFFER_PADDING_SIZE);
        pkt->flags = e.key ? AV_PKT_FLAG_KEY : 0;
        pkt->pts = e.ptsMs;   // no B frames: the pts of the output frame is that of this packet

        const uint64_t dt0 = platform::monotonicUs();
        if (e.enqUs) metrics_.queueWaitUs.record(dt0 > e.enqUs ? dt0 - e.enqUs : 0);
        int r = avcodec_send_packet(dec.ctx, pkt);
        if (r < 0 && r != AVERROR(EAGAIN)) {
            metrics_.decodeErrors.add(1);
            if (++errors > 8 && hw) {
                // The hardware decoder cannot decode this stream: switch to software
                hw = false;
                dropHeld();   // the held frame belongs to the old hardware context
                dec.open(false);
                hwDecode_.store(0, std::memory_order_relaxed);
                std::lock_guard lk(statMutex_);
                decoderName_ = dec.name;
            }
            forceWaitKey_ = true;
            requestKeyframe();
            continue;
        }
        bool first = true;
        while ((r = avcodec_receive_frame(dec.ctx, frame)) >= 0) {
            errors = 0;
            if (first) {
                metrics_.decodeUs.record(platform::monotonicUs() - dt0);
                first = false;
            }
            if (dec.hwFmt != AV_PIX_FMT_NONE && frame->format == dec.hwFmt) {
                // E2: invisible stream (after the first frame arrived): download at most every 250 ms; frames in between count as decoded
                // (H5/feedback counters advance) but are not downloaded to the CPU. The last skipped frame is held.
                if (xferThrottle_.load(std::memory_order_relaxed) && gotFirstFrame_.load(std::memory_order_relaxed)) {
                    const uint64_t nowUs = platform::monotonicUs();
                    if (nowUs - lastXferUs < kHiddenXferIntervalUs) {
                        av_frame_unref(held);
                        if (av_frame_ref(held, frame) == 0) {
                            haveHeld = true;
                            heldPts = uint32_t(frame->pts);
                        }
                        width_ = frame->width;
                        height_ = frame->height;
                        framesDecoded_.fetch_add(1, std::memory_order_relaxed);
                        metrics_.framesDecoded.add(1);
                        metrics_.transfersSkipped.add(1);
                        av_frame_unref(frame);
                        continue;
                    }
                    lastXferUs = nowUs;
                }
                dropHeld();   // a new frame will be downloaded: the held old frame is invalid
                // GPU -> pooled system memory (single copy, no allocation); the frame is released at once:
                // the hardware decoder pool has a fixed size, Qt is not given a hardware frame to hold.
                const uint64_t tt0 = platform::monotonicUs();
                AVPixelFormat swFmt = AV_PIX_FMT_NV12;
                if (frame->hw_frames_ctx)
                    swFmt = reinterpret_cast<AVHWFramesContext*>(frame->hw_frames_ctx->data)->sw_format;
                AVFrame* sw = swPool.get(swFmt, frame->width, frame->height);
                const int tr = sw ? av_hwframe_transfer_data(sw, frame, 0) : -1;
                if (tr < 0) {
                    av_frame_free(&sw);
                    av_frame_unref(frame);
                    continue;
                }
                metrics_.transferUs.record(platform::monotonicUs() - tt0);
                sw->color_range = frame->color_range;
                deliver(sw, uint32_t(frame->pts));   // ownership passes to deliver
            } else {
                // software decoder: reference counted frame, wrapped without copy
                AVFrame* ref = av_frame_clone(frame);
                if (ref) deliver(ref, uint32_t(frame->pts));
            }
            av_frame_unref(frame);
        }
    }
    av_frame_free(&held);   // release the held frame (the hw context must not close before the decoder: dec is on the stack, destroyed later)
    av_frame_free(&frame);
    av_packet_free(&pkt);
}

void StreamReceiver::deliver(AVFrame* f, uint32_t ptsMs, bool countDecoded) {
    // this function owns f (freed on every exit or handed to QVideoFrame)
    const uint64_t pc0 = platform::monotonicUs();
    // YUVJ420P exists in old FFmpeg versions, removed in new ones: query at run time
    static const AVPixelFormat yuvj420p = av_get_pix_fmt("yuvj420p");
    const bool fullRangeFmt = yuvj420p != AV_PIX_FMT_NONE && f->format == yuvj420p;
    QVideoFrameFormat::PixelFormat pf;
    if (f->format == AV_PIX_FMT_NV12) pf = QVideoFrameFormat::Format_NV12;
    else if (f->format == AV_PIX_FMT_YUV420P || fullRangeFmt) pf = QVideoFrameFormat::Format_YUV420P;
    else { // nothing but H.264 8-bit 4:2:0 is expected
        av_frame_free(&f);
        return;
    }
    const int w = f->width;
    const int h = f->height;
    QVideoFrameFormat fmt(QSize(w, h), pf);
    fmt.setColorSpace(QVideoFrameFormat::ColorSpace_BT709);
    fmt.setColorRange(f->color_range == AVCOL_RANGE_JPEG || fullRangeFmt
                          ? QVideoFrameFormat::ColorRange_Full
                          : QVideoFrameFormat::ColorRange_Video);
#ifdef TELSIZ_AVFRAME_VIDEO_BUFFER
    // No copy: QVideoFrame holds the AVFrame reference (it used to allocate a new QVideoFrame buffer
    // for every frame and copy it). The Qt renderer maps it read only and uploads it to a GPU texture.
    QVideoFrame vf(std::make_unique<AvFrameVideoBuffer>(f, fmt));
    f = nullptr;
#else
    QVideoFrame vf(fmt);
    // In Qt <=6.8 QVideoFrame::MapMode is a plain enum, in 6.9+ an alias of QtVideo::MapMode:
    // writing "MapMode::WriteOnly" is valid in both.
    if (!vf.map(QVideoFrame::MapMode::WriteOnly)) {
        av_frame_free(&f);
        return;
    }
    auto copyPlane = [&](int plane, const uint8_t* src, int srcStride, int rowBytes, int rows) {
        uint8_t* dst = vf.bits(plane);
        const int dstStride = vf.bytesPerLine(plane);
        if (dstStride == srcStride) {
            std::memcpy(dst, src, size_t(srcStride) * rows);
            return;
        }
        for (int y = 0; y < rows; ++y) std::memcpy(dst + size_t(y) * dstStride, src + size_t(y) * srcStride, size_t(rowBytes));
    };
    copyPlane(0, f->data[0], f->linesize[0], w, h);
    if (pf == QVideoFrameFormat::Format_NV12) {
        copyPlane(1, f->data[1], f->linesize[1], w, h / 2);
    } else {
        copyPlane(1, f->data[1], f->linesize[1], w / 2, h / 2);
        copyPlane(2, f->data[2], f->linesize[2], w / 2, h / 2);
    }
    vf.unmap();
    av_frame_free(&f);
#endif
    metrics_.presentCopyUs.record(platform::monotonicUs() - pc0);

    width_ = w;
    height_ = h;
    if (countDecoded) {
        framesDecoded_.fetch_add(1, std::memory_order_relaxed);
        metrics_.framesDecoded.add(1);
    }

    bool schedule = false;
    {
        std::lock_guard lk(frameMutex_);
        latest_ = vf;
        latestPtsMs_ = ptsMs;
        if (!deliverPending_) {
            deliverPending_ = true;
            schedule = true;
        } else {
            metrics_.framesSuperseded.add(1);
        }
    }
    // Frames do not pile up if the main thread is busy: always the latest is shown
    if (schedule) QMetaObject::invokeMethod(this, [this] { flushToSink(); }, Qt::QueuedConnection);
    if (!gotFirstFrame_.exchange(true))
        QMetaObject::invokeMethod(this, [this] { emit firstFrameReceived(userId_); }, Qt::QueuedConnection);
}

void StreamReceiver::flushToSink() {
    QVideoFrame f;
    uint32_t ptsMs = 0;
    {
        std::lock_guard lk(frameMutex_);
        deliverPending_ = false;
        if (presentPaused_) return;   // the window is being dragged: do not draw, keep the latest frame
        f = latest_;
        ptsMs = latestPtsMs_;
    }
    if (sink_ && f.isValid()) {
        sink_->setVideoFrame(f);
        metrics_.framesPresented.add(1);
        // send -> present (same clock: in-process benchmark; over a network includes clock difference, relative only)
        const int32_t d = int32_t(uint32_t(platform::monotonicUs() / 1000) - ptsMs);
        if (d >= 0 && d < 60'000) metrics_.sendToPresentUs.record(uint64_t(d) * 1000);
    }
}

void StreamReceiver::feedbackSample(int& lossPermille, int& rxKbps, int& rawLossPermille, int& queueDelayMs) {
    const uint64_t ft = fragsTotal_.load(), fm = fragsMissing_.load();
    const uint64_t dt = ft - fbLastFrags_, dm = fm - fbLastMissing_;
    rawLossPermille = dt > 0 ? int(std::min<uint64_t>(1000, dm * 1000 / dt)) : 0;
    // those recovered with FEC count in raw loss too (it should reflect network loss)
    fbLastFrags_ = ft;
    fbLastMissing_ = fm;
    queueDelayMs = queueDelayAtomic_.load();
    const uint64_t now = platform::monotonicUs();
    // Loss = events / (events + decoded frames). With too few samples (<12 frames: static screen ~2 frames/s) returns "no evidence" (0)
    // and does NOT move the base: events accumulate in later windows. Otherwise one loss looked like ~33% and cut the stream.
    const int ev = lossEvents_.load(), dec = framesDecoded_.load();
    const uint64_t bytes = bytesRx_.load();
    const int dl = ev - fbLastEvents_, dd = dec - fbLastDecoded_;
    if (dl + dd >= 12) {
        lossPermille = std::min(1000, dl * 1000 / (dl + dd));
        fbLastEvents_ = ev;
        fbLastDecoded_ = dec;
    } else {
        lossPermille = 0;
    }
    const double secs = fbLastUs_ ? double(now - fbLastUs_) / 1e6 : 0;
    rxKbps = secs > 0 ? int(double(bytes - fbLastBytes_) * 8 / 1000 / secs) : 0;
    fbLastUs_ = now;
    fbLastBytes_ = bytes;
    recentLoss_ = lossPermille;
}

QVariantMap StreamReceiver::stats() const {
    std::lock_guard lk(statMutex_);
    const uint64_t now = platform::monotonicUs();
    const uint64_t bytes = bytesRx_.load();
    const int frames = framesDecoded_.load();
    if (statLastUs_ == 0) {
        statLastUs_ = now;
        statLastBytes_ = bytes;
        statLastFrames_ = frames;
    } else if (now - statLastUs_ >= 500'000) {
        const double secs = double(now - statLastUs_) / 1e6;
        fps_ = (frames - statLastFrames_) / secs;
        kbps_ = double(bytes - statLastBytes_) * 8.0 / 1000.0 / secs;
        statLastUs_ = now;
        statLastBytes_ = bytes;
        statLastFrames_ = frames;
    }
    QVariantMap m;
    m["width"] = width_.load();
    m["height"] = height_.load();
    m["fps"] = qRound(fps_);
    m["kbps"] = qRound(kbps_);
    m["lost"] = framesLost_.load();
    m["keyRequests"] = keyRequests_.load();
    m["recentLossPct"] = recentLoss_.load() / 10.0;
    m["fecRecovered"] = fecRecovered_.load();
    m["nacks"] = nackSent_.load();
    m["retransmitted"] = rtxReceived_.load();
    m["queueDelayMs"] = queueDelayAtomic_.load();
    m["decoder"] = QString::fromStdString(decoderName_);
    return m;
}

StreamReceiver::Counters StreamReceiver::counters() const {
    Counters c;
    c.bytesRx = bytesRx_.load(std::memory_order_relaxed);
    c.framesDecoded = uint64_t(std::max(0, framesDecoded_.load(std::memory_order_relaxed)));
    c.framesLost = uint64_t(std::max(0, framesLost_.load(std::memory_order_relaxed)));
    c.keyRequests = uint64_t(std::max(0, keyRequests_.load(std::memory_order_relaxed)));
    c.fecRecovered = uint64_t(std::max(0, fecRecovered_.load(std::memory_order_relaxed)));
    c.nackSent = uint64_t(std::max(0, nackSent_.load(std::memory_order_relaxed)));
    c.rtxReceived = uint64_t(std::max(0, rtxReceived_.load(std::memory_order_relaxed)));
    c.fragsTotal = fragsTotal_.load(std::memory_order_relaxed);
    c.fragsMissing = fragsMissing_.load(std::memory_order_relaxed);
    c.width = width_.load(std::memory_order_relaxed);
    c.height = height_.load(std::memory_order_relaxed);
    c.queueDelayMs = queueDelayAtomic_.load(std::memory_order_relaxed);
    c.hwDecode = hwDecode_.load(std::memory_order_relaxed);
    return c;
}

std::string StreamReceiver::decoderName() const {
    std::lock_guard lk(statMutex_);
    return decoderName_;
}
