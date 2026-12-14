// Audio path test: Opus encode -> network simulation (jitter + loss + reordering)
// -> JitterBuffer -> Opus decode (FEC / PLC). Measures output continuity and delay.
//   g++ -std=c++20 -O2 -I../common -I../client/src test_audio_pipeline.cpp ../client/src/audio/JitterBuffer.cpp -lopus
#include "audio/JitterBuffer.h"
#include "Protocol.h"
#include "Sha256.h"

#include <opus/opus.h>

#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <vector>

// Optional network profile (defaults are the CTest scenario, unchanged):
//   test_audio_pipeline [loss_% =8] [jitter_sigma_ms =12] [base_delay_ms =40] [dup_% =0]
// The matrix script (scripts/bench-recovery.py) measures with different profiles.
int main(int argc, char** argv) {
    const double lossPct = argc > 1 ? std::atof(argv[1]) : 8.0;
    const double jitSigma = argc > 2 ? std::atof(argv[2]) : 12.0;
    const double baseMs = argc > 3 ? std::atof(argv[3]) : 40.0;
    const double dupPct = argc > 4 ? std::atof(argv[4]) : 0.0;
    const bool customProfile = argc > 1;
    int err = 0;
    OpusEncoder* enc = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &err);
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(64000));
    opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(10));
    OpusDecoder* dec = opus_decoder_create(48000, 2, &err);

    std::mt19937 rng(42);
    std::normal_distribution<double> jitter(0.0, jitSigma); // ms
    std::uniform_real_distribution<double> uni(0, 1);

    // 10 saniye 440 Hz ton
    const int frames = 500;
    std::multimap<double, std::vector<uint8_t>> inflight; // arrival time (ms) -> packet
    int sent = 0, dropped = 0;
    for (int f = 0; f < frames; ++f) {
        float pcm[960];
        for (int i = 0; i < 960; ++i) pcm[i] = 0.3f * std::sin(2 * M_PI * 440 * (f * 960 + i) / 48000.0);
        uint8_t out[1500];
        const int n = opus_encode_float(enc, pcm, 960, out + 6, 1400);
        proto::putU16(out, uint16_t(f));
        proto::putU32(out + 2, uint32_t(f * 960));
        ++sent;
        if (uni(rng) < lossPct / 100.0) { ++dropped; continue; }   // loss (default 8%)
        double arrival = f * 20.0 + baseMs + std::fabs(jitter(rng)); // base delay (default 40 ms)
        if (uni(rng) < 0.02) arrival += 60;                        // occasional large delay
        inflight.emplace(arrival, std::vector<uint8_t>(out, out + 6 + n));
        if (dupPct > 0 && uni(rng) < dupPct / 100.0)              // duplicate (only when asked: the default sequence must not change)
            inflight.emplace(arrival + 1.0 + uni(rng) * 30.0, std::vector<uint8_t>(out, out + 6 + n));
    }

    JitterBuffer jb;
    int played = 0, lostPlc = 0, fecUsed = 0, empty = 0, decodedSamples = 0;
    int outFrames = 0;   // output frame in the stream interval (packet + FEC + PLC)
    std::vector<uint8_t> pkt, fec;
    float pcmOut[5760 * 2];
    bool started = false;
    int firstPlayMs = -1;
    auto it = inflight.begin();
    for (int tMs = 0; tMs < frames * 20 + 400; tMs += 20) {
        while (it != inflight.end() && it->first <= tMs) {
            const auto& p = it->second;
            jb.push(proto::getU16(p.data()), proto::getU32(p.data() + 2), p.data() + 6, p.size() - 6,
                    uint64_t(it->first * 1000));
            ++it;
        }
        const auto r = jb.pop(pkt, fec);
        int n = 0;
        if (r == JitterBuffer::Result::Packet) {
            n = opus_decode_float(dec, pkt.data(), int(pkt.size()), pcmOut, 5760, 0);
            ++played;
            if (!started) { started = true; firstPlayMs = tMs; }
        } else if (r == JitterBuffer::Result::Lost) {
            if (!fec.empty()) { n = opus_decode_float(dec, fec.data(), int(fec.size()), pcmOut, 960, 1); ++fecUsed; }
            else { n = opus_decode_float(dec, nullptr, 0, pcmOut, 960, 0); ++lostPlc; }
        } else if (started) {
            ++empty;
        }
        // Continuity counts only the stream interval: PLC frames after the last packet (the loop
        // does 20 more pops after the stream ends) are not in the denominator, so not in the numerator either (used to be >100%).
        if (n > 0 && outFrames < frames) {
            decodedSamples += n;
            ++outFrames;
        }
    }

    std::printf("sent=%d  lost in network=%d (%.1f%%)\n", sent, dropped, 100.0 * dropped / sent);
    std::printf("played=%d  recovered with FEC=%d  PLC=%d  underrun=%d\n", played, fecUsed, lostPlc, empty);
    std::printf("first playback: %d ms (playout delay), target buffer: %d frames, jitter estimate: %.1f ms\n",
                firstPlayMs, jb.targetFrames(), jb.jitterMs());
    const double continuity = 100.0 * decodedSamples / (frames * 960.0);
    const double realRatio = 100.0 * played / sent;   // played with a real packet (FEC/PLC excluded)
    std::printf("output continuity: %.1f%% (real packets %.1f%%, FEC %d, PLC %d)\n", continuity, realRatio, fecUsed,
                lostPlc);

    // authentication proof: known SHA-256 test vector
    const auto d = proto::Sha256::hash("abc", 3);
    const bool shaOk = d[0] == 0xba && d[1] == 0x78 && d[31] == 0xad;
    std::printf("SHA-256 test vector: %s\n", shaOk ? "OK" : "HATALI");

    opus_encoder_destroy(enc);
    opus_decoder_destroy(dec);
    std::printf("METRIK ses kayip=%.1f jitter=%.1f taban=%.0f kopya=%.1f sureklilik=%.2f gercek_oran=%.2f fec=%d plc=%d bosluk=%d ilk_calma_ms=%d hedef_cerceve=%d\n",
                lossPct, jitSigma, baseMs, dupPct, continuity, realRatio, fecUsed, lostPlc, empty, firstPlayMs, jb.targetFrames());
    // A custom profile is measurement only: the pass criterion applies to the default (CTest) scenario.
    const bool ok = customProfile ? shaOk : (continuity > 97.0 && shaOk && (fecUsed + lostPlc) >= dropped - 2);
    std::printf("%s\n", ok ? "TEST PASSED" : "TEST FAILED");
    return ok ? 0 : 1;
}
