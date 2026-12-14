#include "perf/PerfHealth.h"

namespace perf {

void HealthTracker::push(Level l) {
    w_[size_t(head_)] = l;
    head_ = (head_ + 1) % kWin;
    if (n_ < kWin) ++n_;

    // Passive: the component is not in use → Inactive without waiting for the window
    if (l == Level::Inactive) {
        cur_ = Health::Inactive;
        return;
    }

    int ok = 0, busy = 0, bad = 0;
    for (int i = 0; i < n_; ++i) {
        switch (w_[size_t(i)]) {
        case Level::Ok: ++ok; break;
        case Level::Busy: ++busy; break;
        case Level::Bad: ++bad; break;
        default: break;
        }
    }
    const int valid = ok + busy + bad;
    if (valid < kMinValid) {
        cur_ = Health::Unmeasured;
        return;
    }
    Health cand = Health::Normal;
    if (double(bad) >= kRatio * valid) cand = Health::Problem;
    else if (double(busy + bad) >= kRatio * valid) cand = Health::Busy;

    auto sev = [](Health h) { return h == Health::Problem ? 2 : h == Health::Busy ? 1 : 0; };
    if (cur_ == Health::Unmeasured || cur_ == Health::Inactive) {
        cur_ = cand;  // direct
        return;
    }
    if (sev(cand) >= sev(cur_)) {
        cur_ = cand;  // at once when rising (or equal)
        return;
    }
    // Falling: all of the last kClean samples must be below the current level
    int clean = 0;
    for (int k = 1; k <= kClean && k <= n_; ++k) {
        const Level x = w_[size_t((head_ - k + 2 * kWin) % kWin)];
        const int xs = x == Level::Bad ? 2 : x == Level::Busy ? 1 : x == Level::Ok ? 0 : 99;
        if (xs < sev(cur_)) ++clean;
        else break;
    }
    if (clean >= kClean) cur_ = cand;
}

void SustainedFlag::push(bool known, bool cond, uint64_t tNs) {
    if (!known) return;
    if (cond) {
        clr_ = 0;
        if (++run_ >= kOn && !on_) {
            on_ = true;
            since_ = tNs;
        }
    } else {
        run_ = 0;
        if (++clr_ >= kOff && on_) {
            on_ = false;
            since_ = 0;
        }
    }
}

}  // namespace perf
