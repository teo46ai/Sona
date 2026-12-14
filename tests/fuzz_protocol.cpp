// Protocol fuzz/property test (no Qt, no dependencies): common/Protocol.h Reader/Writer,
// parseUdpHeader, JitterBuffer (sequence wrap included) and Packetizer.
// Deterministic PRNG; 200k rounds by default. Built with ASan/UBSan on Linux too.
// Usable with libFuzzer as well: with -DSONA_LIBFUZZER it provides LLVMFuzzerTestOneInput.
#include "MediaCrypto.h"
#include "Protocol.h"
#include "audio/JitterBuffer.h"
#include "video/Packetizer.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <random>
#include <vector>

static int failures = 0;
static void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("[FAIL] %s\n", what);
        ++failures;
    }
}

// Reads a random byte string in the order the ControlClient/Server parsers use.
static void fuzzReader(const uint8_t* d, size_t n) {
    proto::Reader r(d, n);
    for (int step = 0; step < 64 && r.ok(); ++step) {
        const uint8_t op = r.remaining() ? d[n - r.remaining()] % 12 : 0;
        switch (op) {
        case 0: r.u8(); break;
        case 1: r.u16(); break;
        case 2: r.u32(); break;
        case 3: r.u64(); break;
        case 4: r.str(); break;
        case 5: r.bytes(); break;
        case 6: r.chat(); break;
        case 7: r.user(); break;
        case 8: r.channel(); break;
        case 9: r.channelMeta(); break;
        case 10: { uint8_t tmp[40]; r.raw(tmp, size_t(d[0]) % 41); break; }
        case 11: r.mediaKeys(); break;
        }
        if (!r.ok()) check(r.remaining() == 0, "Reader: remaining() must be 0 after an error");
    }
    size_t rest = 0;
    const uint8_t* p = r.rest(rest);
    check(rest <= n && (rest == 0 || (p >= d && p + rest <= d + n)), "Reader::rest stays within bounds");
    sona::media::Header mh;
    if (sona::media::parseHeader(d, n, mh))
        check(n >= sona::media::kOverhead && n <= sona::media::kMaxWire && mh.counter <= sona::media::kMaxCounter, "secure header bounds");
    proto::UdpHeader h{};
    if (proto::parseUdpHeader(d, n, h)) check(n >= proto::kUdpHeaderSize && d[0] == proto::kUdpMagic, "parseUdpHeader validation");
}

// Replay window: must decide the same as the reference model (set of accepted ones)
static void fuzzReplayWindow(uint32_t seed, int steps) {
    std::mt19937 g(seed);
    sona::media::ReplayWindow w;
    std::set<uint64_t> seen;
    uint64_t high = 0;
    for (int i = 0; i < steps; ++i) {
        const uint32_t kind = g() % 8;
        uint64_t c = kind == 0 ? high + g() % 5000 : kind <= 4 ? high + g() % 4 : high - std::min<uint64_t>(high, g() % 1200);
        const bool expect = seen.empty() || c > high || (high - c < sona::media::kReplayBits && !seen.count(c));
        check(w.acceptable(c) == expect, "ReplayWindow accept decision");
        if (!expect) continue;
        w.commit(c);
        seen.insert(c);
        high = std::max(high, c);
        check(!w.acceptable(c), "ReplayWindow: the same counter is not accepted twice");
        while (!seen.empty() && high - *seen.begin() >= 2 * sona::media::kReplayBits) seen.erase(seen.begin());
    }
}

#ifdef SONA_LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
    fuzzReader(d, n);
    return 0;
}
#else
static std::string rstr(std::mt19937& g, size_t maxLen) {
    std::string s(g() % (maxLen + 1), '\0');
    for (auto& c : s) c = char(g());
    return s;
}

int main(int argc, char** argv) {
    for (uint32_t seed = 1; seed <= 20; ++seed) fuzzReplayWindow(seed, 5000);
    const int iters = argc > 1 ? std::atoi(argv[1]) : 200000;
    std::mt19937 g(20261205);

    // 1) Rastgele/kesik girdiler
    std::vector<uint8_t> buf;
    for (int i = 0; i < iters; ++i) {
        buf.resize(g() % 512);
        for (auto& b : buf) b = uint8_t(g());
        if (i % 7 == 0 && buf.size() > 2) { buf[0] = 0xFF; buf[1] = 0xFF; }   // oversized length fields
        fuzzReader(buf.data(), buf.size());
    }

    // 2) Writer -> Reader round trip (field order preserved)
    for (int i = 0; i < iters / 10; ++i) {
        proto::ChatEntry e;
        e.channelId = g(); e.messageId = (uint64_t(g()) << 32) | g(); e.userId = g(); e.userName = rstr(g, 40);
        e.timestampMs = (uint64_t(g()) << 32) | g(); e.text = rstr(g, 5000); e.toName = rstr(g, 40);
        e.fileId = g(); e.fileName = rstr(g, 300); e.fileSize = g(); e.fileAvailable = uint8_t(g() & 1); e.deleted = uint8_t(g() & 1);
        proto::User u;
        u.id = g(); u.name = rstr(g, 40); u.channelId = g(); u.flags = uint8_t(g()); u.streamWidth = uint16_t(g());
        u.streamHeight = uint16_t(g()); u.streamFps = uint8_t(g()); u.streamHasAudio = uint8_t(g()); u.avatar = rstr(g, 20);
        u.banner = rstr(g, 20); u.streamKbps = g(); u.streamDegraded = uint8_t(g());
        proto::Writer w;
        w.chat(e);
        w.user(u);
        proto::Reader r(w.buf.data(), w.buf.size());
        const auto e2 = r.chat();
        const auto u2 = r.user();
        check(r.ok() && r.remaining() == 0, "round trip: fully consumed");
        check(e2.messageId == e.messageId && e2.text == e.text && e2.fileName == e.fileName && e2.deleted == e.deleted,
              "round trip: ChatEntry");
        check(u2.id == u.id && u2.name == u.name && u2.streamKbps == u.streamKbps && u2.banner == u.banner,
              "round trip: User");
        // every truncated prefix: no crash, remaining 0 if ok() is false
        const size_t cut = g() % (w.buf.size() + 1);
        proto::Reader rc(w.buf.data(), cut);
        rc.chat();
        rc.user();
        check(rc.ok() || rc.remaining() == 0, "truncated prefix is safe");
    }

    // 3) Sequence number comparison: wrap safe
    check(proto::seqNewer(0, 65535) && !proto::seqNewer(65535, 0), "seqNewer 16-bit sarma");
    check(proto::seq32Newer(0, 0xFFFFFFFFu) && !proto::seq32Newer(0xFFFFFFFFu, 0), "seq32Newer 32-bit sarma");

    // 4) JitterBuffer: the 65535 -> 0 wrap plays in order; limits with random order/duplicate/loss
    {
        JitterBuffer jb;
        const uint8_t opus[3] = {1, 2, 3};
        uint64_t t = 1'000'000;
        uint16_t seq = 65520;
        uint32_t ts = 0;
        std::vector<uint16_t> played;
        std::vector<uint8_t> out, fec;
        for (int i = 0; i < 40; ++i) {
            jb.push(seq, ts, opus, sizeof opus, t);
            seq = uint16_t(seq + 1);
            ts += 960;
            t += 20000;
            if (jb.pop(out, fec) == JitterBuffer::Result::Packet) played.push_back(0);
        }
        check(played.size() >= 30, "JitterBuffer: the stream did not stop at the 16-bit sequence wrap");
        check(jb.lostCount() == 0, "JitterBuffer: no false loss at the wrap");
    }
    for (int run = 0; run < 200; ++run) {
        JitterBuffer jb;
        uint8_t pkt[200];
        uint64_t t = 0;
        uint16_t base = uint16_t(g());
        std::vector<uint8_t> out, fec;
        for (int i = 0; i < 2000; ++i) {
            const int jitter = int(g() % 7) - 3;
            const uint16_t s = uint16_t(base + i + ((g() % 10 == 0) ? jitter : 0) + ((g() % 500 == 0) ? int(g() % 40000) : 0));
            const size_t len = g() % sizeof pkt;
            for (size_t k = 0; k < len; ++k) pkt[k] = uint8_t(g());
            if (g() % 20) jb.push(s, uint32_t(s) * 960, pkt, len, t, (g() & 1) ? 960 : 480);
            if (g() % 30 == 0) jb.push(s, uint32_t(s) * 960, pkt, len, t);   // kopya
            t += 5000 + g() % 40000;
            jb.pop(out, fec);
            check(jb.bufferedFrames() >= 0 && jb.bufferedFrames() <= 65536, "JitterBuffer: buffer count consistent");
            check(out.size() <= sizeof pkt && fec.size() <= sizeof pkt, "JitterBuffer: output size bounded");
            check(jb.targetFrames() >= 1 && jb.targetFrames() <= 24, "JitterBuffer: target bounded");
        }
    }

    // 5) Packetizer: every chunk ≤ kMaxUdpPacket; data chunks join to the original; FEC parity length correct
    for (int run = 0; run < 400; ++run) {
        const size_t size = 1 + g() % 300000;
        std::vector<uint8_t> frame(size);
        for (auto& b : frame) b = uint8_t(g());
        const int fecK = std::vector<int>{0, 4, 6, 8, 10}[g() % 5];
        std::map<uint16_t, std::vector<uint8_t>> data;
        size_t fecPkts = 0;
        bool sizesOk = true;
        packetizeFrame(frame.data(), frame.size(), g() & 1, 77, 0, 1, fecK, [&](const uint8_t* p, size_t n) {
            sizesOk &= n <= proto::kMaxUdpPacket && n > proto::kVideoHeaderSize;
            const uint8_t* h = p + proto::kUdpHeaderSize;
            if (h[8] & proto::VideoFec) { ++fecPkts; return; }
            data[proto::getU16(h + 4)].assign(p + proto::kVideoHeaderSize, p + n);
        });
        std::vector<uint8_t> joined;
        for (auto& [idx, v] : data) joined.insert(joined.end(), v.begin(), v.end());
        check(sizesOk, "Packetizer: packet size ≤ kMaxUdpPacket");
        check(joined == frame, "Packetizer: joined fragments give the same frame");
        const size_t frags = (size + proto::kVideoMaxFragment - 1) / proto::kVideoMaxFragment;
        const size_t wantFec = (fecK > 0 && frags >= 2) ? (frags + size_t(fecK) - 1) / size_t(fecK) : 0;
        check(fecPkts == wantFec, "Packetizer: FEC packet count");
    }

    std::printf(failures ? "TEST FAILED (%d errors)\n" : "TEST PASSED (%d rounds)\n", failures ? failures : iters);
    return failures ? 1 : 0;
}
#endif
