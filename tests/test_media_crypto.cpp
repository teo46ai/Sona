// UDP media protection: known answer vectors (CNG/OpenSSL/Python same bytes) and negative cases.
// NOT a proof of cryptographic security; it catches integration errors.
#include "MediaCrypto.h"

#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using namespace sona;
using Bytes = std::vector<uint8_t>;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("HATA %s:%d  %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static Bytes hex(const std::string& s)
{
    auto v = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    Bytes b;
    for (size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(static_cast<uint8_t>(v(s[i]) * 16 + v(s[i + 1])));
    return b;
}

// McGrew-Viega GCM specification, AES-256 cases 13, 14, 16
static void kat(const char* k, const char* iv, const char* pt, const char* aad, const char* ct, const char* tag)
{
    const Bytes key = hex(k), nonce = hex(iv), plain = hex(pt), a = hex(aad);
    Bytes expect = hex(ct);
    const Bytes t = hex(tag);
    expect.insert(expect.end(), t.begin(), t.end());
    auto aead = crypto::Aead::create(key.data());
    CHECK(aead);
    if (!aead) return;
    Bytes out(plain.size() + crypto::kTagSize);
    CHECK(aead->seal(nonce.data(), a.data(), a.size(), plain.data(), plain.size(), out.data()));
    CHECK(out == expect);
    Bytes back(plain.size() + 1);
    CHECK(aead->open(nonce.data(), a.data(), a.size(), expect.data(), expect.size(), back.data()));
    back.resize(plain.size());
    CHECK(back == plain);
    Bytes bad = expect;
    bad.back() ^= 1;
    Bytes scratch(plain.size() + 1);
    CHECK(!aead->open(nonce.data(), a.data(), a.size(), bad.data(), bad.size(), scratch.data()));
}

struct Pair {
    uint8_t key[32];
    uint8_t iv[12];
    Pair() { for (int i = 0; i < 32; ++i) key[i] = uint8_t(i); for (int i = 0; i < 12; ++i) iv[i] = uint8_t(100 + i); }
};

static Bytes sealOne(media::Sealer& s, const std::string& text)
{
    Bytes w(text.size() + media::kOverhead);
    const size_t n = s.seal(reinterpret_cast<const uint8_t*>(text.data()), text.size(), w.data());
    w.resize(n);
    return w;
}

static int openOne(media::Opener& o, const Bytes& w, bool* newest = nullptr)
{
    uint8_t out[media::kMaxWire];
    return o.open(w.data(), w.size(), out, newest);
}

int main()
{
    const char* z32 = "0000000000000000000000000000000000000000000000000000000000000000";
    const char* z12 = "000000000000000000000000";
    kat(z32, z12, "", "", "", "530f8afbc74536b9a963b4f1c4cb738b");
    kat(z32, z12, "00000000000000000000000000000000", "", "cea7403d4d606b6e074ec5d3baf39d18",
        "d0d1c8a799996bf0265b98b5d48ab919");
    kat("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
        "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39",
        "feedfacedeadbeeffeedfacedeadbeefabaddad2",
        "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662",
        "76fc6ece0f4e1768cddf8853bb2d551b");

    Pair p;
    // Fixed packet vector (produced with Python `cryptography`)
    {
        auto s = media::Sealer::create(p.key, p.iv, 0xDEADBEEF, 3);
        CHECK(s);
        s->setCounterForTest(0x0102030405ULL);
        CHECK(sealOne(*s, "sona-v5-medya-vektoru")
              == hex("a803efbeadde05040302010047f132102776674022f7a5152cfcf2cdcd600b13f6ea3d21334ad883489f2607b4b299b76e"));
    }

    auto s = media::Sealer::create(p.key, p.iv, 42, 1);
    auto o = media::Opener::create(p.key, p.iv, 42, 1);
    CHECK(s && o);

    // Round trip, counter increase, replay
    const Bytes a = sealOne(*s, "bir"), b = sealOne(*s, "iki"), c = sealOne(*s, "uc");
    CHECK(a.size() == 3 + media::kOverhead && a != b);
    bool newest = false;
    CHECK(openOne(*o, b, &newest) == 3 && newest);
    CHECK(openOne(*o, a, &newest) == 3 && !newest);       // out of order: accepted, not "newest"
    CHECK(openOne(*o, a) == -1);                          // replay
    CHECK(openOne(*o, b) == -1);

    // Modified header (AAD), body, tag; short and long packet
    for (size_t i : {size_t(1), size_t(2), size_t(6), media::kHeaderSize, c.size() - 1}) {
        Bytes bad = c;
        bad[i] ^= 0x01;
        CHECK(openOne(*o, bad) == -1);
    }
    CHECK(openOne(*o, Bytes(c.begin(), c.begin() + media::kOverhead - 1)) == -1);
    CHECK(openOne(*o, Bytes(media::kMaxWire + 1, media::kMagic)) == -1);
    CHECK(openOne(*o, c) == 2);                           // refused forgeries did not damage the window

    // Wrong key, wrong connId (old session), wrong epoch
    {
        Pair q;
        q.key[0] ^= 1;
        auto wrongKey = media::Opener::create(q.key, q.iv, 42, 1);
        auto oldConn = media::Opener::create(p.key, p.iv, 43, 1);
        auto oldEpoch = media::Opener::create(p.key, p.iv, 42, 2);
        const Bytes d = sealOne(*s, "dort");
        CHECK(openOne(*wrongKey, d) == -1);
        CHECK(openOne(*oldConn, d) == -1);
        CHECK(openOne(*oldEpoch, d) == -1);
        CHECK(openOne(*o, d) == 4);
    }

    // Window edge: highest-1023 accepted, highest-1024 refused
    {
        media::ReplayWindow w;
        w.commit(5000);
        CHECK(w.acceptable(5000 - 1023));
        CHECK(!w.acceptable(5000 - 1024));
        w.commit(5000 - 1023);
        CHECK(!w.acceptable(5000 - 1023));
        w.commit(5001);
        CHECK(!w.acceptable(5000));
        CHECK(w.acceptable(4999));
        w.commit(900000);
        CHECK(!w.acceptable(5001));
        CHECK(w.acceptable(899999));
    }

    // Counter exhaustion: the last value is used, nothing is sent after it (no nonce reuse)
    {
        auto t = media::Sealer::create(p.key, p.iv, 1, 0);
        t->setCounterForTest(media::kMaxCounter);
        CHECK(!sealOne(*t, "son").empty());
        CHECK(sealOne(*t, "tasma").empty());
        CHECK(sealOne(*t, "tasma").empty());
    }

    // Size limit
    CHECK(!sealOne(*s, std::string(proto::kMaxUdpPacket, 'x')).empty());
    CHECK(sealOne(*s, std::string(proto::kMaxUdpPacket + 1, 'x')).empty());

    // Concurrent sealing: every packet opens and counters are unique (no nonce reuse)
    {
        auto cs = media::Sealer::create(p.key, p.iv, 7, 0);
        constexpr int kThreads = 8, kEach = 100;
        std::vector<std::vector<Bytes>> out(kThreads);
        std::vector<std::thread> th;
        for (int t = 0; t < kThreads; ++t)
            th.emplace_back([&, t] { for (int i = 0; i < kEach; ++i) out[t].push_back(sealOne(*cs, "es")); });
        for (auto& t : th) t.join();
        std::vector<bool> seen(kThreads * kEach, false);
        int dup = 0, bad = 0;
        auto aead = crypto::Aead::create(p.key);
        for (const auto& v : out)
            for (const auto& w : v) {
                media::Header h;
                uint8_t nonce[12], plain[8];
                if (!media::parseHeader(w.data(), w.size(), h) || h.counter >= seen.size()) { ++bad; continue; }
                if (seen[h.counter]) ++dup;
                seen[h.counter] = true;
                media::makeNonce(p.iv, h.counter, nonce);
                if (!aead->open(nonce, w.data(), media::kHeaderSize, w.data() + media::kHeaderSize,
                                w.size() - media::kHeaderSize, plain))
                    ++bad;
            }
        CHECK(dup == 0 && bad == 0);
    }

    // Random numbers: two draws differ
    {
        uint8_t r1[32] = {}, r2[32] = {};
        CHECK(crypto::randomBytes(r1, 32) && crypto::randomBytes(r2, 32));
        CHECK(std::memcmp(r1, r2, 32) != 0);
    }

    // Broken input sweep: no random or single bit flipped packet may be accepted
    {
        auto fs = media::Sealer::create(p.key, p.iv, 9, 0);
        auto fo = media::Opener::create(p.key, p.iv, 9, 0);
        const Bytes good = sealOne(*fs, std::string(200, 'z'));
        int accepted = 0;
        for (size_t bit = 0; bit < good.size() * 8; ++bit) {
            Bytes bad = good;
            bad[bit / 8] ^= uint8_t(1u << (bit % 8));
            if (openOne(*fo, bad) >= 0) ++accepted;
        }
        CHECK(accepted == 0);
        CHECK(openOne(*fo, good) == 200);
    }

    std::printf(g_fail ? "MEDYA KRIPTO TESTI BASARISIZ (%d)\n" : "MEDIA CRYPTO TEST PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
