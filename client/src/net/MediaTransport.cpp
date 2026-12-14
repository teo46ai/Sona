#include "app/TrNoop.h"
#include "MediaTransport.h"

#include "platform/Platform.h"

#include <chrono>
#include <cstring>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  if defined(__MINGW32__) && !defined(QOS_NON_ADAPTIVE_FLOW)   // MinGW'nin qos2.h'si eksik
typedef UINT32 QOS_FLOWID, *PQOS_FLOWID;
#    define QOS_NON_ADAPTIVE_FLOW 0x00000002
#  endif
#  include <qos2.h>
using socklen_t = int;
using NativeSock = SOCKET;
#  define CLOSESOCK closesocket
#else
#  include <arpa/inet.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
using NativeSock = int;
#  define CLOSESOCK ::close
#endif

namespace {
constexpr uint64_t kHelloIntervalUnconfirmedUs = 250'000;
constexpr uint64_t kHelloIntervalUs = 2'000'000;   // keep the NAT mapping alive
constexpr uint64_t kPingIntervalUs = 500'000;      // RTT + loss measurement (≈40 B/s)
constexpr int kSocketBuffer = 4 * 1024 * 1024;     // for 1080p60 keyframe bursts
}

MediaTransport::MediaTransport() = default;

MediaTransport::~MediaTransport() { close(); }

bool MediaTransport::open(const std::string& host, uint16_t port, uint32_t userId, uint64_t token, std::string* err,
                          const proto::MediaKeys* keys) {
    close();
    secure_ = keys != nullptr;
    sealer_.store(nullptr);
    for (auto& s : sealerSlots_) s.reset();
    opener_.reset();
    prevOpener_.reset();
    pendingOpener_.reset();
    hasPending_.store(false);
    newEpochSeen_ = true;
    if (keys) {
        if (!installKeys(*keys)) {
            if (err) *err = QT_TRANSLATE_NOOP("Engine", "Medya şifreleme başlatılamadı");
            return false;
        }
        opener_ = std::move(pendingOpener_);   // no receive thread yet
        hasPending_.store(false);
    }
    userId_ = userId;
    token_ = token;
    confirmed_ = false;
    rttMs_ = -1;
    srtt_ = -1;
    rttvar_ = 0;
    rttVarTenthMs_ = -1;
    {
        std::lock_guard lk(pingMutex_);
        for (auto& p : pings_) p = {};
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* res = nullptr;
    const std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "UDP adresi çözümlenemedi: ") + host;
        return false;
    }

    intptr_t s = intptr_t(::socket(res->ai_family, res->ai_socktype, res->ai_protocol));
#ifdef _WIN32
    if (SOCKET(s) == INVALID_SOCKET) {
#else
    if (s < 0) {
#endif
        freeaddrinfo(res);
        if (err) *err = QT_TRANSLATE_NOOP("Engine", "UDP soketi oluşturulamadı");
        return false;
    }
    std::memcpy(addr_, res->ai_addr, res->ai_addrlen);
    addrLen_ = int(res->ai_addrlen);
    freeaddrinfo(res);

    int bufSize = kSocketBuffer;
    setsockopt(NativeSock(s), SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));
    setsockopt(NativeSock(s), SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

#ifdef _WIN32
    // Keep recvfrom from failing continuously with WSAECONNRESET when the far end
    // returns ICMP "port unreachable".
    BOOL newBehavior = FALSE;
    DWORD bytesReturned = 0;
    WSAIoctl(SOCKET(s), _WSAIOW(IOC_VENDOR, 12) /*SIO_UDP_CONNRESET*/, &newBehavior, sizeof(newBehavior), nullptr, 0,
             &bytesReturned, nullptr, nullptr);
    // Non-blocking socket: the receive loop drains without an FIONREAD query per packet
    u_long nb = 1;
    ioctlsocket(SOCKET(s), FIONBIO, &nb);
    // qWAVE QoS: audio/video traffic class. On Wi-Fi it goes into the WMM "video" access category (queue priority);
    // DSCP is marked too if the administrator/policy allows. On failure continues silently.
    {
        QOS_VERSION ver{1, 0};
        HANDLE qh = nullptr;
        if (QOSCreateHandle(&ver, &qh)) {
            QOS_FLOWID flow = 0;
            if (QOSAddSocketToFlow(qh, SOCKET(s), reinterpret_cast<PSOCKADDR>(addr_), QOSTrafficTypeAudioVideo,
                                   QOS_NON_ADAPTIVE_FLOW, &flow)) {
                qosHandle_ = qh;
                qosFlow_ = flow;
            } else {
                QOSCloseHandle(qh);
            }
        }
    }
#else
    int tos = 0xB8; // DSCP EF - priority if routers support it
    setsockopt(int(s), IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
#endif

    sock_ = s;
    running_ = true;
    thread_ = std::thread(&MediaTransport::recvLoop, this);
    sendHello();
    return true;
}

void MediaTransport::close() {
    // seq_cst: Dekker handshake with send() (write running_ -> read sending_ / write sending_ -> read running_).
    // acquire/release does not guarantee this store->load order (ARM64 may reorder it).
    running_.store(false, std::memory_order_seq_cst);
    if (thread_.joinable()) thread_.join();
    // Audio/video threads may be inside send(): wait briefly before closing the socket.
    // The counter is normally already 0; waiting only happens at shutdown.
    for (int i = 0; i < 200 && sending_.load(std::memory_order_seq_cst) != 0; ++i)
        std::this_thread::sleep_for(std::chrono::microseconds(500));
#ifdef _WIN32
    if (qosHandle_) {
        if (sock_ != -1) QOSRemoveSocketFromFlow(HANDLE(qosHandle_), SOCKET(sock_), QOS_FLOWID(qosFlow_), 0);
        QOSCloseHandle(HANDLE(qosHandle_));
        qosHandle_ = nullptr;
    }
#endif
    if (sock_ != -1) {
        CLOSESOCK(NativeSock(sock_));
        sock_ = -1;
    }
    confirmed_ = false;
}

bool MediaTransport::installKeys(const proto::MediaKeys& k) {
    if (k.suite != 1) return false;
    auto sealer = sona::media::Sealer::create(k.c2sKey, k.c2sIv, k.connId, k.epoch);
    auto opener = sona::media::Opener::create(k.s2cKey, k.s2cIv, k.connId, k.epoch);
    if (!sealer || !opener) return false;
    {
        std::lock_guard lk(keyMutex_);
        pendingOpener_ = std::move(opener);
        hasPending_.store(true, std::memory_order_release);
    }
    sealerSlot_ = (sealerSlot_ + 1) % 3;
    sealerSlots_[sealerSlot_] = std::move(sealer);
    sealer_.store(sealerSlots_[sealerSlot_].get(), std::memory_order_release);
    return true;
}

bool MediaTransport::rekey(const proto::MediaKeys& keys) {
    return secure_ && isOpen() && installKeys(keys);
}

int MediaTransport::openPacket(const uint8_t* wire, size_t len, uint8_t* out) {
    if (hasPending_.load(std::memory_order_acquire)) {
        std::lock_guard lk(keyMutex_);
        if (pendingOpener_) {
            prevOpener_ = std::move(opener_);
            opener_ = std::move(pendingOpener_);
            newEpochSeen_ = false;
        }
        hasPending_.store(false, std::memory_order_relaxed);
    }
    sona::media::Header h;
    if (!opener_ || !sona::media::parseHeader(wire, len, h)) return -1;
    if (h.epoch == opener_->epoch()) {
        const int n = opener_->open(wire, len, out);
        if (n >= 0 && !newEpochSeen_) {   // the server switched too: the old key lasts 5 more seconds
            newEpochSeen_ = true;
            prevUntilUs_ = platform::monotonicUs() + 5'000'000;
        }
        return n;
    }
    if (!prevOpener_ || h.epoch != prevOpener_->epoch()) return -1;
    if (newEpochSeen_ && platform::monotonicUs() > prevUntilUs_) {
        prevOpener_.reset();
        return -1;
    }
    return prevOpener_->open(wire, len, out);
}

bool MediaTransport::send(const uint8_t* data, size_t len) {
    if (!running_.load(std::memory_order_acquire)) return false;   // fast path; sock_ is not read here
    // other threads may be inside sendto while close() closes the socket: counter + recheck.
    // If we are still open after increasing the counter, close() waits for this send; sock_ is read
    // only after this point (close() does not write it until the counter is 0 -> no data race).
    sending_.fetch_add(1, std::memory_order_seq_cst);
    const intptr_t sock = running_.load(std::memory_order_seq_cst) ? sock_ : intptr_t(-1);
    if (sock == -1) {
        sending_.fetch_sub(1, std::memory_order_release);
        return false;
    }
    uint8_t wire[sona::media::kMaxWire];
    if (secure_) {
        sona::media::Sealer* sealer = sealer_.load(std::memory_order_acquire);
        const size_t n = sealer ? sealer->seal(data, len, wire) : 0;   // 0: too large or error; not sent in the clear
        if (!n) {
            sending_.fetch_sub(1, std::memory_order_release);
            sendFail_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        data = wire;
        len = n;
    }
    // UDP sendto is atomic and thread safe at OS level.
    const auto r = ::sendto(NativeSock(sock), reinterpret_cast<const char*>(data), int(len), 0,
                            reinterpret_cast<const sockaddr*>(addr_), socklen_t(addrLen_));
    sending_.fetch_sub(1, std::memory_order_release);
    if (r > 0) bytesSent_.fetch_add(uint64_t(r), std::memory_order_relaxed);
    if (r >= 0 && size_t(r) == len) packetsSent_.fetch_add(1, std::memory_order_relaxed);
    else sendFail_.fetch_add(1, std::memory_order_relaxed);   // Performance Monitor: send error/short write
    return r >= 0 && size_t(r) == len;
}

void MediaTransport::sendHello() {
    uint8_t pkt[proto::kUdpHeaderSize + 8];
    proto::writeUdpHeader(pkt, proto::Udp::Hello, userId_);
    proto::putU64(pkt + proto::kUdpHeaderSize, token_);
    send(pkt, sizeof(pkt));
}

void MediaTransport::sendPing() {
    uint8_t pkt[proto::kUdpHeaderSize + 8];
    const uint64_t now = platform::monotonicUs();
    proto::writeUdpHeader(pkt, proto::Udp::Ping, userId_);
    proto::putU64(pkt + proto::kUdpHeaderSize, now);
    {
        std::lock_guard lk(pingMutex_);
        pings_[pingNext_] = {now, false};
        pingNext_ = (pingNext_ + 1) % kPingSlots;
    }
    send(pkt, sizeof(pkt));
}

int MediaTransport::lossPercent() const {
    const uint64_t now = platform::monotonicUs();
    int sent = 0, lost = 0;
    std::lock_guard lk(pingMutex_);
    for (const auto& p : pings_) {
        if (p.sentUs == 0) continue;
        const uint64_t age = now - p.sentUs;
        if (age < 1'500'000 || age > 16'000'000) continue;   // the reply may still be on the way / very old
        ++sent;
        if (!p.acked) ++lost;
    }
    if (sent < 6) return -1;
    return lost * 100 / sent;
}

void MediaTransport::recvLoop() {
    platform::setCurrentThreadName("telsiz-udp-rx");
    platform::setCurrentThreadPriority(platform::ThreadPriority::High);

    std::vector<uint8_t> buf(65536);
    std::vector<uint8_t> plain(proto::kMaxUdpPacket);
    uint64_t lastHello = platform::monotonicUs();
    uint64_t lastPing = 0;
    const auto s = NativeSock(sock_);

    while (running_.load(std::memory_order_relaxed)) {
        const uint64_t now = platform::monotonicUs();
        const uint64_t helloInterval = confirmed_ ? kHelloIntervalUs : kHelloIntervalUnconfirmedUs;
        if (now - lastHello >= helloInterval) {
            sendHello();
            lastHello = now;
        }
        if (confirmed_ && now - lastPing >= kPingIntervalUs) {
            sendPing();
            lastPing = now;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv{0, 20'000};
        const int ready = ::select(int(s) + 1, &rfds, nullptr, nullptr, &tv);
        if (tick_) tick_();
        if (ready <= 0) continue;

        // Drain all ready packets at once
        for (int burst = 0; burst < 256; ++burst) {
            sockaddr_storage from{};
            socklen_t fromLen = sizeof(from);
#ifdef _WIN32
            const int n = ::recvfrom(s, reinterpret_cast<char*>(buf.data()), int(buf.size()), 0,
                                     reinterpret_cast<sockaddr*>(&from), &fromLen);
#else
            const auto n = ::recvfrom(s, buf.data(), buf.size(), burst > 0 ? MSG_DONTWAIT : 0,
                                      reinterpret_cast<sockaddr*>(&from), &fromLen);
#endif
            if (n <= 0) break;
            if (dropRx_.load(std::memory_order_relaxed)) continue;   // test: UDP receive dead (incoming are neither counted nor processed)
            bytesRecv_.fetch_add(uint64_t(n), std::memory_order_relaxed);
            packetsRecv_.fetch_add(1, std::memory_order_relaxed);

            const uint8_t* pkt = buf.data();
            size_t pktLen = size_t(n);
            if (secure_) {
                const int len = openPacket(buf.data(), size_t(n), plain.data());
                if (len < 0) {   // unverified / replayed packet: looks like network loss to the viewer, counted for diagnostics
                    rxRejected_.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                pkt = plain.data();
                pktLen = size_t(len);
            }
            proto::UdpHeader h;
            if (!proto::parseUdpHeader(pkt, pktLen, h)) continue;
            const uint8_t* body = pkt + proto::kUdpHeaderSize;
            const size_t bodyLen = pktLen - proto::kUdpHeaderSize;

            switch (h.type) {
            case proto::Udp::HelloAck:
                confirmed_ = true;
                break;
            case proto::Udp::Pong:
                if (bodyLen >= 8) {
                    const uint64_t sent = proto::getU64(body);
                    const uint64_t t = platform::monotonicUs();
                    if (t >= sent) {
                        const double sample = double(t - sent) / 1000.0;
                        // RFC 6298: rttvar first (with the old srtt), then srtt
                        if (srtt_ < 0) {
                            rttvar_ = sample / 2;
                            srtt_ = sample;
                        } else {
                            rttvar_ = rttvar_ * 0.75 + std::abs(srtt_ - sample) * 0.25;
                            srtt_ = srtt_ * 0.875 + sample * 0.125;
                        }
                        rttMs_ = int(srtt_ + 0.5);
                        rttVarTenthMs_.store(int(rttvar_ * 10 + 0.5), std::memory_order_relaxed);
                    }
                    std::lock_guard lk(pingMutex_);
                    for (auto& p : pings_)
                        if (p.sentUs == sent) { p.acked = true; break; }
                }
                break;
            case proto::Udp::Ping: {
                // The server may ping too: reflect it
                std::vector<uint8_t> pong(pkt, pkt + pktLen);
                proto::writeUdpHeader(pong.data(), proto::Udp::Pong, userId_);
                send(pong.data(), pong.size());
                break;
            }
            default:
                if (handler_) handler_(h, body, bodyLen);
                break;
            }
        }
    }
}
