// MediaTransport protected mode: is the sent packet sealed, are plain/forged packets ignored,
// do both directions work across a key change. 127.0.0.1 only.
#include "net/MediaTransport.h"

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
using socklen_t = int;
using Sock = SOCKET;
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <sys/time.h>
#  include <unistd.h>
using Sock = int;
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

using sona::media::Opener;
using sona::media::Sealer;

namespace {
int failed = 0;
void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "OK  " : "FAIL", what);
    if (!ok) ++failed;
}

proto::MediaKeys makeKeys(uint8_t epoch) {
    proto::MediaKeys k;
    k.connId = 0x11223344;
    k.epoch = epoch;
    sona::crypto::randomBytes(k.c2sKey, sizeof(k.c2sKey));
    sona::crypto::randomBytes(k.c2sIv, sizeof(k.c2sIv));
    sona::crypto::randomBytes(k.s2cKey, sizeof(k.s2cKey));
    sona::crypto::randomBytes(k.s2cIv, sizeof(k.s2cIv));
    return k;
}

struct FakeServer {
    Sock s{};
    uint16_t port = 0;
    sockaddr_in peer{};
    socklen_t peerLen = sizeof(peer);

    FakeServer() {
        s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        socklen_t al = sizeof(a);
        ::getsockname(s, reinterpret_cast<sockaddr*>(&a), &al);
        port = ntohs(a.sin_port);
#ifdef _WIN32
        DWORD tv = 200;
#else
        timeval tv{0, 200'000};
#endif
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    }

    std::vector<uint8_t> recv() {
        std::vector<uint8_t> b(2048);
        peerLen = sizeof(peer);
        const auto n = ::recvfrom(s, reinterpret_cast<char*>(b.data()), int(b.size()), 0, reinterpret_cast<sockaddr*>(&peer), &peerLen);
        b.resize(n > 0 ? size_t(n) : 0);
        return b;
    }
    // First inner packet of the wanted type that opens with the given key (false if none)
    bool next(Opener& o, proto::Udp type, std::vector<uint8_t>* wireOut = nullptr) {
        for (int i = 0; i < 40; ++i) {
            const auto w = recv();
            if (w.empty()) continue;
            uint8_t inner[proto::kMaxUdpPacket];
            const int n = o.open(w.data(), w.size(), inner);
            proto::UdpHeader h;
            if (n >= 0 && proto::parseUdpHeader(inner, size_t(n), h) && h.type == type) {
                if (wireOut) *wireOut = w;
                return true;
            }
        }
        return false;
    }
    void send(const uint8_t* d, size_t n) {
        ::sendto(s, reinterpret_cast<const char*>(d), int(n), 0, reinterpret_cast<const sockaddr*>(&peer), peerLen);
    }
};

std::vector<uint8_t> voice(const char* tag) {
    std::vector<uint8_t> p(proto::kUdpHeaderSize);
    proto::writeUdpHeader(p.data(), proto::Udp::Voice, 7);
    p.insert(p.end(), tag, tag + std::strlen(tag));
    return p;
}
}  // namespace

int main() {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    FakeServer srv;
    const proto::MediaKeys k0 = makeKeys(0), k1 = makeKeys(1);
    auto open0 = Opener::create(k0.c2sKey, k0.c2sIv, k0.connId, 0);
    auto seal0 = Sealer::create(k0.s2cKey, k0.s2cIv, k0.connId, 0);
    auto open1 = Opener::create(k1.c2sKey, k1.c2sIv, k1.connId, 1);
    auto seal1 = Sealer::create(k1.s2cKey, k1.s2cIv, k1.connId, 1);

    std::atomic<int> got{0};
    MediaTransport t;
    t.setHandler([&](const proto::UdpHeader&, const uint8_t*, size_t) { ++got; });
    std::string err;
    check(t.open("127.0.0.1", srv.port, 7, 0, &err, &k0), "protected open");

    std::vector<uint8_t> wire;
    check(srv.next(*open0, proto::Udp::Hello, &wire) && wire[0] == sona::media::kMagic, "Hello is sent sealed");

    const auto v = voice("GIZLI");
    check(t.send(v.data(), v.size()), "audio sent");
    check(srv.next(*open0, proto::Udp::Voice, &wire), "the server opens the key");
    const char* tag = "GIZLI";
    check(std::search(wire.begin(), wire.end(), tag, tag + 5) == wire.end(), "no plain content in wire data");

    std::vector<uint8_t> big(proto::kMaxUdpPacket + 1, 0);
    proto::writeUdpHeader(big.data(), proto::Udp::Voice, 7);
    const uint64_t failsBefore = t.sendFailures();
    check(!t.send(big.data(), big.size()) && t.sendFailures() == failsBefore + 1, "too large packet is not sent, it is counted");

    auto settle = [] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); };
    auto deliver = [&](Sealer& s, std::vector<uint8_t>* keep = nullptr) {
        const auto p = voice("SUNUCU");
        uint8_t out[sona::media::kMaxWire];
        const size_t n = s.seal(p.data(), p.size(), out);
        if (keep) keep->assign(out, out + n);
        srv.send(out, n);
        settle();
    };

    std::vector<uint8_t> first;
    deliver(*seal0, &first);
    check(got == 1, "protected packet from the server processed");
    srv.send(first.data(), first.size());
    settle();
    check(got == 1, "repeated packet ignored");
    srv.send(v.data(), v.size());
    auto forged = first;
    forged.back() ^= 1;
    forged[6] = 99;
    srv.send(forged.data(), forged.size());
    settle();
    check(got == 1, "plain and fake packet ignored");

    check(t.rekey(k1), "key renewal");
    deliver(*seal0);
    check(got == 2, "receiving with the old key continues during the transition");
    t.send(v.data(), v.size());
    check(srv.next(*open1, proto::Udp::Voice), "sending with the new key");
    deliver(*seal1);
    check(got == 3, "receiving with the new key");
    deliver(*seal0);
    check(got == 4, "the old key is accepted for 5 more seconds");
    std::this_thread::sleep_for(std::chrono::milliseconds(5200));
    deliver(*seal0);
    check(got == 4, "the old key is rejected after 5 s");

    t.close();
    check(!t.rekey(k1), "no renewal on a closed transport");
    std::printf("RESULT: %s (%d errors)\n", failed ? "BASARISIZ" : "PASSED", failed);
    return failed ? 1 : 0;
}
