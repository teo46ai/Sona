// Resource management decision algorithm (ResourcePolicy): no Qt, synthetic inputs, fake monotonic clock
#include <chrono>
#include <cstdio>
#include <type_traits>

#include "resource/ResourcePolicy.h"

using namespace resource;

static int g_fail = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

constexpr uint64_t S = 1'000'000'000ull;

// Pin structurally that there is NO quality/ceiling field: Decision carries only flags + reason,
// it cannot carry bitrate/FPS/resolution/ceiling (Adaptive Engine stays the only ceiling source).
static_assert(std::is_trivially_copyable_v<Decision>, "Decision must stay POD");
static_assert(sizeof(Decision) <= 2, "no quality field may be added to Decision");

struct Sim {
    State st;
    uint64_t now = 1000 * S;
    Input in;
    StepResult last;
    explicit Sim(Mode m = Mode::Active) { in.mode = m; }
    StepResult tick(int dtMs = 1000) {
        now += uint64_t(dtMs) * 1'000'000ull;
        in.nowNs = now;
        last = st.step(in);
        return last;
    }
    void run(int n) { for (int i = 0; i < n; ++i) tick(); }
    bool has(Flag f) const { return last.want.has(f); }
};

static void testOffAndShadow() {
    {   // Off: no request/apply under any condition
        Sim s(Mode::Off);
        s.in.window = WindowState::Minimized;
        s.in.streamsWatched = 2;
        s.run(50);
        CHECK(s.last.want.flags == 0 && !s.last.apply && !s.last.changed);
        CHECK(s.st.counters().changes == 0);
    }
    {   // Shadow: the decision is computed, not applied
        Sim s(Mode::Shadow);
        s.in.window = WindowState::Minimized;
        s.in.streamsWatched = 1;
        s.tick();
        CHECK(s.has(kPauseHiddenPresentation) && s.has(kThrottleHiddenTransfer) && s.has(kQuietHiddenUi));
        CHECK(!s.last.apply);
    }
    {   // Active: applied; flags cleared when it returns
        Sim s(Mode::Active);
        s.in.window = WindowState::Minimized;
        s.in.streamsWatched = 1;
        s.tick();
        CHECK(s.last.apply && s.last.changed && s.has(kPauseHiddenPresentation));
        s.in.window = WindowState::Visible;
        s.tick();
        CHECK(s.last.want.flags == 0 && s.last.changed);
        s.tick();
        CHECK(!s.last.changed);   // no change in a steady state
    }
    {   // Active → Off: request cleared (AppController undoes the throttles)
        Sim s(Mode::Active);
        s.in.window = WindowState::Hidden;
        s.in.streamsWatched = 1;
        s.tick();
        CHECK(s.last.want.flags != 0);
        s.in.mode = Mode::Off;
        s.tick();
        CHECK(s.last.want.flags == 0 && s.last.changed && !s.last.apply);
    }
    {   // Active → Shadow: the applied state must be cleared (changed), the request recomputed but apply=false
        Sim s(Mode::Active);
        s.in.window = WindowState::Hidden;
        s.in.streamsWatched = 1;
        s.tick();
        s.in.mode = Mode::Shadow;
        s.tick();
        CHECK(!s.last.apply && s.last.want.flags != 0);
    }
}

static void testVisibility() {
    {   // scene hidden, window visible: E1/E2 only (no E3); neither if nothing is watched
        Sim s;
        s.in.stageVisible = false;
        s.in.streamsWatched = 0;
        s.tick();
        CHECK(s.last.want.flags == 0);
        s.in.streamsWatched = 1;
        s.tick();
        CHECK(s.has(kPauseHiddenPresentation) && s.has(kThrottleHiddenTransfer) && !s.has(kQuietHiddenUi));
        CHECK(s.last.want.why == Why::StageHidden);
    }
    {   // unfocused but visible: nothing is done (visibility ≠ media activity)
        Sim s;
        s.in.window = WindowState::Unfocused;
        s.run(5);
        CHECK(s.last.want.flags == 0);
        s.in.streamsWatched = 2;
        s.run(5);
        CHECK(s.last.want.flags == 0);
    }
    {   // tray and minimise are equivalent
        for (WindowState w : {WindowState::Minimized, WindowState::Hidden}) {
            Sim s;
            s.in.window = w;
            s.in.streamsWatched = 1;
            s.tick();
            CHECK(s.has(kQuietHiddenUi) && s.has(kPauseHiddenPresentation));
            CHECK(s.last.want.why == Why::WindowHidden);
        }
    }
    {   // nothing watched + minimised: E3 only (no receiver for presentation/transfer)
        Sim s;
        s.in.window = WindowState::Minimized;
        s.tick();
        CHECK(s.last.want.flags == kQuietHiddenUi);
    }
}

static void testCost() {
    Sim s;
    s.in.streamsWatched = 2;
    const int N = 200000;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; ++i) { s.in.window = (i / 50 % 2) ? WindowState::Minimized : WindowState::Visible; s.tick(); }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / N;
    std::printf("step() ort %.3f µs, sizeof(State)=%zu\n", us, sizeof(State));
    CHECK(us < 10.0);
    CHECK(sizeof(State) < 16 * 1024);
}

int main() {
    testOffAndShadow();
    testVisibility();
    testCost();
    if (g_fail == 0) std::printf("ALL RESOURCE POLICY TESTS PASSED\n");
    else std::printf("%d FAILURES\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
