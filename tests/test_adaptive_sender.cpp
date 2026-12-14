// Adaptive Engine ceiling + real StreamSender::adaptTick (synthetic GPU source, x264; does not touch the screen).
// Proofs: the ceiling does not exceed the user target, the network algorithm works unchanged within the ceiling, the FPS ceiling uses the existing
// encoder reopen path, a new stream/stop clears the ceiling.
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "video/StreamSender.h"

static int g_fail = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            std::printf("FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

static bool startSender(StreamSender& s, int kbps, int fps) {
    StreamSender::Config cfg;
    cfg.source = CaptureSource{};
    cfg.source.id = "synthetic:0:1920x1080:motion:60";
    cfg.source.name = "sentetik";
    cfg.source.width = 1920;
    cfg.source.height = 1080;
    cfg.targetHeight = 1080;
    cfg.fps = fps;
    cfg.bitrateKbps = kbps;
    cfg.encoder = "x264";
    cfg.gpuEncode = false;
    std::string err;
    const bool ok = s.start(cfg, 7, [](const uint8_t*, size_t) {}, [](const std::string& e) { std::printf("ERROR: %s\n", e.c_str()); }, &err);
    if (!ok) std::printf("could not start the stream: %s\n", err.c_str());
    return ok;
}

static bool waitFor(const std::function<bool()>& f, int ms) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return f();
}

int main() {
    StreamSender s;
    // This test checks the interaction of the Adaptive Engine ceiling with the OLD network algorithm (Balanced: ×0.70 on a single sample);
    // the Quality First controller is tested separately in tests/test_quality_controller.cpp.
    s.setQualityMode(2);
    if (!startSender(s, 20000, 60)) return 2;
    CHECK(s.quality().kbps == 20000 && s.quality().fps == 60 && !s.quality().policyLimited);

    // 1) behaviour unchanged without a ceiling: clean feedback
    s.onViewerFeedback(1, 0, 20000, 0, 0);
    s.adaptTick();
    CHECK(s.quality().kbps == 20000 && s.quality().ceilKbps == 0);

    // 2) bitrate ceiling: applied at once, does not exceed the user target
    s.setPolicyCeiling(14000, 0);
    s.onViewerFeedback(1, 0, 14000, 0, 0);
    CHECK(s.adaptTick());
    CHECK(s.quality().kbps == 14000 && s.quality().policyLimited && s.quality().fps == 60);
    s.setPolicyCeiling(90000, 0);   // a ceiling above the target
    s.adaptTick();
    CHECK(s.quality().kbps <= 20000);
    s.setPolicyCeiling(100, 0);     // the 700 kbps floor of the network algorithm
    s.adaptTick();
    CHECK(s.quality().kbps == 700);

    // 3) the network algorithm works within the ceiling: heavy loss still pulls the target below the ceiling
    s.stop();
    if (!startSender(s, 20000, 60)) return 2;
    s.setPolicyCeiling(14000, 0);
    s.adaptTick();
    CHECK(s.quality().kbps == 14000);   // the ceiling only lowers; it does not raise a target already down to 700 (that is the network algorithm's job)
    s.onViewerFeedback(1, 120, 9000, 150, 300);
    s.adaptTick();
    CHECK(s.quality().kbps < 14000);       // hard drop (×0.70) below ceil
    CHECK(s.quality().kbps <= 14000 * 7 / 10 + 1);

    // 4) when the ceiling is removed (0) the network algorithm sets the limit itself; the ceiling does not force a raise
    s.setPolicyCeiling(0, 0);
    const int before = s.quality().kbps;
    s.onViewerFeedback(1, 120, 9000, 150, 300);
    s.adaptTick();
    CHECK(s.quality().kbps <= before && !s.quality().policyLimited);

    // 5) FPS ceiling: existing encoder reopen + IDR path
    s.stop();
    if (!startSender(s, 20000, 60)) return 2;
    CHECK(waitFor([&] { return s.metrics().framesEncoded.get() > 5; }, 5000));
    // an unapplied FPS/bitrate change left from the previous stream is not carried to the new one (start() clears):
    // the new stream reopens only by its own decision
    CHECK(s.metrics().encoderReopens.get() == 0);
    const uint64_t reopen0 = s.metrics().encoderReopens.get();
    s.setPolicyCeiling(14000, 30);
    s.onViewerFeedback(1, 0, 14000, 0, 0);
    CHECK(s.adaptTick());
    CHECK(s.quality().fps == 30 && s.quality().ceilFps == 30);
    CHECK(waitFor([&] { return s.metrics().encoderReopens.get() > reopen0; }, 5000));
    // when the ceiling is removed FPS returns if the network target allows (14000 kbps > fpsUp 6000)
    s.setPolicyCeiling(0, 0);
    s.onViewerFeedback(1, 0, 14000, 0, 0);
    s.adaptTick();
    CHECK(s.quality().fps == 60 && !s.quality().policyLimited);
    CHECK(waitFor([&] { return s.metrics().encoderReopens.get() > reopen0 + 1; }, 5000));

    // 6) a new stream and stop clear the ceiling (the old decision is void)
    s.setPolicyCeiling(8000, 30);
    CHECK(s.quality().policyLimited);
    s.stop();
    CHECK(!s.quality().policyLimited);
    s.setPolicyCeiling(8000, 30);
    if (!startSender(s, 12000, 60)) return 2;
    CHECK(s.quality().ceilKbps == 0 && s.quality().ceilFps == 0 && s.quality().kbps == 12000);
    s.stop();

    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL ADAPTIVE SENDER TESTS PASSED\n");
    return 0;
}
