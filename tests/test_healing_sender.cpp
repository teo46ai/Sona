// Self-Healing H4 + REAL StreamSender (synthetic GPU source, x264; does not touch the screen).
// Proofs: without a token a fatal encoder error ends the stream as today; with a token the encoder is reopened in place once,
// the stream continues and the encoded frame count really grows; the token is single use; start() resets the token.
#include <atomic>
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

static std::atomic<int> g_errors{0};

static bool startSender(StreamSender& s) {
    StreamSender::Config cfg;
    cfg.source = CaptureSource{};
    cfg.source.id = "synthetic:0:1280x720:motion:60";
    cfg.source.name = "sentetik";
    cfg.source.width = 1280;
    cfg.source.height = 720;
    cfg.targetHeight = 720;
    cfg.fps = 60;
    cfg.bitrateKbps = 8000;
    cfg.encoder = "x264";
    cfg.gpuEncode = false;
    std::string err;
    g_errors = 0;
    const bool ok = s.start(cfg, 7, [](const uint8_t*, size_t) {}, [](const std::string&) { ++g_errors; }, &err);
    if (!ok) std::printf("could not start the stream: %s\n", err.c_str());
    return ok;
}

static bool waitFor(const std::function<bool()>& f, int ms) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return f();
}

int main() {
    // 1) without token: a fatal error (12 in a row) ends the stream, onError is called — existing behaviour kept
    {
        StreamSender s;
        if (!startSender(s)) return 2;
        CHECK(waitFor([&] { return s.metrics().framesEncoded.get() > 5; }, 5000));
        s.injectEncodeErrorsForTesting(12);
        CHECK(waitFor([&] { return !s.running(); }, 5000));
        CHECK(g_errors.load() == 1);
        CHECK(s.fatalRecoveries() == 0);
        s.stop();
    }
    // 2) with token: reopened in place once, stream continues, encoded frames grow
    {
        StreamSender s;
        if (!startSender(s)) return 2;
        CHECK(waitFor([&] { return s.metrics().framesEncoded.get() > 5; }, 5000));
        s.grantFatalReopen();
        CHECK(s.fatalReopenTokens() == 1);
        const uint64_t reopens0 = s.metrics().encoderReopens.get();
        s.injectEncodeErrorsForTesting(12);
        CHECK(waitFor([&] { return s.fatalRecoveries() == 1; }, 5000));
        const uint64_t enc0 = s.metrics().framesEncoded.get();
        CHECK(waitFor([&] { return s.metrics().framesEncoded.get() > enc0 + 30; }, 5000));   // REAL progress
        CHECK(s.running() && g_errors.load() == 0);
        CHECK(s.fatalReopenTokens() == 0);
        CHECK(s.metrics().encoderReopens.get() == reopens0 + 1);
        // 3) the token is single use: a second fault ends the stream (no endless reopen loop)
        s.injectEncodeErrorsForTesting(12);
        CHECK(waitFor([&] { return !s.running(); }, 5000));
        CHECK(g_errors.load() == 1 && s.fatalRecoveries() == 1);
        s.stop();
    }
    // 4) start() resets the token and counters (per stream)
    {
        StreamSender s;
        s.grantFatalReopen();
        if (!startSender(s)) return 2;
        CHECK(s.fatalReopenTokens() == 0 && s.fatalRecoveries() == 0);
        s.stop();
    }
    // 5) HC-1: when a given token is taken back (mode left Active) a fatal error ends the stream as before
    {
        StreamSender s;
        if (!startSender(s)) return 2;
        CHECK(waitFor([&] { return s.metrics().framesEncoded.get() > 5; }, 5000));
        s.grantFatalReopen();
        s.revokeFatalReopen();
        CHECK(s.fatalReopenTokens() == 0);
        s.injectEncodeErrorsForTesting(12);
        CHECK(waitFor([&] { return !s.running(); }, 5000));
        CHECK(g_errors.load() == 1 && s.fatalRecoveries() == 0);
        s.stop();
    }
    if (g_fail) {
        std::printf("%d CHECKS FAILED\n", g_fail);
        return 1;
    }
    std::printf("ALL SELF-HEALING SENDER TESTS PASSED\n");
    return 0;
}
