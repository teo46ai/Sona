#include "JitterBuffer.h"

#include "Protocol.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr double kMinTargetUs = 30'000.0;  // en az 30 ms tampon
constexpr double kMaxTargetUs = 240'000.0;
}

void JitterBuffer::reset() {
    for (auto& s : slots_) s.valid = false;
    initialized_ = false;
    playing_ = false;
    haveLast_ = false;
    jitterUs_ = 0;
    peakJitterUs_ = 0;
    target_ = 3;
    lateBoost_ = 0;
    framesSinceBoost_ = 0;
    underrunPlc_ = 0;
    excessPops_ = 0;
    drainAge_ = 0;
    drainReq_ = false;
}

int JitterBuffer::bufferedFrames() const {
    if (!initialized_) return 0;
    const int span = int(int16_t(highestSeq_ - nextSeq_)) + 1;
    return std::max(0, span);
}

void JitterBuffer::push(uint16_t seq, uint32_t ts, const uint8_t* data, size_t len, uint64_t nowUs, int frameSamples) {
    if (len > kMaxPayload) return;   // cannot be a valid Opus packet of ours; it would cause a reallocation in pop()
    if (frameSamples == 480 || frameSamples == 960) frameSamples_ = frameSamples;
    // --- jitter tahmini (RFC 3550 A.8)
    if (haveLast_) {
        const double arrivalDelta = double(int64_t(nowUs - lastArrivalUs_));
        const double tsDelta = double(int32_t(ts - lastTs_)) * (1e6 / proto::kAudioSampleRate);
        // So pauses in speech (the part not sent because of VAD) do not count as jitter
        if (std::abs(tsDelta) < 200'000.0) {
            const double d = std::abs(arrivalDelta - tsDelta);
            jitterUs_ += (d - jitterUs_) / 16.0;
            peakJitterUs_ = std::max(peakJitterUs_ * 0.995, jitterUs_);
        }
    }
    haveLast_ = true;
    lastArrivalUs_ = nowUs;
    lastTs_ = ts;

    if (!initialized_) {
        initialized_ = true;
        nextSeq_ = seq;
        highestSeq_ = seq;
    } else {
        if (playing_ && !proto::seqNewer(seq, uint16_t(nextSeq_ - 1))) {
            // Arrived late: the playback point has passed. Network jitter larger than estimated -> grow the buffer
            lateBoost_ = std::min(lateBoost_ + 1, 4);
            framesSinceBoost_ = 0;
            ++late_;
            return;
        }
        if (int16_t(seq - nextSeq_) >= kSlots) {
            // Far ahead: the stream must have restarted
            for (auto& s : slots_) s.valid = false;
            nextSeq_ = seq;
            highestSeq_ = seq;
            playing_ = false;
        }
        if (!playing_ && proto::seqNewer(nextSeq_, seq)) nextSeq_ = seq; // arrived before the first packet
        if (proto::seqNewer(seq, highestSeq_)) highestSeq_ = seq;
    }

    Slot& s = slots_[seq % kSlots];
    s.valid = true;
    s.seq = seq;
    s.arrivalUs = nowUs;
    s.data.assign(data, data + len);
}

void JitterBuffer::updateTarget() {
    const double frameUs = frameSamples_ * (1e6 / proto::kAudioSampleRate);
    const double j = std::max(jitterUs_, peakJitterUs_);
    const int minFrames = int(std::ceil(kMinTargetUs / frameUs));
    const int maxFrames = int(kMaxTargetUs / frameUs);
    const int t = 1 + int(std::ceil((j * 2.5) / frameUs)) + lateBoost_;
    target_ = std::clamp(t, minFrames, maxFrames);
}

JitterBuffer::Result JitterBuffer::pop(std::vector<uint8_t>& out, std::vector<uint8_t>& fecOut) {
    out.clear();
    fecOut.clear();
    if (!initialized_) return Result::Empty;

    updateTarget();
    const int buffered = bufferedFrames();

    if (!playing_) {
        if (buffered < target_) return Result::Empty;
        playing_ = true;
        // start from the oldest valid packet
        for (int i = 0; i < buffered; ++i) {
            const uint16_t sq = uint16_t(nextSeq_ + i);
            const Slot& s = slots_[sq % kSlots];
            if (s.valid && s.seq == sq) { nextSeq_ = sq; break; }
        }
    } else if (buffered > target_ + 6) {
        // Delay piled up: catch up (drop old packets)
        const uint16_t newNext = uint16_t(highestSeq_ - target_ + 1);
        while (nextSeq_ != newNext) {
            slots_[nextSeq_ % kSlots].valid = false;
            ++nextSeq_;
            ++catchupDrop_;
        }
        excessPops_ = 0;
        drainAge_ = 0;
        drainReq_ = false;
    } else if (buffered > target_ + kDrainMargin) {
        // Small persistent surplus: if it lasts ~1 s request a one frame drain (see drainRequested)
        if (++excessPops_ >= 1000 * 48 / frameSamples_) drainReq_ = true;
        if (drainReq_) ++drainAge_;
    } else {
        excessPops_ = 0;
        drainAge_ = 0;
        drainReq_ = false;
    }

    if (bufferedFrames() <= 0) {
        // Underrun: either speech ended (VAD) or the packet is late. Bridge the first 60 ms with PLC
        // but do NOT consume the sequence number: if the late packet arrives, playback continues from there.
        if (underrunPlc_ < 60 * 48 / frameSamples_) {
            ++underrunPlc_;
            ++underrunPlcN_;
            return Result::Lost;
        }
        playing_ = false;
        underrunPlc_ = 0;
        return Result::Empty;
    }

    Slot& s = slots_[nextSeq_ % kSlots];
    if (s.valid && s.seq == nextSeq_) {
        out.swap(s.data);
        s.valid = false;
        lastPopArrivalUs_ = s.arrivalUs;
        ++nextSeq_;
        underrunPlc_ = 0;
        if (lateBoost_ > 0 && ++framesSinceBoost_ > 5 * 48000 / frameSamples_) { // ~5 s without trouble -> shrink
            --lateBoost_;
            framesSinceBoost_ = 0;
        }
        return Result::Packet;
    }

    // Loss: the next packet may carry FEC
    ++lost_;
    const uint16_t nx = uint16_t(nextSeq_ + 1);
    const Slot& n = slots_[nx % kSlots];
    if (n.valid && n.seq == nx) fecOut = n.data;
    ++nextSeq_;
    return Result::Lost;
}
