#pragma once
// PerfCollector input from the video sender/receiver: PerfMonitor and benchmarks use the SAME code.
// Receiver read: only atomics + raw bucket copy (the caller may call under its own lock);
// StreamReceiver::feedbackSample() is destructive and is NEVER called.
#include <cstring>
#include <string>

#include "perf/PerfCollector.h"
#include "video/StreamReceiver.h"
#include "video/StreamSender.h"

namespace perf {
inline void perfName(char (&dst)[24], const std::string& s) {
    std::strncpy(dst, s.c_str(), sizeof(dst) - 1);
    dst[sizeof(dst) - 1] = 0;
}
inline void perfName(char (&dst)[24], const char* s) {
    std::strncpy(dst, s, sizeof(dst) - 1);
    dst[sizeof(dst) - 1] = 0;
}

inline void collectVideoTx(InVideoTx& v, StreamSender& tx, bool withNames) {
    v.running = tx.running();
    if (!v.running) return;
    const auto& m = tx.metrics();
    v.captureProc = HistDelta::Raw::take(m.captureProcUs);
    v.convert = HistDelta::Raw::take(m.convertUs);
    v.encode = HistDelta::Raw::take(m.encodeUs);
    v.c2s = HistDelta::Raw::take(m.captureToSendUs);
    v.pace = HistDelta::Raw::take(m.paceDelayUs);
    v.framesEncoded = m.framesEncoded.get();
    v.keyframes = m.keyframes.get();
    v.encodedBytes = m.encodedBytes.get();
    v.mailboxDropped = m.mailboxDropped.get();
    v.pacerOverflow = m.pacerOverflow.get();
    v.encodeErrors = m.encodeErrors.get();
    v.captureErrors = m.captureErrors.get();
    v.reopens = m.encoderReopens.get();
    const auto q = tx.quality();
    v.tgtKbps = q.kbps;
    v.tgtFps = q.fps;
    v.degraded = q.degraded;
    v.width = tx.outputWidth();
    v.height = tx.outputHeight();
    if (withNames) {   // name strings (copy/allocation): only while the panel is open
        const auto st = tx.stats();
        perfName(v.encoder, st.encoder);
        perfName(v.capture, st.capture);
        v.gpuPath = st.gpuPath;
    }
}

// Adds one row to the receiver table (the kMaxRx limit is the caller's).
inline void collectRx(InRx& x, uint32_t id, const StreamReceiver& r) {
    const auto c = r.counters();   // non-destructive read only
    const auto& m = r.metrics();
    x.ptr = &r;
    x.key = id;
    x.decode = HistDelta::Raw::take(m.decodeUs);
    x.transfer = HistDelta::Raw::take(m.transferUs);
    x.queueWait = HistDelta::Raw::take(m.queueWaitUs);
    x.bytesRx = c.bytesRx;
    x.framesComplete = m.framesComplete.get();
    x.framesDecoded = c.framesDecoded;
    x.framesLost = c.framesLost;
    x.keyRequests = c.keyRequests;
    x.fec = c.fecRecovered;
    x.nack = c.nackSent;
    x.rtx = c.rtxReceived;
    x.late = m.lateFragments.get();
    x.dropped = m.dropTimeout.get() + m.dropGap.get() + m.dropJumpToKey.get() + m.dropQueueFull.get();
    x.width = c.width;
    x.height = c.height;
    x.hw = c.hwDecode;
    perfName(x.decoder, c.hwDecode == 1 ? "hw" : (c.hwDecode == 0 ? "sw" : ""));
}
}  // namespace perf
