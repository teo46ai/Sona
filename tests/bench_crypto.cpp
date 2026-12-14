// Per packet cost of UDP media protection (the platform AEAD backend). Not a test; run by hand.
//   Linux:   g++ -O2 -std=c++20 -I common tests/bench_crypto.cpp common/crypto/AeadOpenSsl.cpp -lcrypto
//   Windows: CMake target bench_crypto (CNG)
#include "MediaCrypto.h"

#include <chrono>
#include <cstdio>
#include <vector>

int main() {
    uint8_t key[32], iv[12];
    sona::crypto::randomBytes(key, sizeof key);
    sona::crypto::randomBytes(iv, sizeof iv);
    for (const size_t len : {size_t(175), size_t(1200)}) {
        auto sealer = sona::media::Sealer::create(key, iv, 1, 0);
        auto opener = sona::media::Opener::create(key, iv, 1, 0);
        std::vector<uint8_t> in(len, 0x5a), wire(sona::media::kMaxWire), out(len);
        constexpr int kN = 200000;
        uint64_t sealNs = 0, openNs = 0;
        for (int i = 0; i < kN; ++i) {
            const auto a = std::chrono::steady_clock::now();
            const size_t w = sealer->seal(in.data(), len, wire.data());
            const auto b = std::chrono::steady_clock::now();
            if (!w || opener->open(wire.data(), w, out.data()) < 0) return 1;
            const auto c = std::chrono::steady_clock::now();
            sealNs += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
            openNs += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(c - b).count());
        }
        std::printf("inner packet %4zu B: seal %llu ns, open %llu ns (mean, %d packets)\n", len,
                    (unsigned long long)(sealNs / kN), (unsigned long long)(openNs / kN), kN);
    }
    return 0;
}
