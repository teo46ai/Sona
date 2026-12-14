// N-01 close race stress test: MediaTransport::close() with concurrent send() calls.
// Several sender threads call send() continuously while the transport is closed again and again.
// Expected: no crash/UB (run under TSan/ASan on Linux too), send() false after close.
#include "net/MediaTransport.h"
#include "platform/Platform.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "[OK]  " : "[FAIL]", what);
    if (!ok) ++failures;
}

int main(int argc, char** argv) {
    platform::initialize();
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 150;

    // Local receiver: so packets go somewhere (no ICMP "port unreachable" noise)
    auto sink = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    ::bind(sink, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t al = sizeof a;
    ::getsockname(sink, reinterpret_cast<sockaddr*>(&a), &al);
    const uint16_t port = ntohs(a.sin_port);

    std::mt19937 rng(7);
    uint64_t okSends = 0, refused = 0;
    bool afterCloseFalse = true;
    for (int r = 0; r < rounds; ++r) {
        auto t = std::make_shared<MediaTransport>();
        if (!t->open("127.0.0.1", port, 1, 1)) { check(false, "open failed"); break; }
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> ok{0}, no{0};
        std::vector<std::thread> th;
        for (int k = 0; k < 4; ++k) {
            th.emplace_back([&] {
                uint8_t pkt[64] = {0xA7, 3};
                while (!stop.load(std::memory_order_relaxed)) {
                    if (t->send(pkt, sizeof pkt)) ok.fetch_add(1, std::memory_order_relaxed);
                    else no.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        std::this_thread::sleep_for(std::chrono::microseconds(rng() % 2000));
        t->close();                                   // senders still running
        uint8_t probe[16] = {0xA7, 3};
        afterCloseFalse &= !t->send(probe, sizeof probe);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        stop = true;
        for (auto& x : th) x.join();
        okSends += ok.load();
        refused += no.load();
    }
    check(afterCloseFalse, "send() returns false after close()");
    check(okSends > 0 && refused > 0, "both successful and rejected sends happened during close (race window exercised)");
    std::printf("      round %d, successful sends %llu, rejected at close %llu\n", rounds,
                (unsigned long long)okSends, (unsigned long long)refused);
#ifdef _WIN32
    closesocket(sink);
#else
    ::close(sink);
#endif
    platform::shutdown();
    std::printf(failures ? "TEST FAILED\n" : "TEST PASSED\n");
    return failures ? 1 : 0;
}
