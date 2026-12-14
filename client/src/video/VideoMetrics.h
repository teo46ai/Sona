#pragma once
// =============================================================================
//  VideoMetrics - low cost video path counters (basis of the Performance Monitor)
//
//  - Reuses audiometrics::Histogram / Counter: no lock, allocation or system call.
//  - Each histogram/counter has a SINGLE WRITER; the writer thread is named in the field comment.
//    The reader may be any thread (snapshot approximate).
//  - Times in MICROSECONDS (Histogram covers 0..~134 s; above that in the last bucket).
//  - Memory fixed (~1.7 KB / histogram); allocated once per stream/watch.
// =============================================================================

#include "audio/AudioMetrics.h"

namespace videometrics {

using audiometrics::Counter;
using audiometrics::Histogram;

// Process wide live object counters (leak diagnosis; increments/decrements on different threads -> atomic).
// Touched only on creation/destruction (not per frame), cost negligible.
struct Live {
    std::atomic<int64_t> senders{0};          // StreamSender::Impl
    std::atomic<int64_t> encoders{0};         // open AVCodecContext (encoder)
    std::atomic<int64_t> encoderFrames{0};    // sender AVFrame pool
    std::atomic<int64_t> captureDevices{0};   // yakalama ID3D11Device
    std::atomic<int64_t> receivers{0};        // StreamReceiver
    std::atomic<int64_t> decoders{0};         // open AVCodecContext (decoder)
    std::atomic<int64_t> presentFrames{0};    // copy-free frames given to Qt and not yet released (AvFrameVideoBuffer)
};
inline Live& live() {
    static Live l;
    return l;
}

// Broadcaster (StreamSender)
struct SenderMetrics {
    // ---- capture thread
    Histogram captureProcUs;     // from AcquireNextFrame return to capture() return: GPU copy/scale + read back
    Histogram mapWaitUs;         // staging Map wait (GPU pipeline stall), if the backend supports it
    Histogram convertUs;         // convert(): raw frame -> encoder frame (copy/swscale)
    Histogram submitIntervalUs;  // between consecutive new frame sends (frame timing deviation)
    Counter framesCaptured;      // new (changed) frame
    Counter framesStatic;        // capture()=0: no change / timeout
    Counter framesResent;        // resending the last frame on a still screen
    Counter poolExhausted;       // frame pool full: frame skipped
    Counter mailboxDropped;      // the encoder could not keep up: the old frame in the mailbox was dropped
    Counter captureErrors;       // convert error
    Histogram gpuSyncUs;         // GPU path: wait for the VideoProcessor conversion to finish (event query)
    Counter gpuFrames;           // frame given to the encoder through the GPU path (no CPU read)
    Counter readbackBytes;       // GPU -> CPU okunan bayt (staging Map; CPU yolu)
    Counter uploadBytes;         // bytes written CPU -> encoder frame (a hardware encoder then uploads to the GPU)
    // ---- encoder thread
    Histogram encodeUs;          // avcodec_send_frame + receive_packet
    Histogram captureToSendUs;   // frame captured -> packets in the pacer queue (new frames only)
    Counter framesEncoded;
    Counter keyframes;
    Counter keyDeferred;         // keyframe request postponed by the IDR rate limit (frame count)
    Counter encodedBytes;
    Counter encoderReopens;      // encoder reopened on a bitrate/fps change
    Counter encodeErrors;
    // ---- pacer thread
    Histogram paceDelayUs;       // packet queued -> sendto
    Counter pacerQueueMax;       // largest queue depth (packets)
    Counter pacerOverflow;       // ring full: packet dropped (+ keyframe requested) - written by the encoder thread
    Counter packetsSent;
    Counter bytesSent;
};

// Viewer (StreamReceiver)
struct ReceiverMetrics {
    // ---- network thread (onPacket / tick)
    Counter framesComplete;      // assembled and given to the decoder queue
    Counter dropTimeout;         // missing frame timeout (dropFrame)
    Counter dropGap;             // timeout of frame(s) with no packet at all
    Counter dropJumpToKey;       // discarded when skipping to the next complete keyframe
    Counter dropQueueFull;       // decoder queue full (decoder behind)
    Counter discardWaitKey;      // complete but reference missing (waiting for a keyframe)
    Counter lateFragments;       // chunk arriving late for a delivered/discarded frame
    Counter lateRtx;             // of these, retransmissions (the NACK answer came too late)
    Counter nackRound1, nackRound2, nackRound3;   // NACK rounds used by a delivered frame
    Histogram assembleUs;        // first chunk -> frame complete
    Histogram nackRecoverUs;     // first chunk -> complete with NACK (NACKed frames only)
    Counter decodeQueueMax;      // largest decoder queue depth (measured when adding)
    // ---- decoder thread
    Histogram decodeUs;          // send_packet + ilk receive_frame
    Histogram transferUs;        // hardware frame -> system memory (av_hwframe_transfer_data)
    Histogram presentCopyUs;     // QVideoFrame preparation (allocation + copy)
    Histogram queueWaitUs;       // frame queued -> taken by the decoder
    Counter framesDecoded;
    Counter decodeErrors;
    Counter transfersSkipped;    // resource management (E2): skipped GPU->CPU transfer for an invisible stream (the frame is still decoded/counted)
    Counter framesSuperseded;    // a newer one arrived before the main thread showed it (only the latest is shown)
    // ---- main thread
    Histogram sendToPresentUs;   // send timestamp -> handed to the sink (ms resolution; meaningful with the same clock)
    Counter framesPresented;
};

// ---- reader helpers (Performance Monitor / benchmark): interval summary without stopping the writer
struct HistSnap {
    std::array<uint32_t, Histogram::kBuckets> c{};
    uint64_t sum = 0;
};
inline HistSnap snap(const Histogram& h) {
    HistSnap s;
    for (int i = 0; i < Histogram::kBuckets; ++i) s.c[size_t(i)] = h.bucket(i);
    s.sum = h.sum();
    return s;
}
// Summary of the interval [from, now]. Maximum: upper bound of the highest filled bucket in the interval
// (clipped by the cumulative max) — approximate, bucket resolution ≈12.5%.
inline Histogram::Summary since(const Histogram& h, const HistSnap& from) {
    const HistSnap now = snap(h);
    Histogram::Summary s;
    std::array<uint32_t, Histogram::kBuckets> d{};
    uint64_t total = 0;
    int top = -1;
    for (int i = 0; i < Histogram::kBuckets; ++i) {
        d[size_t(i)] = now.c[size_t(i)] - from.c[size_t(i)];
        total += d[size_t(i)];
        if (d[size_t(i)]) top = i;
    }
    s.count = total;
    if (!total) return s;
    s.max = std::min(Histogram::bucketUpper(top), h.maxValue());
    s.mean = double(now.sum - from.sum) / double(total);
    auto pct = [&](double q) {
        const uint64_t want = uint64_t(q * double(total) + 0.999999);
        uint64_t acc = 0;
        for (int i = 0; i < Histogram::kBuckets; ++i) {
            acc += d[size_t(i)];
            if (acc >= want) return std::min(Histogram::bucketUpper(i), s.max);
        }
        return s.max;
    };
    s.p50 = pct(0.50);
    s.p95 = pct(0.95);
    s.p99 = pct(0.99);
    return s;
}

}  // namespace videometrics
