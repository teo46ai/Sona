#pragma once
// =============================================================================
//  PerfHealth - health indicators derived from measurements (no Qt, pure logic)
//
//  Rules:
//   - An unmeasured / passive component is NEVER "Normal" (Unmeasured / Inactive).
//   - A single sample spike does not make it Bad: the condition ratio in the last kWin samples must be >= 70%.
//   - Rising is fast (window condition), falling is slow: kClean consecutive clean samples (hysteresis).
//   - A still desktop, a silent call, an unwatched stream are not "faults": the caller passes them as
//     Level::Inactive (no Bad is produced when no data flow is expected).
//  The thresholds are INITIAL VALUES; they can be changed with real usage measurements (Thresholds).
//  There is NO automatic action: observation only.
// =============================================================================

#include <array>
#include <cstdint>

#include "perf/PerfSnapshot.h"

namespace perf {

enum class Level : uint8_t { Unmeasured = 0, Inactive, Ok, Busy, Bad };       // single sample
enum class Health : uint8_t { Unmeasured = 0, Inactive, Normal, Busy, Problem };  // pencere sonucu

inline const char* healthName(Health h) {
    switch (h) {
    case Health::Unmeasured: return "unmeasured";
    case Health::Inactive: return "inactive";
    case Health::Normal: return "normal";
    case Health::Busy: return "busy";
    case Health::Problem: return "problem";
    }
    return "?";
}

enum class Domain : uint8_t { System = 0, Network, Audio, Video, Ui, Count };
inline constexpr int kDomains = int(Domain::Count);

// Initial thresholds (documented; adjustable by measurement)
struct Thresholds {
    double cpuBusy = 85, cpuBad = 95;            // sistem CPU %
    double ramBusy = 90, ramBad = 97;            // sistem RAM %
    double lossBusy = 2, lossBad = 8;            // UDP ping loss % (not media loss)
    double rttBusy = 150, rttBad = 300;          // ms (matches the existing UI color thresholds)
    double dspBusy = 50, dspBad = 80;            // DSP budget use % (p95 / 10 ms)
    double uiBlockBusyMs = 100, uiBlockBadMs = 250;  // longest main thread stall
    // Frame interval (uiFrame*) does NOT enter the health decision (8.2): Qt Quick draws on demand; 1–15 Hz low frequency drawing is healthy and
    // render DEMAND cannot be measured. The two thresholds below are only for old/diagnostic use.
    double uiFrameBusyMs = 33, uiFrameBadMs = 66;
    double uiRenderBusyMs = 33, uiRenderBadMs = 66;  // render maliyeti p95 (beforeSynchronizing -> frameSwapped)
    double uiActiveFpsMin = 5;                       // below this = interface idle (Qt Quick draws only on change; no frame flow expected)
    double encBusyFrac = 1.0, encBadFrac = 2.0;      // captureToSend p95 / frame time
};
inline const Thresholds& defaultThresholds() {
    static const Thresholds t;
    return t;
}

// Turns a measured value (higher = worse) into a level. Invalid value → Unmeasured/Inactive (never Ok).
inline Level levelHigh(const MVal& v, double busy, double bad) {
    switch (v.s) {
    case MState::Inactive: return Level::Inactive;
    case MState::Valid: break;
    default: return Level::Unmeasured;  // Unmeasured/Unsupported/Warmup/Stale
    }
    if (v.v >= bad) return Level::Bad;
    if (v.v >= busy) return Level::Busy;
    return Level::Ok;
}
// Worst of several inputs. If at least one is measured, the worst of those;
// if none is measured, accordingly (Inactive > Unmeasured precedence).
inline Level worst(const Level* l, int n) {
    Level w = Level::Unmeasured;
    bool anyMeasured = false, anyInactive = false;
    for (int i = 0; i < n; ++i) {
        if (l[i] == Level::Ok || l[i] == Level::Busy || l[i] == Level::Bad) {
            anyMeasured = true;
            if (l[i] > w) w = l[i];
        } else if (l[i] == Level::Inactive) {
            anyInactive = true;
        }
    }
    if (anyMeasured) return w;
    return anyInactive ? Level::Inactive : Level::Unmeasured;
}

class HealthTracker {
public:
    static constexpr int kWin = 10;     // window (samples)
    static constexpr int kMinValid = 5; // below this: Cannot be measured
    static constexpr int kClean = 5;    // consecutive better samples needed to go down
    static constexpr double kRatio = 0.70;

    void push(Level l);
    Health state() const { return cur_; }
    int validCount() const { return count(false); }     // valid samples in the window (Ok/Busy/Bad)
    int elevatedCount() const { return count(true); }   // Busy/Bad samples in the window
    void reset() { *this = HealthTracker(); }

private:
    int count(bool elevatedOnly) const {
        int c = 0;
        for (int i = 0; i < n_; ++i) {
            const Level x = w_[size_t(i)];
            if (elevatedOnly ? (x == Level::Busy || x == Level::Bad) : (x == Level::Ok || x == Level::Busy || x == Level::Bad)) ++c;
        }
        return c;
    }
    std::array<Level, kWin> w_{};
    int n_ = 0, head_ = 0;
    Health cur_ = Health::Unmeasured;
};

// Sustained condition flags for future Adaptive/Self-Healing engines.
enum Signal : uint32_t {
    SigSustainedCpu = 1u << 0,
    SigSustainedGpu = 1u << 1,
    SigPacketLoss = 1u << 2,       // UDP ping loss (not media loss)
    SigRttRising = 1u << 3,
    SigAudioUnderrunRising = 1u << 4,
    SigEncoderBacklog = 1u << 5,
    SigDecoderStalled = 1u << 6,
    SigFrameDropRising = 1u << 7,
    SigUiLongBlocks = 1u << 8,
    SigMicLost = 1u << 9,
    SigNetworkDown = 1u << 10,
    SigMemoryGrowth = 1u << 11,
    kSignalCount = 12,
};

// A condition being "sustained": kOn consecutive true samples → set; kOff consecutive false → clear.
// An invalid (unmeasurable) sample does not change the counters (uncertainty neither breaks nor confirms).
class SustainedFlag {
public:
    static constexpr int kOn = 5, kOff = 5;
    void push(bool known, bool cond, uint64_t tNs);
    bool on() const { return on_; }
    uint64_t sinceNs() const { return since_; }  // moment it was set (steady ns); 0 if off

private:
    int run_ = 0, clr_ = 0;
    bool on_ = false;
    uint64_t since_ = 0;
};

struct HealthState {
    std::array<Health, kDomains> domain{};
    uint32_t active = 0;                            // Signal bit maskesi
    std::array<uint64_t, kSignalCount> since{};      // moment the flag was set (steady ns), 0 if off
};

}  // namespace perf
