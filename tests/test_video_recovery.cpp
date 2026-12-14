// Video loss recovery test: real H.264 (libx264) → packetizer (+FEC) → lossy/delayed network
// → StreamReceiver (FEC + NACK + ordered delivery). NACKs are answered from a fake "server cache".
// Use: test_video_recovery <loss_percent> <fecK> <one_way_delay_ms> [jitter_ms=4] [dup_%=0] [seed=1234]
//           [rtx_slots=0 (unlimited)]
#include <QGuiApplication>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "Protocol.h"
#include "platform/Platform.h"
#include "video/Packetizer.h"
#include "video/StreamReceiver.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    const double lossPct = argc > 1 ? atof(argv[1]) : 5.0;
    const int fecK = argc > 2 ? atoi(argv[2]) : 10;
    const int owdMs = argc > 3 ? atoi(argv[3]) : 20;
    const int frames = 300, fps = 30, W = 640, H = 360;

    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) { std::puts("no libx264"); return 2; }
    AVCodecContext* enc = avcodec_alloc_context3(codec);
    enc->width = W; enc->height = H; enc->time_base = {1, fps}; enc->framerate = {fps, 1};
    enc->pix_fmt = AV_PIX_FMT_YUV420P; enc->bit_rate = 2'000'000; enc->gop_size = fps * 10; enc->max_b_frames = 0;
    av_opt_set(enc->priv_data, "preset", "veryfast", 0);
    av_opt_set(enc->priv_data, "tune", "zerolatency", 0);
    if (avcodec_open2(enc, codec, nullptr) < 0) return 2;
    AVFrame* f = av_frame_alloc();
    f->format = enc->pix_fmt; f->width = W; f->height = H;
    av_frame_get_buffer(f, 0);
    AVPacket* pkt = av_packet_alloc();

    StreamReceiver rx(7);
    std::atomic<bool> wantKey{false};
    std::atomic<int> keyReq{0};
    QObject::connect(&rx, &StreamReceiver::keyframeNeeded, [&](quint32) { wantKey = true; ++keyReq; });
    rx.setRttMs(owdMs * 2);

    // network simulation
    std::mutex m;
    std::multimap<Clock::time_point, std::vector<uint8_t>> toViewer;   // izleyiciye varacaklar
    std::map<uint64_t, std::vector<uint8_t>> cache;                     // server RTX cache
    // [7] cache slot count (0 = unlimited): like the server RtxCache ring the oldest data packet drops.
    //     Slot count / data packet rate = the time the cache covers (on the server 2048 slots at 40 Mbps ≈ 0.39 s).
    const size_t cacheSlots = argc > 7 ? size_t(std::atoi(argv[7])) : 0;
    std::deque<uint64_t> cacheOrder;
    // [6] seed of the loss sequence (=1234: same sequence as old measurements)
    std::mt19937 rng(argc > 6 ? unsigned(std::atoi(argv[6])) : 1234u);
    std::uniform_real_distribution<double> U(0, 100);
    // Optional: [4] jitter upper bound ms (=4), [5] duplicate % (=0)
    const int jitMax = argc > 4 ? std::atoi(argv[4]) : 4;
    const double dupPct = argc > 5 ? std::atof(argv[5]) : 0.0;
    std::uniform_int_distribution<int> jitter(0, std::max(0, jitMax));
    int sent = 0, dropped = 0;
    auto netSend = [&](const uint8_t* p, size_t n, bool rtx) {
        std::lock_guard lk(m);
        ++sent;
        if (U(rng) < lossPct) { ++dropped; return; }
        toViewer.emplace(Clock::now() + std::chrono::milliseconds(owdMs + jitter(rng)), std::vector<uint8_t>(p, p + n));
        if (dupPct > 0 && U(rng) < dupPct)   // draw only when asked: the default sequence must not change
            toViewer.emplace(Clock::now() + std::chrono::milliseconds(owdMs + jitter(rng) + 3), std::vector<uint8_t>(p, p + n));
        (void)rtx;
    };
    rx.setNackSink([&](const uint8_t* p, size_t n) {
        // viewer -> server (may be lost in that direction too), the server answers from the cache
        if (U(rng) < lossPct) return;
        const uint8_t* b = p + proto::kUdpHeaderSize;
        const uint32_t frame = proto::getU32(b + 4);
        const uint16_t cnt = proto::getU16(b + 8);
        std::vector<std::vector<uint8_t>> resend;
        {
            std::lock_guard lk(m);
            for (uint16_t i = 0; i < cnt; ++i) {
                const uint16_t idx = proto::getU16(b + 10 + i * 2);
                for (auto it = cache.lower_bound(uint64_t(frame) << 16); it != cache.end() && (it->first >> 16) == frame; ++it)
                    if (idx == 0xFFFF || (it->first & 0xFFFF) == idx) resend.push_back(it->second);
            }
        }
        std::thread([&, resend] {
            std::this_thread::sleep_for(std::chrono::milliseconds(owdMs));   // NACK arrives at the server
            for (auto r : resend) {
                r[proto::kUdpHeaderSize + 8] |= proto::VideoRetransmit;
                netSend(r.data(), r.size(), true);
            }
        }).detach();
    }, 99);

    std::atomic<bool> running{true};
    std::thread viewer([&] {
        while (running) {
            std::vector<std::vector<uint8_t>> due;
            {
                std::lock_guard lk(m);
                const auto now = Clock::now();
                while (!toViewer.empty() && toViewer.begin()->first <= now) {
                    due.push_back(std::move(toViewer.begin()->second));
                    toViewer.erase(toViewer.begin());
                }
            }
            for (auto& d : due) rx.onPacket(d.data() + proto::kUdpHeaderSize, d.size() - proto::kUdpHeaderSize);
            rx.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });

    int keys = 0;
    std::thread sender([&] {
        auto next = Clock::now();
        for (int i = 0; i < frames; ++i) {
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) f->data[0][y * f->linesize[0] + x] = uint8_t((x + y + i * 4) & 0xFF);
            for (int y = 0; y < H / 2; ++y)
                for (int x = 0; x < W / 2; ++x) {
                    f->data[1][y * f->linesize[1] + x] = uint8_t(128 + ((x * 3 + i) & 31));
                    f->data[2][y * f->linesize[2] + x] = uint8_t(128 - ((y * 2 + i) & 31));
                }
            f->pts = i;
            f->pict_type = wantKey.exchange(false) ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
            avcodec_send_frame(enc, f);
            while (avcodec_receive_packet(enc, pkt) == 0) {
                const bool key = pkt->flags & AV_PKT_FLAG_KEY;
                keys += key;
                const uint32_t fid = uint32_t(i + 1);
                packetizeFrame(pkt->data, size_t(pkt->size), key, fid, uint32_t(platform::monotonicUs() / 1000), 7,
                               key ? (fecK ? std::min(fecK, 8) : 10) : fecK, [&](const uint8_t* p, size_t n) {
                                   const uint8_t* h = p + proto::kUdpHeaderSize;
                                   if (!(h[8] & proto::VideoFec)) {
                                       std::lock_guard lk(m);
                                       const uint64_t ck = (uint64_t(fid) << 16) | proto::getU16(h + 4);
                                       cache[ck] = std::vector<uint8_t>(p, p + n);
                                       if (cacheSlots) {
                                           cacheOrder.push_back(ck);
                                           while (cacheOrder.size() > cacheSlots) {
                                               cache.erase(cacheOrder.front());
                                               cacheOrder.pop_front();
                                           }
                                       }
                                   }
                                   netSend(p, n, false);
                               });
                av_packet_unref(pkt);
            }
            next += std::chrono::milliseconds(1000 / fps);
            std::this_thread::sleep_until(next);
        }
    });

    QTimer::singleShot(frames * 1000 / fps + 1500, &app, [&] {
        running = false;
        sender.join();
        viewer.join();
        const QVariantMap s = rx.stats();
        std::printf("loss %%%.1f  fecK=%d  one way %d ms | sent %d packets, dropped %d (%.1f%%)\n", lossPct, fecK, owdMs,
                    sent, dropped, sent ? 100.0 * dropped / sent : 0.0);
        std::printf("  frame loss: %d   keyframe requests: %d (keyframes encoded %d)\n", s["lost"].toInt(),
                    keyReq.load(), keys);
        std::printf("  recovered with FEC: %d   NACK: %d   retransmissions received: %d\n", s["fecRecovered"].toInt(),
                    s["nacks"].toInt(), s["retransmitted"].toInt());
        int loss = 0, kbps = 0, raw = 0, qd = 0;
        rx.feedbackSample(loss, kbps, raw, qd);
        std::printf("  feedback: permanent loss ‰%d, raw loss ‰%d, queue delay %d ms\n", loss, raw, qd);
        const auto& vm = rx.metrics();
        // not shown: undecoded frames (permanent loss + full frames dropped while waiting for a keyframe)
        const int notShown = frames - int(vm.framesDecoded.v.load());
        std::printf("METRIK video kayip=%.1f owd=%d jitter=%d kopya=%.1f fecK=%d kare=%d kare_kaybi=%d anahtar_istek=%d "
                    "fec=%d nack=%d rtx=%d kalici_kayip_permil=%d gosterilmeyen=%d\n",
                    lossPct, owdMs, jitMax, dupPct, fecK, frames, s["lost"].toInt(), keyReq.load(),
                    s["fecRecovered"].toInt(), s["nacks"].toInt(), s["retransmitted"].toInt(), loss, notShown);
        const auto nr = vm.nackRecoverUs.summary();
        std::printf("TANI video zaman_asimi=%llu bosluk=%llu anahtara_atla=%llu kuyruk_dolu=%llu anahtar_bekle=%llu "
                    "gec_parca=%llu gec_rtx=%llu nack_tur1=%llu nack_tur2=%llu nack_tur3=%llu nack_kurtarma_p50_ms=%.0f "
                    "nack_kurtarma_max_ms=%.0f\n",
                    (unsigned long long)vm.dropTimeout.v.load(), (unsigned long long)vm.dropGap.v.load(),
                    (unsigned long long)vm.dropJumpToKey.v.load(), (unsigned long long)vm.dropQueueFull.v.load(),
                    (unsigned long long)vm.discardWaitKey.v.load(), (unsigned long long)vm.lateFragments.v.load(),
                    (unsigned long long)vm.lateRtx.v.load(), (unsigned long long)vm.nackRound1.v.load(),
                    (unsigned long long)vm.nackRound2.v.load(), (unsigned long long)vm.nackRound3.v.load(),
                    nr.p50 / 1000.0, nr.max / 1000.0);
        app.quit();
    });
    const int r = app.exec();
    av_packet_free(&pkt);
    av_frame_free(&f);
    avcodec_free_context(&enc);
    return r;
}
