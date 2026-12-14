// Screen-share highlight: geometry, fade, cleanup and the capture-exclusion rule, with a fake surface.
// No window is created and nothing is captured.
#include "platform/ShareHighlight.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <cstdio>

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++fails; } } while (0)

struct Log {
    int created = 0, destroyed = 0, excludeCalls = 0, dpi = 96;
    bool live = false, canExclude = true, canCreate = true;
    double opacity = 0;
    std::array<QRect, 4> strips;
};
struct Fake : ShareHighlight::Surface {
    Log& l;
    explicit Fake(Log& log) : l(log) {}
    int dpi(const QRect&) override { return l.dpi; }
    bool create(const std::array<QRect, 4>& s) override {
        if (!l.canCreate) return false;
        l.strips = s;
        l.live = true;
        ++l.created;
        return true;
    }
    bool excludeFromCapture() override { ++l.excludeCalls; return l.canExclude; }
    void show(double o) override { l.opacity = o; }
    void destroy() override { l.live = false; ++l.destroyed; }
};

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    // geometry: inner bounds, negative coordinates, DPI scaling
    CHECK(ShareHighlight::thickness(96) == 3 && ShareHighlight::thickness(144) == 4 && ShareHighlight::thickness(192) == 5);
    const QRect left(-1920, -200, 1920, 1080);
    const auto s = ShareHighlight::strips(left, 3);
    for (const QRect& r : s) CHECK(left.contains(r));
    CHECK(s[0] == QRect(-1920, -200, 1920, 3) && s[1] == QRect(-1920, 877, 1920, 3));
    CHECK(s[2] == QRect(-1920, -197, 3, 1074) && s[3] == QRect(-3, -197, 3, 1074));
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j) CHECK(!s[i].intersects(s[j]));
    // fade curve
    CHECK(ShareHighlight::opacityAt(0) == 1.0 && ShareHighlight::opacityAt(ShareHighlight::kHoldMs) == 1.0);
    CHECK(ShareHighlight::opacityAt(ShareHighlight::kHoldMs + ShareHighlight::kFadeMs / 2) == 0.5);
    CHECK(ShareHighlight::opacityAt(ShareHighlight::kHoldMs + ShareHighlight::kFadeMs) == 0.0);
    // monitor target
    ShareHighlight::Target t;
    CHECK(ShareHighlight::targetFor("dxgi:0:1", left, t) && t.bounds == left && t.capturedByDesktop);
    CHECK(!ShareHighlight::targetFor("dxgi:0:0", QRect(), t));
    CHECK(!ShareHighlight::targetFor("win:0x0", left, t));

    Log log;
    {
        ShareHighlight h(nullptr, std::make_unique<Fake>(log));
        log.dpi = 144;
        CHECK(h.start({left, true}) && h.active() && log.excludeCalls == 1 && log.opacity == 1.0);
        CHECK(log.strips[0].height() == 4);
        h.step(ShareHighlight::kHoldMs + 450);
        CHECK(log.opacity == 0.5 && log.live);
        h.step(ShareHighlight::kHoldMs + ShareHighlight::kFadeMs);
        CHECK(!h.active() && !log.live);
        // source change replaces the previous frame; cancel removes it at once
        CHECK(h.start({left, true}) && h.start({QRect(0, 0, 800, 600), false}));
        CHECK(log.created == 3 && log.destroyed == 2 && log.excludeCalls == 2);   // window capture needs no exclusion
        h.cancel();
        h.cancel();
        CHECK(!log.live && log.destroyed == 3);
        // exclusion cannot be verified: a monitor share shows nothing
        log.canExclude = false;
        CHECK(!h.start({left, true}) && !h.active() && !log.live);
        CHECK(h.start({left, false}));
        h.cancel();
        log.canCreate = false;
        CHECK(!h.start({left, false}) && !h.active());
        log.canCreate = true;
        CHECK(!h.start({QRect(0, 0, 4, 4), false}));
        // the real timer ends it without any further calls
        CHECK(h.start({left, false}));
        QElapsedTimer clock;
        clock.start();
        while (h.active() && clock.elapsed() < 6000) app.processEvents(QEventLoop::WaitForMoreEvents, 100);
        CHECK(!h.active() && !log.live && clock.elapsed() >= 2600);
        CHECK(h.start({left, false}));
    }
    CHECK(!log.live);   // destruction cleans up
    std::printf(fails ? "TEST FAILED (%d)\n" : "TEST PASSED\n", fails);
    return fails ? 1 : 0;
}
