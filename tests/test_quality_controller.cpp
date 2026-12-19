// QualityController (iteration 15.2): faulty/sparse/stale feedback on a healthy network must NOT LOWER the target;
// on real capacity shortage it steps down in a controlled way and recovers fast when conditions improve. No Qt/FFmpeg needed.
#include "video/QualityController.h"

#include <cstdio>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("BAŞARISIZ %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace quality;

// Synthetic connection: capacity (kbps) and base delay; sent = target×0.97 (CBR)
struct Link {
    int capKbps = 1000000;
    int delayBaseMs = 5;
};

static Input makeInput(int64_t nowMs, int user, int sent, const std::vector<Sample>& s) {
    Input in;
    in.nowMs = nowMs;
    in.userKbps = user;
    in.sentKbps = sent;
    in.samples = s;
    return in;
}

// produce a viewer sample according to capKbps (loss+delay+reception drop when capacity is exceeded)
static Sample viewerOn(const Link& l, int sent, uint32_t id = 1) {
    Sample s;
    s.viewer = id;
    s.ageMs = 500;
    if (sent > l.capKbps) {
        s.rxKbps = l.capKbps;
        s.lossPermille = std::min(900, int(1000.0 * (sent - l.capKbps) / sent));
        s.rawPermille = s.lossPermille;
        s.queueDelayMs = 150;
    } else {
        s.rxKbps = sent;
        s.queueDelayMs = l.delayBaseMs;
    }
    return s;
}

int main() {
    // 1) healthy network, 40 Mbps: target unchanged for 90 s
    {
        Controller c;
        c.reset(40000);
        Link l;
        int64_t t = 0;
        for (int i = 0; i < 90; ++i, t += 1000) {
            const auto o = c.step(makeInput(t, 40000, 38800, {viewerOn(l, 38800)}));
            CHECK(o.targetKbps == 40000);
        }
    }
    // 2) FAKE signals on a healthy network (occasional loss/delay, sparse frames, pacer delay): does NOT DROP to 700 (required)
    {
        Controller c;
        c.reset(40000);
        int64_t t = 0;
        int minTarget = 40000;
        for (int i = 0; i < 180; ++i, t += 1000) {
            Sample s = viewerOn(Link{}, 38800);
            if (i % 7 == 3) s.lossPermille = 333;          // single loss event / sparse frame rate
            if (i % 5 == 1) s.queueDelayMs = 90;           // pacer delay behind a keyframe
            if (i % 11 == 6) { s.lossPermille = 120; s.queueDelayMs = 250; }   // single heavy sample
            const auto o = c.step(makeInput(t, 40000, 38800, {s}));
            minTarget = std::min(minTarget, o.targetKbps);
        }
        CHECK(minTarget == 40000);
    }
    // 2b) sustained delay but the viewer receives all that is sent (the sender's own pacer): no capacity evidence -> no cut
    {
        Controller c;
        c.reset(40000);
        int64_t t = 0;
        for (int i = 0; i < 60; ++i, t += 1000) {
            Sample s = viewerOn(Link{}, 38800);
            s.queueDelayMs = 90;
            const auto o = c.step(makeInput(t, 40000, 38800, {s}));
            CHECK(o.targetKbps == 40000);
        }
    }
    // 3) static screen: the encoder produces 3% of target, loss rate inflated -> no cut
    {
        Controller c;
        c.reset(40000);
        int64_t t = 0;
        for (int i = 0; i < 60; ++i, t += 1000) {
            Sample s;
            s.ageMs = 400;
            s.rxKbps = 1300;
            s.lossPermille = 333;
            s.queueDelayMs = 80;
            const auto o = c.step(makeInput(t, 40000, 1300, {s}));
            CHECK(o.targetKbps == 40000);
        }
    }
    // 4) real capacity shortage: 12 Mbps line, 40 Mbps target -> controlled steps down, settles near reception rate, floor 25% = 10 Mbps
    {
        Controller c;
        c.reset(40000);
        Link l;
        l.capKbps = 12000;
        int64_t t = 0;
        int target = 40000;
        int firstCutTick = -1;
        for (int i = 0; i < 40; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            const auto o = c.step(makeInput(t, 40000, sent, {viewerOn(l, sent)}));
            if (o.targetKbps < 40000 && firstCutTick < 0) firstCutTick = i;
            target = o.targetKbps;
        }
        CHECK(firstCutTick >= 1);                 // persistence: no cut on the first bad sample (2nd consecutive sample on severe collapse)
        CHECK(target >= 10000 && target <= 12500);   // settles on the soft floor / line capacity
    }
    // 4b) very low line (4 Mbps): if evidence persists at the soft floor it goes to the hard floor and fits capacity
    {
        Controller c;
        c.reset(40000);
        Link l;
        l.capKbps = 4000;
        int64_t t = 0;
        int target = 40000;
        for (int i = 0; i < 90; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            target = c.step(makeInput(t, 40000, sent, {viewerOn(l, sent)})).targetKbps;
        }
        CHECK(target < 5000 && target >= 700);
    }
    // 5) recovery: rises fast when bandwidth returns (jump + 15%/s), back to target within 30 s
    {
        Controller c;
        c.reset(40000);
        Link l;
        l.capKbps = 12000;
        int64_t t = 0;
        int target = 40000;
        for (int i = 0; i < 25; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            target = c.step(makeInput(t, 40000, sent, {viewerOn(l, sent)})).targetKbps;
        }
        CHECK(target < 20000);
        l.capKbps = 900000;   // line fixed
        int back = -1;
        for (int i = 0; i < 40; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            target = c.step(makeInput(t, 40000, sent, {viewerOn(l, sent)})).targetKbps;
            if (target == 40000 && back < 0) back = i;
        }
        CHECK(back >= 0 && back <= 25);
        // old rule: wait 6 s + 6%/s -> ~20 s from 12 to 40 Mbps + reset on every bad sample
    }
    // 6) Fixed mode: the target NEVER drops, the shortage is reported
    {
        Controller c;
        c.setMode(Mode::Fixed);
        c.reset(40000);
        Link l;
        l.capKbps = 5000;
        int64_t t = 0;
        bool insufficient = false;
        for (int i = 0; i < 60; ++i, t += 1000) {
            const auto o = c.step(makeInput(t, 40000, 38800, {viewerOn(l, 38800)}));
            CHECK(o.targetKbps == 40000);
            insufficient |= o.insufficient;
        }
        CHECK(insufficient);
    }
    // 7) one weak + one strong viewer: the target does not go below 50% of the user target; the weak viewer is flagged
    {
        Controller c;
        c.reset(40000);
        Link weak;
        weak.capKbps = 3000;
        int64_t t = 0;
        int target = 40000;
        int weakSeen = 0;
        for (int i = 0; i < 60; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            const auto o = c.step(makeInput(t, 40000, sent, {viewerOn(weak, sent, 1), viewerOn(Link{}, sent, 2)}));
            target = o.targetKbps;
            weakSeen = std::max(weakSeen, o.weakViewers);
        }
        CHECK(target >= 20000);
        CHECK(weakSeen == 1);
    }
    // 8) stale/invalid feedback is ignored
    {
        Controller c;
        c.reset(40000);
        int64_t t = 0;
        for (int i = 0; i < 30; ++i, t += 1000) {
            Sample s = viewerOn(Link{.capKbps = 1000}, 38800);
            s.ageMs = 4500;   // stale
            const auto o = c.step(makeInput(t, 40000, 38800, {s}));
            CHECK(o.targetKbps == 40000 && o.validViewers == 0);
        }
    }
    // 9) Balanced mode: old multiplicative behaviour (heavy loss -> ×0.70), +6% after 6 s
    {
        Controller c;
        c.setMode(Mode::Balanced);
        c.reset(20000);
        Sample s;
        s.ageMs = 100;
        s.lossPermille = 120;
        s.queueDelayMs = 300;
        s.rxKbps = 9000;
        auto o = c.step(makeInput(10000, 20000, 19000, {s}));
        CHECK(o.targetKbps == 14000);
        Sample ok;
        ok.ageMs = 100;
        ok.rxKbps = 14000;
        int64_t t = 10000;
        for (int i = 0; i < 6; ++i) { t += 1000; o = c.step(makeInput(t, 20000, 14000, {ok})); }
        CHECK(o.targetKbps == 14000);   // 6 s not elapsed
        t += 1500;
        o = c.step(makeInput(t, 20000, 14000, {ok}));
        CHECK(o.targetKbps > 14000);
    }

    // 10) random loss that does not depend on the rate: 10% is cut even though 90% arrives, never below the soft floor,
    //     3% is left alone, a clean link recovers, Fixed mode keeps the target
    {
        const auto lossy = [](int sent, int permille) {
            Sample s;
            s.viewer = 1;
            s.ageMs = 500;
            s.lossPermille = s.rawPermille = permille;
            s.rxKbps = sent * (1000 - permille) / 1000;
            s.queueDelayMs = 5;
            return s;
        };
        Controller c;
        c.reset(40000);
        int64_t t = 0;
        int target = 40000;
        for (int i = 0; i < 30; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            target = c.step(makeInput(t, 40000, sent, {lossy(sent, 30)})).targetKbps;
        }
        CHECK(target == 40000);
        Output o;
        for (int i = 0; i < 90; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            o = c.step(makeInput(t, 40000, sent, {lossy(sent, 100)}));
            target = o.targetKbps;
        }
        CHECK(target == 10000);
        CHECK(o.reason == Reason::NetworkLoss);
        for (int i = 0; i < 40; ++i, t += 1000) {
            const int sent = target * 97 / 100;
            target = c.step(makeInput(t, 40000, sent, {lossy(sent, 0)})).targetKbps;
        }
        CHECK(target == 40000);
        c.setMode(Mode::Fixed);
        for (int i = 0; i < 30; ++i, t += 1000) {
            o = c.step(makeInput(t, 40000, 38800, {lossy(38800, 100)}));
            CHECK(o.targetKbps == 40000);
        }
        CHECK(o.insufficient);
    }

    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL QUALITY CONTROLLER TESTS PASSED\n");
    return 0;
}
