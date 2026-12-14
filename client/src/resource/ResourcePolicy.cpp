#include "ResourcePolicy.h"

namespace resource {

StepResult State::step(const Input& in) {
    StepResult r;
    const uint64_t now = in.nowNs;
    ++cnt_.evals;

    if (in.mode != mode_) {
        const bool first = !haveStep_;
        const Decision prev = cur_;
        mode_ = in.mode;
        cur_ = Decision{};
        if (!first) {
            Event e;
            e.tNs = now; e.why = Why::ModeChanged;
            ring_.push(e);
        }
        if (!(prev == cur_)) { r.changed = true; ++cnt_.changes; }
    }
    haveStep_ = true;
    if (mode_ == Mode::Off) return r;   // want empty, apply=false: Off produces no intervention

    Decision d;
    const bool hidden = in.window == WindowState::Minimized || in.window == WindowState::Hidden;
    if ((hidden || !in.stageVisible) && in.streamsWatched > 0) d.flags |= kPauseHiddenPresentation | kThrottleHiddenTransfer;
    if (hidden) d.flags |= kQuietHiddenUi;
    if (hidden) d.why = Why::WindowHidden;
    else if (d.flags & kPauseHiddenPresentation) d.why = Why::StageHidden;

    r.apply = mode_ == Mode::Active;
    r.want = d;
    if (!(d == cur_)) {
        r.changed = true;
        ++cnt_.changes;
        Event e;
        e.tNs = now; e.flags = d.flags; e.why = d.why; e.applied = r.apply;
        ring_.push(e);
    }
    cur_ = d;
    return r;
}

}  // namespace resource
