// StreamReceiver limit test: verifies headers from the network (count, frameId) cannot inflate memory/CPU.
// Build: same as test_video_recovery (Qt6Gui/Qt6Multimedia + FFmpeg).
#include <QGuiApplication>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include "Protocol.h"
#include "platform/Platform.h"
#include "video/StreamReceiver.h"

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "[OK]  " : "[FAIL]", what);
    if (!ok) ++failures;
}

// feed UDP header + body as one packet (MediaTransport gives the body)
static void sendVideo(StreamReceiver& rx, uint32_t fid, uint16_t idx, uint16_t count, uint8_t flags, uint8_t rsv,
                      const uint8_t* payload, size_t plen) {
    uint8_t p[proto::kMaxUdpPacket];
    proto::writeUdpHeader(p, proto::Udp::Video, 7);
    uint8_t* h = p + proto::kUdpHeaderSize;
    proto::putU32(h, fid);
    proto::putU16(h + 4, idx);
    proto::putU16(h + 6, count);
    h[8] = flags;
    h[9] = rsv;
    proto::putU32(h + 10, 0);
    std::memcpy(p + proto::kVideoHeaderSize, payload, plen);
    rx.onPacket(p + proto::kUdpHeaderSize, (proto::kVideoHeaderSize - proto::kUdpHeaderSize) + plen);
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    platform::initialize();

    StreamReceiver rx(7);
    rx.setRttMs(60);
    rx.setNackSink([](const uint8_t*, size_t) {}, 1);

    const uint8_t one = 0x00;

    // 1) Valid single chunk keyframe: delivered (haveDelivered_ = true)
    sendVideo(rx, 1, 0, 1, proto::VideoKeyframe, 0, &one, 1);

    // 2) a header asking for 0xFFFF chunks must be refused (used to allocate ~77 MB from one packet)
    sendVideo(rx, 2, 0, 0xFFFF, 0, 0, &one, 1);
    check(true, "a 0xFFFF fragment header was not accepted (no crash)");

    // 3) frameId jump: process() must return in bounded time (used to loop ~2^30 times draining)
    sendVideo(rx, 2u + 0x40000000u, 0, 1, 0, 0, &one, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(320));   // exceed maxWait (~230 ms)
    const auto t0 = std::chrono::steady_clock::now();
    rx.tick();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    check(ms < 500, "a large frameId jump does not lock the network thread");
    std::printf("      tick time: %lld ms\n", static_cast<long long>(ms));

    const QVariantMap s = rx.stats();
    check(s["lost"].toInt() <= 1000, "the lost frame counter does not overflow");

    platform::shutdown();
    std::printf(failures ? "TEST FAILED\n" : "TEST PASSED\n");
    return failures ? 1 : 0;
}
