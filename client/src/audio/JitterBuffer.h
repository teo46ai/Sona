#pragma once
// =============================================================================
//  Adaptive jitter buffer (Opus packets, 20 ms frames)
//  - Estimates jitter from arrival time deviation (RFC 3550)
//  - Adjusts the target delay between 2..12 frames (40..240 ms)
//  - On loss provides Opus FEC recovery data from the next packet
//  - Catches up by dropping old packets when delay piles up
//  NOT thread safe: the caller locks.
// =============================================================================

#include <array>
#include <cstdint>
#include <vector>

class JitterBuffer {
public:
    enum class Result { Packet, Lost, Empty };
    // Largest accepted payload. Our encoders produce at most 1275 (voice) / 1500 (stream sound) bytes.
    // If the caller reserves this much for the pop() output vectors, pop() never allocates
    // (real time playback callback).
    static constexpr size_t kMaxPayload = 1500;

    void reset();

    // seq: 16 bit sequence; tsSamples: 48 kHz sample timestamp; nowUs: arrival time
    // frameSamples: frame length in the packet (960 = 20 ms, 480 = 10 ms low latency)
    void push(uint16_t seq, uint32_t tsSamples, const uint8_t* data, size_t len, uint64_t nowUs,
              int frameSamples = 960);

    // Asks for one frame of output.
    //  Packet -> out = packet
    //  Lost   -> if fecOut is not empty recover with the next packet's FEC data, else PLC
    //  Empty  -> nothing to play (speech ended / buffer not filled)
    Result pop(std::vector<uint8_t>& out, std::vector<uint8_t>& fecOut);

    int targetFrames() const { return target_; }
    int frameSamples() const { return frameSamples_; }
    int targetMs() const { return target_ * frameSamples_ / 48; }
    int bufferedFrames() const;
    double jitterMs() const { return jitterUs_ / 1000.0; }
    uint64_t lostCount() const { return lost_; }
    bool playing() const { return playing_; }
    // Measurement counters (read under the caller's lock)
    uint64_t lateCount() const { return late_; }             // arrived after the playback point
    uint64_t catchupDropCount() const { return catchupDrop_; } // dropped when delay piled up
    uint64_t underrunPlcCount() const { return underrunPlcN_; } // bridged with PLC on underrun
    // Arrival time (µs) of the last Packet result: to measure receive→playback latency
    uint64_t lastPopArrivalUs() const { return lastPopArrivalUs_; }

    // Draining excess delay: if the buffer stays above target + kDrainMargin frames for ~1 s
    // (after a jitter jump or with a fast sender clock), dropping one frame is
    // requested. The caller decides: if the decoded frame is silent it drops it unplayed (inaudible),
    // if the request has waited drainForceFrames() it drops without waiting for silence; then drainDone().
    // If the caller never drops, behaviour is as before (only the target+6 catch-up).
    static constexpr int kDrainMargin = 0;
    bool drainRequested() const { return drainReq_; }
    bool drainOverdue() const { return drainAge_ >= 3000 * 48 / frameSamples_; }   // ~3 sn
    void drainDone() {
        drainReq_ = false;
        excessPops_ = 0;
        drainAge_ = 0;
        ++drained_;
    }
    uint64_t drainedCount() const { return drained_; }

private:
    static constexpr int kSlots = 64;
    struct Slot {
        bool valid = false;
        uint16_t seq = 0;
        uint64_t arrivalUs = 0;
        std::vector<uint8_t> data;
    };

    void updateTarget();

    std::array<Slot, kSlots> slots_{};
    bool initialized_ = false;
    bool playing_ = false;
    uint16_t nextSeq_ = 0;
    uint16_t highestSeq_ = 0;
    int target_ = 3;
    int frameSamples_ = 960;

    // jitter tahmini
    bool haveLast_ = false;
    uint64_t lastArrivalUs_ = 0;
    uint32_t lastTs_ = 0;
    double jitterUs_ = 0;
    double peakJitterUs_ = 0;
    uint64_t lost_ = 0;
    int lateBoost_ = 0;       // late packets -> raise the target
    int framesSinceBoost_ = 0;
    int underrunPlc_ = 0;     // bridge short underruns with PLC
    uint64_t late_ = 0, catchupDrop_ = 0, underrunPlcN_ = 0, drained_ = 0;
    int excessPops_ = 0;      // for how many pops the buffer has stayed above target + kDrainMargin
    int drainAge_ = 0;        // for how many pops the drain request has been waiting
    bool drainReq_ = false;
    uint64_t lastPopArrivalUs_ = 0;
};
