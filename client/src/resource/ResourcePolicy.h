#pragma once
// =============================================================================
//  ResourcePolicy - decision algorithm of resource management (no Qt, pure, deterministic, allocation free)
//  Plan: docs/RESOURCE_MANAGEMENT_PLAN.md
//
//  - Only removes UNNEEDED WORK: invisible video presentation/transfer (E1/E2) and hidden interface signals (E3).
//    Produces NO quality/bitrate/FPS/resolution/ceiling/encoder parameter: Decision has no such field
//    (the only source of ceilings is the Adaptive Engine; adaptTick the only applier).
//  - NO profile/game mode/power saving: they showed no measurable benefit (plan §3, §4, §7; docs/PERFORMANCE_BASELINE.md §15).
//  - Shadow: the decision is computed and recorded, apply=false. Off: early exit, empty request.
//  - Applying actions is the job of AppController::runResource; this class only proposes.
// =============================================================================

#include <array>
#include <cstddef>
#include <cstdint>

namespace resource {

enum class Mode : uint8_t { Off = 0, Shadow = 1, Active = 2 };
// Hidden = in the system tray (window hidden). Unfocused = visible but not focused (visibility ≠ media activity: nothing done).
enum class WindowState : uint8_t { Visible = 0, Unfocused, Minimized, Hidden };

// Action flags (bit mask)
enum Flag : uint8_t {
    kPauseHiddenPresentation = 1,   // E1: pause presentation of an invisible stream to the sink (decoding continues)
    kThrottleHiddenTransfer = 2,    // E2: while paused, thin the GPU→CPU transfer of hardware decoding (≤4/s)
    kQuietHiddenUi = 4              // E3: suppress interface signals (level/speaking/ping/stats) while the window is hidden
};

enum class Why : uint8_t { None = 0, WindowHidden, StageHidden, ModeChanged };

struct Input {
    uint64_t nowNs = 0;
    Mode mode = Mode::Shadow;
    WindowState window = WindowState::Visible;
    bool stageVisible = true;   // is the stream stage visible (MainView.stageVisible)
    int streamsWatched = 0;
};

struct Decision {
    uint8_t flags = 0;
    Why why = Why::None;
    bool has(Flag f) const { return (flags & f) != 0; }
    bool operator==(const Decision& o) const { return flags == o.flags; }
};

struct StepResult {
    Decision want;         // desired state for the conditions
    bool apply = false;    // true only in Active (Shadow/Off: no indirect intervention)
    bool changed = false;  // want changed in this step
};

struct Event {
    uint64_t tNs = 0;
    uint8_t flags = 0;
    Why why = Why::None;
    bool applied = false;
};

template <int N>
struct EventRing {
    std::array<Event, N> d{};
    int head = 0, n = 0;
    void push(const Event& x) { d[size_t(head)] = x; head = (head + 1) % N; if (n < N) ++n; }
    const Event& at(int i) const { return d[size_t((head - n + i + N * 2) % N)]; }   // 0 = oldest
};

struct Counters {
    uint64_t evals = 0, changes = 0;
};

class State {
public:
    // Call on every slow tick and when window/stage state changes.
    StepResult step(const Input& in);

    Mode mode() const { return mode_; }
    const Decision& current() const { return cur_; }
    const EventRing<16>& ring() const { return ring_; }
    const Counters& counters() const { return cnt_; }

private:
    Mode mode_ = Mode::Off;
    bool haveStep_ = false;
    Decision cur_;
    EventRing<16> ring_;
    Counters cnt_;
};

}  // namespace resource
