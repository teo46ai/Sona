// =============================================================================
//  sfu_bench — synthetic SFU load generator and measurement tool for the Sona server (Linux)
//
//  Connects N clients with the real protocol (--secure 1: v5 TLS + protected UDP; 0: v4, old server baseline) and:
//    - K speakers: 50 pkt/s voice (160 B Opus payload, 20 ms)
//    - optionally 1 broadcaster: video-pps packets/s (1200 B UDP, real packet size) + stream audio
//    - optional NACK load: viewers ask for random chunks of recent frames
//  Every packet payload carries the send time (CLOCK_MONOTONIC ns): the receiver measures end to end latency.
//  If the server PID is given, CPU and RSS are measured through /proc and OS UDP errors through /proc/net/snmp.
//
//  Output: one line of JSON (the benchmark script parses it). SYNTHETIC load: no real encoder/decoder.
//
//  --storm-rate N: N new TLS handshakes per second during measurement (--secure 1 only)
//  Note: with --secure 1 the generator's own encryption cost adds to latency on the same machine too.
//
//  Iteration 17 (stress/soak) additions — with defaults the behaviour is the same as before:
//    --rooms N            clients spread over N rooms (i % N; room id B..B+N-1, B = --room-base (1);
//                         the server needs enough rooms in `channels`). Two generators with different --room-base measure room isolation.
//                         --speakers/--publishers/--video-subs apply PER ROOM (old meaning with N=1).
//    --per-publisher-pps 1  --video-pps applies to each broadcaster separately (0: total pps rotated among broadcasters)
//    --no-join 1          no room is joined (idle connected user; no voice)
//    --sub-churn S        every S s: the last viewer of each room unsubscribes / subscribes again
//    --pub-churn S        every S s: broadcasters other than client 0 stop / restart the stream (viewers resubscribe)
//                         "video_stable": broadcaster→viewer pairs without churn (effect of join/leave on other viewers)
//    --loss P --dup P --reorder P (percent) --delay-ms D --jitter-ms J  applied to the media UDP the generator SENDS
//                         (only this process's sockets; does not touch the system network). Duplicates test the server replay protection.
//    --report-file F --report-interval S  window measurements every S s into F as JSONL (flush + fsync) — long run telemetry
//    --ping-interval-ms M Ping from client 0 (default 1000): server control response time (Pong RTT)
//  The latency distribution is a fixed size histogram (1 µs resolution < 16.4 ms, 256 µs < 16.8 s): memory does not grow in long runs.
//  SIGINT/SIGTERM: measurement ends early, the final JSON is still written.
//  Build: g++ -O2 -std=c++20 -I common tools/sfu_bench.cpp common/crypto/AeadOpenSsl.cpp -lssl -lcrypto -lpthread -o sfu_bench
// =============================================================================
#include "MediaCrypto.h"
#include "Sha256.h"

#include <openssl/ssl.h>

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <queue>
#include <unordered_map>
#include <atomic>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

uint64_t nowNs() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
}

struct Opts {
    std::string host = "127.0.0.1", pass = "testpass";
    int port = 17890, clients = 10, speakers = 2, duration = 10, serverPid = 0;
    int videoPps = 0, videoSubs = 0, videoFps = 60, nackPps = 0, publishers = 1;
    // storage load (it. 13): total chats/s, history page requests/s, DM list requests/s; history "before" id range
    int chatRate = 0, histRate = 0, dmRate = 0;
    uint64_t histMaxId = 0;
    uint32_t room = 1;   // room of the chat/history load (hot room)
    bool streamAudio = false;
    bool secure = false;
    int stormRate = 0;
    // it. 17
    int rooms = 1, roomBase = 1;
    bool perPubPps = false, join = true;
    double subChurnS = 0, pubChurnS = 0;
    double lossPct = 0, dupPct = 0, reorderPct = 0;
    int delayMs = 0, jitterMs = 0, pingIntervalMs = 1000;
    std::string reportFile;
    double reportIntervalS = 0;
};

std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }

void put16(std::vector<uint8_t>& b, uint16_t v) { for (int i = 0; i < 2; ++i) b.push_back(uint8_t(v >> (8 * i))); }
void put32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); }
void put64(std::vector<uint8_t>& b, uint64_t v) { for (int i = 0; i < 8; ++i) b.push_back(uint8_t(v >> (8 * i))); }
void putStr(std::vector<uint8_t>& b, const std::string& s) { put16(b, uint16_t(s.size())); b.insert(b.end(), s.begin(), s.end()); }
uint16_t get16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t get64(const uint8_t* p) { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= uint64_t(p[i]) << (8 * i); return v; }
void w16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
void w32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i)); }
void w64(uint8_t* p, uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = uint8_t(v >> (8 * i)); }

struct Client {
    int idx = 0;
    int room = 0;          // room order (0..rooms-1); channel id room+1
    bool dead = false;     // the server closed TCP
    int tcp = -1, udp = -1;
    uint32_t uid = 0;
    uint64_t token = 0;
    std::vector<uint8_t> rx;
    std::unique_ptr<sona::media::Sealer> sealer;
    std::unique_ptr<sona::media::Opener> opener;
};

std::unordered_map<int, SSL*> gTls;   // TCP socket -> TLS (--secure only)

SSL_CTX* tlsContext() {
    static SSL_CTX* ctx = [] {
        SSL_CTX* c = SSL_CTX_new(TLS_client_method());
        SSL_CTX_set_min_proto_version(c, TLS1_3_VERSION);
        static const unsigned char alpn[] = {6, 's', 'o', 'n', 'a', '/', '5'};
        SSL_CTX_set_alpn_protos(c, alpn, sizeof alpn);
        return c;   // benchmark: certificate is not verified (local test server only)
    }();
    return ctx;
}

ssize_t tcpRecv(int fd, uint8_t* p, size_t n) {
    const auto it = gTls.find(fd);
    return it == gTls.end() ? ::recv(fd, p, n, 0) : ssize_t(SSL_read(it->second, p, int(n)));
}

bool sendAll(int fd, const std::vector<uint8_t>& b) {
    const auto it = gTls.find(fd);
    size_t off = 0;
    for (int spin = 0; off < b.size();) {
        ssize_t r;
        if (it == gTls.end()) {
            r = ::send(fd, b.data() + off, b.size() - off, MSG_NOSIGNAL);
        } else {
            r = SSL_write(it->second, b.data() + off, int(b.size() - off));
            if (r <= 0 && SSL_get_error(it->second, int(r)) == SSL_ERROR_WANT_WRITE && ++spin < 100000) continue;
        }
        if (r <= 0) return false;
        off += size_t(r);
    }
    return true;
}

// Network impairment on the generator side (only this process's media sending; does not touch the system network)
struct Impair {
    double loss = 0, dup = 0, reorder = 0;   // probability (0..1)
    uint64_t delayNs = 0, jitterNs = 0;
    bool active = false;
    std::mt19937_64 rng{7};
    uint64_t dropped = 0, duplicated = 0, reordered = 0, delayed = 0;
    struct Held {
        uint64_t at;
        int fd;
        uint16_t len;
        std::array<uint8_t, 1400> data;
        bool operator>(const Held& o) const { return at > o.at; }
    };
    std::priority_queue<Held, std::vector<Held>, std::greater<Held>> q;
    size_t maxHeld = 0;
    double u() { return double(rng() >> 11) * (1.0 / 9007199254740992.0); }
} gImp;

void flushHeld(uint64_t now, bool all = false) {
    while (!gImp.q.empty() && (all || gImp.q.top().at <= now)) {
        const auto& h = gImp.q.top();
        ::send(h.fd, h.data.data(), h.len, 0);
        gImp.q.pop();
    }
}

// media=false: handshake/Hello (no impairment applied)
bool udpSend(Client& c, const uint8_t* p, size_t n, bool media = true) {
    uint8_t wire[sona::media::kMaxWire];
    const uint8_t* out = p;
    size_t w = n;
    if (c.sealer) {
        w = c.sealer->seal(p, n, wire);
        if (!w) return false;
        out = wire;
    }
    if (!media || !gImp.active) return ::send(c.udp, out, w, 0) > 0;
    if (gImp.loss > 0 && gImp.u() < gImp.loss) { ++gImp.dropped; return false; }   // not sent: not counted as expected
    const int copies = (gImp.dup > 0 && gImp.u() < gImp.dup) ? 2 : 1;
    if (copies == 2) ++gImp.duplicated;
    const uint64_t now = nowNs();
    for (int k = 0; k < copies; ++k) {
        uint64_t d = gImp.delayNs;
        if (gImp.jitterNs) d += uint64_t(gImp.u() * double(2 * gImp.jitterNs));   // gecikme + [0, 2J) => ort. D+J
        if (gImp.reorder > 0 && gImp.u() < gImp.reorder) { d += 5000000ull; ++gImp.reordered; }   // falls 5 ms behind
        if (d == 0) { ::send(c.udp, out, w, 0); continue; }
        Impair::Held h{now + d, c.udp, uint16_t(w), {}};
        std::memcpy(h.data.data(), out, std::min(w, h.data.size()));
        gImp.q.push(h);
        ++gImp.delayed;
        gImp.maxHeld = std::max(gImp.maxHeld, gImp.q.size());
    }
    return true;
}

// Return: inner packet length; 0 = no packet or could not be opened
ssize_t udpRecv(Client& c, uint8_t* out, size_t cap) {
    if (!c.opener) return ::recv(c.udp, out, cap, 0);
    uint8_t wire[2048];
    const ssize_t r = ::recv(c.udp, wire, sizeof wire, 0);
    if (r <= 0) return r;
    const int n = c.opener->open(wire, size_t(r), out);
    return n < 0 ? 0 : n;
}

// Non blocking TCP drain. Returns false: connection closed. If rxKeep is given bytes are appended (for frame parsing).
bool tcpDrain(int fd, std::vector<uint8_t>& tmp, std::vector<uint8_t>* rxKeep = nullptr) {
    const auto it = gTls.find(fd);
    for (;;) {
        const ssize_t r = tcpRecv(fd, tmp.data(), tmp.size());
        if (r > 0) {
            if (rxKeep) rxKeep->insert(rxKeep->end(), tmp.data(), tmp.data() + r);
            continue;
        }
        if (r == 0) return false;
        if (it != gTls.end()) {
            const int e = SSL_get_error(it->second, int(r));
            return e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE;
        }
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
    }
}

bool sendFrame(int fd, uint16_t type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> f;
    put32(f, uint32_t(2 + payload.size()));
    put16(f, type);
    f.insert(f.end(), payload.begin(), payload.end());
    return sendAll(fd, f);
}

// Blocking frame read (only during setup)
bool readFrame(int fd, uint16_t& type, std::vector<uint8_t>& body, std::vector<uint8_t>& buf) {
    for (;;) {
        if (buf.size() >= 6) {
            const uint32_t len = get32(buf.data());
            if (buf.size() >= 4 + size_t(len)) {
                type = get16(buf.data() + 4);
                body.assign(buf.begin() + 6, buf.begin() + 4 + len);
                buf.erase(buf.begin(), buf.begin() + 4 + len);
                return true;
            }
        }
        uint8_t tmp[65536];
        const ssize_t r = tcpRecv(fd, tmp, sizeof tmp);
        if (r <= 0) return false;
        buf.insert(buf.end(), tmp, tmp + r);
    }
}

bool waitFrame(int fd, uint16_t want, std::vector<uint8_t>& body, std::vector<uint8_t>& buf) {
    uint16_t t = 0;
    for (int i = 0; i < 200; ++i) {
        if (!readFrame(fd, t, body, buf)) return false;
        if (t == want) return true;
    }
    return false;
}

bool connectClient(Client& c, const Opts& o, const std::string& name) {
    c.tcp = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(c.tcp, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    timeval tv{5, 0};
    setsockopt(c.tcp, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(uint16_t(o.port));
    inet_pton(AF_INET, o.host.c_str(), &a.sin_addr);
    if (::connect(c.tcp, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
    if (o.secure) {
        SSL* ssl = SSL_new(tlsContext());
        SSL_set_fd(ssl, c.tcp);
        if (SSL_connect(ssl) != 1) return false;
        gTls[c.tcp] = ssl;
    }

    std::vector<uint8_t> p, body;
    put16(p, o.secure ? 5 : 4);
    putStr(p, "sfu_bench");
    if (!sendFrame(c.tcp, 1, p) || !waitFrame(c.tcp, 100, body, c.rx) || body.size() < 32) return false;
    const auto pw = proto::Sha256::hash(o.pass.data(), o.pass.size());
    proto::Sha256 h;
    h.update(body.data(), 32);
    h.update(pw.data(), pw.size());
    const auto proof = h.finish();
    p.clear();
    putStr(p, name);
    p.insert(p.end(), proof.begin(), proof.end());
    const auto dev = proto::Sha256::hash(name.data(), name.size());
    p.insert(p.end(), dev.begin(), dev.end());
    if (!sendFrame(c.tcp, 2, p) || !waitFrame(c.tcp, 101, body, c.rx) || body.empty() || body[0] != 1) return false;
    size_t off = 1;
    const uint16_t rl = get16(body.data() + off);
    off += 2 + rl;
    c.uid = get32(body.data() + off);
    c.token = get64(body.data() + off + 4);
    if (o.secure) {
        if (!waitFrame(c.tcp, 134, body, c.rx)) return false;
        proto::Reader r(body.data(), body.size());
        const proto::MediaKeys k = r.mediaKeys();
        if (!r.ok()) return false;
        c.sealer = sona::media::Sealer::create(k.c2sKey, k.c2sIv, k.connId, k.epoch);
        c.opener = sona::media::Opener::create(k.s2cKey, k.s2cIv, k.connId, k.epoch);
        if (!c.sealer || !c.opener) return false;
    }

    c.udp = ::socket(AF_INET, SOCK_DGRAM, 0);
    int buf = 4 << 20;
    setsockopt(c.udp, SOL_SOCKET, SO_RCVBUF, &buf, sizeof buf);
    ::connect(c.udp, reinterpret_cast<sockaddr*>(&a), sizeof a);
    uint8_t hello[16] = {0xA7, 1, 0, 0};
    w32(hello + 4, c.uid);
    w64(hello + 8, c.token);
    timeval utv{0, 200000};
    setsockopt(c.udp, SOL_SOCKET, SO_RCVTIMEO, &utv, sizeof utv);
    for (int i = 0; i < 20; ++i) {
        udpSend(c, hello, sizeof hello, false);
        uint8_t r[2048];
        const ssize_t n = udpRecv(c, r, sizeof r);
        if (n >= 8 && r[1] == 2) {
            fcntl(c.udp, F_SETFL, fcntl(c.udp, F_GETFL) | O_NONBLOCK);
            fcntl(c.tcp, F_SETFL, fcntl(c.tcp, F_GETFL) | O_NONBLOCK);
            return true;
        }
    }
    return false;
}

struct ProcSample { uint64_t cpuTicks = 0; long rssKb = 0, hwmKb = 0, threads = 0, fds = 0; };
ProcSample sampleProc(int pid) {
    ProcSample s;
    if (pid <= 0) return s;
    std::ifstream st("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    std::getline(st, line);
    const auto rp = line.rfind(')');
    if (rp != std::string::npos) {
        std::istringstream is(line.substr(rp + 2));
        std::string f;
        std::vector<std::string> v;
        while (is >> f) v.push_back(f);
        if (v.size() > 13) s.cpuTicks = std::stoull(v[11]) + std::stoull(v[12]);   // utime+stime
    }
    std::ifstream sm("/proc/" + std::to_string(pid) + "/status");
    while (std::getline(sm, line)) {
        if (line.rfind("VmRSS:", 0) == 0) s.rssKb = std::atol(line.c_str() + 6);
        if (line.rfind("VmHWM:", 0) == 0) s.hwmKb = std::atol(line.c_str() + 6);
        if (line.rfind("Threads:", 0) == 0) s.threads = std::atol(line.c_str() + 8);
    }
    if (DIR* d = ::opendir(("/proc/" + std::to_string(pid) + "/fd").c_str())) {
        while (const dirent* e = ::readdir(d)) if (e->d_name[0] != '.') ++s.fds;
        ::closedir(d);
    }
    return s;
}

struct UdpErr { uint64_t rcvbuf = 0, sndbuf = 0; };
UdpErr udpErrors() {
    UdpErr e;
    std::ifstream in("/proc/net/snmp");
    std::string hdr, val;
    while (std::getline(in, hdr)) {
        if (hdr.rfind("Udp:", 0) != 0) continue;
        std::getline(in, val);
        std::istringstream h(hdr), v(val);
        std::string k, x;
        while (h >> k && v >> x) {
            if (k == "RcvbufErrors") e.rcvbuf = std::stoull(x);
            if (k == "SndbufErrors") e.sndbuf = std::stoull(x);
        }
        break;
    }
    return e;
}

// Fixed size latency histogram: < 16384 µs 1 µs resolution (same percentile as the old sorted vector), above 256 µs steps
// (up to ~16.8 s). Memory does not grow in long (soak) runs.
struct Lat {
    static constexpr size_t kFine = 16384, kCoarse = 65536;
    static constexpr unsigned kShift = 8;
    std::vector<uint64_t> h = std::vector<uint64_t>(kFine + kCoarse, 0);
    uint64_t recv = 0;
    uint32_t mx = 0;
    static size_t bucket(uint32_t us) {
        return us < kFine ? us : std::min<size_t>(kFine + ((us - kFine) >> kShift), kFine + kCoarse - 1);
    }
    static uint32_t value(size_t b) { return b < kFine ? uint32_t(b) : uint32_t(kFine + ((b - kFine) << kShift)); }
    void addUs(uint32_t us) { ++recv; ++h[bucket(us)]; mx = std::max(mx, us); }
    void add(uint64_t sentNs, uint64_t now) {
        addUs(uint32_t(std::min<uint64_t>(now > sentNs ? (now - sentNs) / 1000 : 0, 0xFFFFFFFF)));
    }
    uint32_t pct(double p) const {
        if (!recv) return 0;
        const uint64_t k = std::min<uint64_t>(recv - 1, uint64_t(p * double(recv)));
        uint64_t cum = 0;
        for (size_t b = 0; b < h.size(); ++b) {
            cum += h[b];
            if (cum > k) return std::min(value(b), mx);
        }
        return mx;
    }
    void reset() { std::fill(h.begin(), h.end(), 0); recv = 0; mx = 0; }
    std::string json(const char* name, uint64_t expected) const {
        char b[384];
        std::snprintf(b, sizeof b,
                      "\"%s\":{\"expected\":%llu,\"recv\":%llu,\"loss_pct\":%.3f,\"p50_us\":%u,\"p95_us\":%u,\"p99_us\":%u,\"max_us\":%u}",
                      name, (unsigned long long)expected, (unsigned long long)recv,
                      expected ? 100.0 * (1.0 - double(recv) / double(expected)) : 0.0, pct(0.50), pct(0.95), pct(0.99), mx);
        return b;
    }
};

} // namespace

int main(int argc, char** argv) {
    Opts o;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string k = argv[i], v = argv[i + 1];
        if (k == "--host") o.host = v;
        else if (k == "--port") o.port = std::atoi(v.c_str());
        else if (k == "--pass") o.pass = v;
        else if (k == "--clients") o.clients = std::atoi(v.c_str());
        else if (k == "--speakers") o.speakers = std::atoi(v.c_str());
        else if (k == "--duration") o.duration = std::atoi(v.c_str());
        else if (k == "--server-pid") o.serverPid = std::atoi(v.c_str());
        else if (k == "--video-pps") o.videoPps = std::atoi(v.c_str());
        else if (k == "--video-subs") o.videoSubs = std::atoi(v.c_str());
        else if (k == "--publishers") o.publishers = std::max(1, std::atoi(v.c_str()));
        else if (k == "--video-fps") o.videoFps = std::max(1, std::atoi(v.c_str()));
        else if (k == "--nack-pps") o.nackPps = std::atoi(v.c_str());
        else if (k == "--stream-audio") o.streamAudio = v == "1";
        else if (k == "--secure") o.secure = v == "1";
        else if (k == "--storm-rate") o.stormRate = std::max(0, std::atoi(v.c_str()));
        else if (k == "--chat-rate") o.chatRate = std::max(0, std::atoi(v.c_str()));
        else if (k == "--hist-rate") o.histRate = std::max(0, std::atoi(v.c_str()));
        else if (k == "--dm-rate") o.dmRate = std::max(0, std::atoi(v.c_str()));
        else if (k == "--room") o.room = uint32_t(std::atoi(v.c_str()));
        else if (k == "--hist-max-id") o.histMaxId = std::strtoull(v.c_str(), nullptr, 10);
        else if (k == "--rooms") o.rooms = std::max(1, std::atoi(v.c_str()));
        else if (k == "--room-base") o.roomBase = std::max(1, std::atoi(v.c_str()));
        else if (k == "--per-publisher-pps") o.perPubPps = v == "1";
        else if (k == "--no-join") o.join = v != "1";
        else if (k == "--sub-churn") o.subChurnS = std::max(0.0, std::atof(v.c_str()));
        else if (k == "--pub-churn") o.pubChurnS = std::max(0.0, std::atof(v.c_str()));
        else if (k == "--loss") o.lossPct = std::clamp(std::atof(v.c_str()), 0.0, 100.0);
        else if (k == "--dup") o.dupPct = std::clamp(std::atof(v.c_str()), 0.0, 100.0);
        else if (k == "--reorder") o.reorderPct = std::clamp(std::atof(v.c_str()), 0.0, 100.0);
        else if (k == "--delay-ms") o.delayMs = std::clamp(std::atoi(v.c_str()), 0, 5000);
        else if (k == "--jitter-ms") o.jitterMs = std::clamp(std::atoi(v.c_str()), 0, 5000);
        else if (k == "--report-file") o.reportFile = v;
        else if (k == "--report-interval") o.reportIntervalS = std::max(0.0, std::atof(v.c_str()));
        else if (k == "--ping-interval-ms") o.pingIntervalMs = std::max(50, std::atoi(v.c_str()));
        else { std::printf("{\"error\":\"unknown option %s\"}\n", k.c_str()); return 2; }
    }
    o.clients = std::max(1, o.clients);
    o.speakers = std::clamp(o.speakers, 0, o.clients);
    o.videoSubs = std::clamp(o.videoSubs, 0, o.clients - 1);
    o.rooms = std::clamp(o.rooms, 1, o.clients);
    if (!o.join) o.speakers = 0;   // odada olmayan istemcinin sesi iletilmez
    gImp.loss = o.lossPct / 100.0;
    gImp.dup = o.dupPct / 100.0;
    gImp.reorder = o.reorderPct / 100.0;
    gImp.delayNs = uint64_t(o.delayMs) * 1000000ull;
    gImp.jitterNs = uint64_t(o.jitterMs) * 1000000ull;
    gImp.active = gImp.loss > 0 || gImp.dup > 0 || gImp.reorder > 0 || gImp.delayNs || gImp.jitterNs;
    ::signal(SIGINT, onSignal);
    ::signal(SIGTERM, onSignal);
    ::signal(SIGPIPE, SIG_IGN);

    std::vector<Client> cs(size_t(o.clients));
    const std::string tag = std::to_string(getpid() % 100000);
    std::vector<uint32_t> loginUs;   // TCP + (TLS) + authentication + UDP Hello
    for (int i = 0; i < o.clients; ++i) {
        cs[size_t(i)].idx = i;
        if (gStop) { std::printf("{\"error\":\"stopped during setup\"}\n"); return 3; }
        const uint64_t c0 = nowNs();
        if (!connectClient(cs[size_t(i)], o, "b" + tag + "_" + std::to_string(i))) {
            std::printf("{\"error\":\"client %d could not connect\"}\n", i);
            return 2;
        }
        loginUs.push_back(uint32_t((nowNs() - c0) / 1000));
    }

    // ---- roles: client i -> room i % R. In the room: first S speakers, first P broadcasters, 1..V viewers (old layout with R=1)
    const int R = o.rooms;
    std::vector<std::vector<int>> members(static_cast<size_t>(R));
    for (auto& c : cs) { c.room = c.idx % R; members[size_t(c.room)].push_back(c.idx); }
    struct Speaker { int idx; uint16_t tag; };
    std::vector<Speaker> speakers;
    struct Pub {
        int idx;
        uint32_t frameId = 1;
        uint16_t frag = 0;
        bool active = true, churn = false;
        std::vector<int> subs;
        std::vector<char> on;   // is the subscription on (expected packet counting)
    };
    std::vector<Pub> pubs;
    std::vector<char> churner(static_cast<size_t>(o.clients), 0);
    const bool video = o.videoPps > 0 && o.clients >= 2;
    const bool streaming = video || o.streamAudio;
    for (int r = 0; r < R; ++r) {
        const auto& m = members[size_t(r)];
        const int spk = std::min(o.speakers, int(m.size()));
        for (int k = 0; k < spk; ++k) speakers.push_back({m[size_t(k)], uint16_t(speakers.size())});
        if (!streaming) continue;
        const int np = std::min(o.publishers, int(m.size()));
        const int ns = std::min(o.videoSubs, int(m.size()) - 1);
        for (int k = 0; k < np; ++k) {
            Pub p;
            p.idx = m[size_t(k)];
            for (int i = 1; i <= ns; ++i) if (i != k) p.subs.push_back(m[size_t(i)]);
            p.on.assign(p.subs.size(), 1);
            pubs.push_back(std::move(p));
        }
        if (o.subChurnS > 0 && ns >= 2) churner[size_t(m[size_t(ns)])] = 1;   // last viewer of the room
    }
    if (o.pubChurnS > 0) for (size_t k = 1; k < pubs.size(); ++k) pubs[k].churn = true;   // client 0's stream is constant
    std::unordered_map<uint32_t, int> pubByUid;
    for (size_t k = 0; k < pubs.size(); ++k) pubByUid[cs[size_t(pubs[k].idx)].uid] = int(k);
    auto stable = [&](int pi, int sub) { return !pubs[size_t(pi)].churn && !churner[size_t(sub)]; };

    if (o.join)
        for (auto& c : cs) { std::vector<uint8_t> p; put32(p, uint32_t(o.roomBase + c.room)); sendFrame(c.tcp, 3, p); }
    std::vector<uint8_t> startPayload;
    put16(startPayload, 1920); put16(startPayload, 1080);
    startPayload.push_back(uint8_t(std::min(o.videoFps, 240))); startPayload.push_back(o.streamAudio ? 1 : 0);
    if (streaming) {
        for (auto& p : pubs) sendFrame(cs[size_t(p.idx)].tcp, 7, startPayload);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        for (auto& p : pubs)
            for (int s : p.subs) { std::vector<uint8_t> q; put32(q, cs[size_t(p.idx)].uid); sendFrame(cs[size_t(s)].tcp, 9, q); }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    const int ep = epoll_create1(0);
    for (auto& c : cs) {
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.u32 = uint32_t(c.idx);
        epoll_ctl(ep, EPOLL_CTL_ADD, c.udp, &ev);
    }

    // total and window (interim report) measurements
    Lat voice, vid, vidStable, sa, rtx, pong;
    Lat wVoice, wVid, wStable, wSa, wPong;
    Lat genLag, wGenLag;   // delay of the voice tick from its planned time: generator saturation indicator (not busy loop CPU)
    const bool perRoom = R > 1;
    const int roomsTracked = perRoom ? std::min(R, 32) : 0;
    std::vector<Lat> roomVoice(static_cast<size_t>(roomsTracked));
    std::vector<uint64_t> roomExp(static_cast<size_t>(roomsTracked), 0);
    struct Cnt {
        uint64_t sentVoice = 0, sentVoice0 = 0, sentVideo = 0, sentSa = 0, sentNack = 0, sentChat = 0, sentHist = 0, sentDm = 0;
        uint64_t expVoice = 0, expVid = 0, expStable = 0, expSa = 0, subEvents = 0, pubEvents = 0;
    } C, Cs;
    uint64_t voiceFromStreamer = 0;   // received copies of speaker 0's (= client 0 = broadcaster of room 0) voice
    uint64_t tcpDead = 0;
    std::mt19937 rng(42);
    // handshake storm: connect-close on a separate thread (no authentication)
    std::atomic<bool> stormStop{false};
    std::vector<uint32_t> stormUs;
    uint64_t stormFail = 0;
    std::thread storm;
    if (o.secure && o.stormRate > 0) {
        storm = std::thread([&] {
            SSL_CTX* ctx = tlsContext();
            uint64_t next = nowNs();
            while (!stormStop.load()) {
                const uint64_t s0 = nowNs();
                const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
                timeval tv{2, 0};
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
                sockaddr_in a{};
                a.sin_family = AF_INET;
                a.sin_port = htons(uint16_t(o.port));
                inet_pton(AF_INET, o.host.c_str(), &a.sin_addr);
                bool ok = false;
                if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
                    SSL* ssl = SSL_new(ctx);
                    SSL_set_fd(ssl, fd);
                    ok = SSL_connect(ssl) == 1;
                    SSL_free(ssl);
                }
                ::close(fd);
                if (ok) stormUs.push_back(uint32_t((nowNs() - s0) / 1000));
                else ++stormFail;
                next += 1000000000ull / uint64_t(o.stormRate);
                const uint64_t n = nowNs();
                if (next > n) std::this_thread::sleep_for(std::chrono::nanoseconds(next - n));
            }
        });
    }
    const auto p0 = sampleProc(o.serverPid);
    const auto e0 = udpErrors();
    const uint64_t t0 = nowNs(), tEnd = t0 + uint64_t(o.duration) * 1000000000ull;
    uint64_t nextVoice = t0, nextPing = t0, nextPing0 = t0, lastPongNs = t0;
    const uint64_t never = ~0ull;
    const uint64_t subChurnNs = uint64_t(o.subChurnS * 1e9), pubChurnNs = uint64_t(o.pubChurnS * 1e9);
    uint64_t nextSubChurn = subChurnNs ? t0 + subChurnNs : never, nextPubChurn = pubChurnNs ? t0 + pubChurnNs : never;
    bool subOff = false, pubOff = false;
    std::vector<std::pair<uint64_t, int>> resub;   // (time, broadcaster order): viewers subscribe to the restarted stream
    double videoCredit = 0, nackCredit = 0, chatCredit = 0, histCredit = 0, dmCredit = 0;
    uint64_t lastVideoTick = t0, lastLoadTick = t0;
    uint32_t voiceSeq = 0;
    size_t rr = 0;
    const uint16_t fragsPerFrame = uint16_t(std::max(1, o.videoPps / o.videoFps));
    uint8_t pkt[1200];
    uint8_t rbuf[2048];
    std::vector<uint8_t> tcpBuf(65536);

    // ---- interim report (JSONL, fsync per line): in a long run the data up to then stays on disk even if the computer shuts down
    FILE* rep = o.reportFile.empty() ? nullptr : std::fopen(o.reportFile.c_str(), "a");
    const uint64_t repNs = uint64_t(o.reportIntervalS * 1e9);
    uint64_t nextReport = rep && repNs ? t0 + repNs : never, wStart = t0;
    ProcSample wProc = p0;
    UdpErr wUdp = e0;
    const long tick = sysconf(_SC_CLK_TCK);
    auto writeReport = [&](uint64_t now, bool final) {
        if (!rep) return;
        const auto ps = sampleProc(o.serverPid);
        const auto ue = udpErrors();
        const double ws = std::max(1e-9, double(now - wStart) / 1e9);
        const double cpu = o.serverPid > 0 ? 100.0 * double(ps.cpuTicks - wProc.cpuTicks) / double(tick) / ws : -1;
        const auto wallMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::string line = "{\"type\":\"" + std::string(final ? "final" : "window") + "\",\"unix_ms\":" + std::to_string(wallMs) +
                           ",\"elapsed_s\":" + std::to_string(double(now - t0) / 1e9) + ",\"window_s\":" + std::to_string(ws) + ",";
        line += wVoice.json("voice", C.expVoice - Cs.expVoice) + "," + wVid.json("video", C.expVid - Cs.expVid) + "," +
                wStable.json("video_stable", C.expStable - Cs.expStable) + "," + wSa.json("stream_audio", C.expSa - Cs.expSa) + ",";
        char b[1024];
        std::snprintf(b, sizeof b,
                      "\"pong\":{\"n\":%llu,\"p50_us\":%u,\"p99_us\":%u,\"max_us\":%u,\"age_ms\":%llu},"
                      "\"gen_lag\":{\"p99_us\":%u,\"max_us\":%u},"
                      "\"sent\":{\"voice\":%llu,\"video\":%llu,\"stream_audio\":%llu,\"nack\":%llu,\"chat\":%llu,\"history\":%llu,\"dm_list\":%llu},"
                      "\"churn\":{\"sub_events\":%llu,\"pub_events\":%llu},\"tcp_dead\":%llu,"
                      "\"imp\":{\"dropped\":%llu,\"duplicated\":%llu,\"reordered\":%llu,\"held_max\":%zu},"
                      "\"server\":{\"cpu_pct\":%.2f,\"rss_kb\":%ld,\"hwm_kb\":%ld,\"threads\":%ld,\"fds\":%ld},"
                      "\"os_udp\":{\"rcvbuf_errors\":%llu,\"sndbuf_errors\":%llu}}\n",
                      (unsigned long long)wPong.recv, wPong.pct(0.5), wPong.pct(0.99), wPong.mx,
                      (unsigned long long)((now - lastPongNs) / 1000000), wGenLag.pct(0.99), wGenLag.mx,
                      (unsigned long long)(C.sentVoice - Cs.sentVoice), (unsigned long long)(C.sentVideo - Cs.sentVideo),
                      (unsigned long long)(C.sentSa - Cs.sentSa), (unsigned long long)(C.sentNack - Cs.sentNack),
                      (unsigned long long)(C.sentChat - Cs.sentChat), (unsigned long long)(C.sentHist - Cs.sentHist),
                      (unsigned long long)(C.sentDm - Cs.sentDm), (unsigned long long)C.subEvents, (unsigned long long)C.pubEvents,
                      (unsigned long long)tcpDead, (unsigned long long)gImp.dropped, (unsigned long long)gImp.duplicated,
                      (unsigned long long)gImp.reordered, gImp.maxHeld, cpu, ps.rssKb, ps.hwmKb, ps.threads, ps.fds,
                      (unsigned long long)(ue.rcvbuf - wUdp.rcvbuf), (unsigned long long)(ue.sndbuf - wUdp.sndbuf));
        line += b;
        std::fputs(line.c_str(), rep);
        std::fflush(rep);
        ::fsync(::fileno(rep));
        wVoice.reset(); wVid.reset(); wStable.reset(); wSa.reset(); wPong.reset(); wGenLag.reset();
        Cs = C;
        wProc = ps;
        wUdp = ue;
        wStart = now;
    };

    auto drainUdp = [&](uint64_t untilNs) {
        epoll_event evs[64];
        for (;;) {
            const uint64_t n0 = nowNs();
            if (gImp.active) flushHeld(n0);
            if (n0 >= untilNs) break;
            const int to = int(std::min<uint64_t>((untilNs - n0) / 1000000, 1));
            const int n = epoll_wait(ep, evs, 64, to);
            if (n <= 0) continue;
            for (int k = 0; k < n; ++k) {
                Client& c = cs[evs[k].data.u32];
                for (;;) {
                    const ssize_t r = udpRecv(c, rbuf, sizeof rbuf);
                    if (r < 0) break;
                    if (r == 0) continue;
                    const uint64_t now = nowNs();
                    const uint8_t type = rbuf[1];
                    if ((type == 3 || type == 4) && r >= 15 + 16 && rbuf[15] == 'S' && rbuf[16] == 'B') {
                        const uint64_t sent = get64(rbuf + 23);
                        if (type == 3) {
                            voice.add(sent, now);
                            wVoice.add(sent, now);
                            if (c.room < roomsTracked) roomVoice[size_t(c.room)].add(sent, now);
                            if (get16(rbuf + 17) == 0) ++voiceFromStreamer;
                        } else {
                            sa.add(sent, now);
                            wSa.add(sent, now);
                        }
                    } else if (type == 5 && r >= 22 + 10 && rbuf[22] == 'S' && rbuf[23] == 'B') {
                        const uint64_t sent = get64(rbuf + 24);
                        if (rbuf[16] & 4) { rtx.add(sent, now); continue; }
                        vid.add(sent, now);
                        wVid.add(sent, now);
                        const auto it = pubByUid.find(get32(rbuf + 4));
                        if (it != pubByUid.end() && stable(it->second, c.idx)) { vidStable.add(sent, now); wStable.add(sent, now); }
                    }
                }
            }
        }
    };

    auto subscribe = [&](int pi, size_t s, bool on) {
        Pub& P = pubs[size_t(pi)];
        std::vector<uint8_t> q;
        put32(q, cs[size_t(P.idx)].uid);
        sendFrame(cs[size_t(P.subs[s])].tcp, on ? 9 : 10, q);
        P.on[s] = on ? 1 : 0;
    };

    while (nowNs() < tEnd && !gStop) {
        const uint64_t now = nowNs();
        // voice: 1 packet from each speaker every 20 ms (+ stream audio). With video the voice packet
        // is sent in the middle of the millisecond video burst (interleaving as in the real client).
        const bool voiceDue = now >= nextVoice;
        bool voiceSent = false;
        auto sendVoiceTick = [&] {
            voiceSent = true;
            {
                const uint64_t t = nowNs(), lagUs = t > nextVoice ? (t - nextVoice) / 1000 : 0;
                genLag.addUs(uint32_t(std::min<uint64_t>(lagUs, 0xFFFFFFFF)));
                wGenLag.addUs(uint32_t(std::min<uint64_t>(lagUs, 0xFFFFFFFF)));
            }
            nextVoice += 20000000ull;
            for (const auto& sp : speakers) {
                Client& c = cs[size_t(sp.idx)];
                std::memset(pkt, 0x55, 15 + 160);
                pkt[0] = 0xA7; pkt[1] = 3; pkt[2] = pkt[3] = 0;
                w32(pkt + 4, c.uid);
                w16(pkt + 8, uint16_t(voiceSeq));
                w32(pkt + 10, voiceSeq * 960);
                pkt[14] = 1;
                pkt[15] = 'S'; pkt[16] = 'B'; w16(pkt + 17, sp.tag); w32(pkt + 19, voiceSeq); w64(pkt + 23, nowNs());
                if (udpSend(c, pkt, 15 + 160)) {
                    ++C.sentVoice;
                    const uint64_t e = members[size_t(c.room)].size() - 1;
                    C.expVoice += e;
                    if (c.room < roomsTracked) roomExp[size_t(c.room)] += e;
                    if (sp.tag == 0) ++C.sentVoice0;
                }
            }
            if (o.streamAudio) {
                for (auto& P : pubs) {
                    if (!P.active) continue;
                    std::memset(pkt, 0x66, 15 + 240);
                    pkt[0] = 0xA7; pkt[1] = 4; pkt[2] = pkt[3] = 0;
                    w32(pkt + 4, cs[size_t(P.idx)].uid);
                    w16(pkt + 8, uint16_t(voiceSeq)); w32(pkt + 10, voiceSeq * 960); pkt[14] = 0;
                    pkt[15] = 'S'; pkt[16] = 'B'; w16(pkt + 17, 0); w32(pkt + 19, voiceSeq); w64(pkt + 23, nowNs());
                    if (udpSend(cs[size_t(P.idx)], pkt, 15 + 240)) {
                        ++C.sentSa;
                        for (char on : P.on) C.expSa += on ? 1 : 0;
                    }
                }
            }
            ++voiceSeq;
        };
        if (voiceDue && !video) sendVoiceTick();
        // video: packets accumulated every 1 ms according to target pps
        if (video) {
            int activeN = 0;
            for (const auto& P : pubs) activeN += P.active ? 1 : 0;
            const double rate = activeN == 0 ? 0.0 : (o.perPubPps ? double(o.videoPps) * activeN : double(o.videoPps));
            videoCredit += double(now - lastVideoTick) * 1e-9 * rate;
            nackCredit += double(now - lastVideoTick) * 1e-9 * o.nackPps;
            lastVideoTick = now;
            if (activeN == 0) videoCredit = 0;
            const double half = videoCredit / 2;
            while (videoCredit >= 1.0) {
                if (voiceDue && !voiceSent && videoCredit <= half) sendVoiceTick();
                videoCredit -= 1.0;
                do { rr = (rr + 1) % pubs.size(); } while (!pubs[rr].active);   // rotating (active broadcasters)
                Pub& P = pubs[rr];
                std::memset(pkt, 0x77, sizeof pkt);
                pkt[0] = 0xA7; pkt[1] = 5; pkt[2] = pkt[3] = 0;
                w32(pkt + 4, cs[size_t(P.idx)].uid);
                w32(pkt + 8, P.frameId); w16(pkt + 12, P.frag); w16(pkt + 14, fragsPerFrame);
                pkt[16] = P.frag == 0 && P.frameId % 600 == 1 ? 1 : 0; pkt[17] = 0; w32(pkt + 18, uint32_t(now / 1000000));
                pkt[22] = 'S'; pkt[23] = 'B'; w64(pkt + 24, nowNs());
                if (udpSend(cs[size_t(P.idx)], pkt, sizeof pkt)) {
                    ++C.sentVideo;
                    for (size_t s = 0; s < P.subs.size(); ++s)
                        if (P.on[s]) {
                            ++C.expVid;
                            if (stable(int(rr), P.subs[s])) ++C.expStable;
                        }
                }
                if (++P.frag >= fragsPerFrame) { P.frag = 0; ++P.frameId; }
            }
            if (voiceDue && !voiceSent) sendVoiceTick();   // no video this round
            // NACK: viewers ask for random chunks of the last ~10 frames (random active broadcaster)
            while (nackCredit >= 1.0 && !pubs.empty()) {
                nackCredit -= 1.0;
                const size_t pi = rng() % uint32_t(pubs.size());
                Pub& P = pubs[pi];
                if (!P.active || P.subs.empty()) continue;
                const size_t s = rng() % uint32_t(P.subs.size());
                if (!P.on[s]) continue;
                Client& sub = cs[size_t(P.subs[s])];
                uint8_t nk[8 + 12];
                nk[0] = 0xA7; nk[1] = 8; nk[2] = nk[3] = 0;
                w32(nk + 4, sub.uid);
                w32(nk + 8, cs[size_t(P.idx)].uid);
                w32(nk + 12, P.frameId > 10 ? P.frameId - 1 - rng() % 10 : 1);
                w16(nk + 16, 1);
                w16(nk + 18, uint16_t(rng() % fragsPerFrame));
                if (udpSend(sub, nk, sizeof nk)) ++C.sentNack;
            }
        }
        // viewer / broadcaster churn (join-leave, stream start-stop)
        if (now >= nextSubChurn) {
            nextSubChurn += subChurnNs;
            subOff = !subOff;
            ++C.subEvents;
            for (size_t pi = 0; pi < pubs.size(); ++pi)
                if (pubs[pi].active)
                    for (size_t s = 0; s < pubs[pi].subs.size(); ++s)
                        if (churner[size_t(pubs[pi].subs[s])]) subscribe(int(pi), s, !subOff);
        }
        if (now >= nextPubChurn) {
            nextPubChurn += pubChurnNs;
            pubOff = !pubOff;
            ++C.pubEvents;
            for (size_t pi = 0; pi < pubs.size(); ++pi) {
                Pub& P = pubs[pi];
                if (!P.churn) continue;
                if (pubOff) {
                    sendFrame(cs[size_t(P.idx)].tcp, 8, {});
                    P.active = false;
                    std::fill(P.on.begin(), P.on.end(), 0);
                } else {
                    sendFrame(cs[size_t(P.idx)].tcp, 7, startPayload);
                    P.active = true;
                    resub.push_back({now + 100000000ull, int(pi)});   // let the server process StreamStart
                }
            }
        }
        for (size_t k = 0; k < resub.size();) {
            if (resub[k].first > now) { ++k; continue; }
            const int pi = resub[k].second;
            if (pubs[size_t(pi)].active)
                for (size_t s = 0; s < pubs[size_t(pi)].subs.size(); ++s)
                    if (!churner[size_t(pubs[size_t(pi)].subs[s])] || !subOff) subscribe(pi, s, true);
            resub.erase(resub.begin() + long(k));
        }
        // storage load: chat writes, history paging (random depth), DM list — together with media on the single server loop
        {
            const double dt = double(now - lastLoadTick) * 1e-9;
            lastLoadTick = now;
            chatCredit += dt * o.chatRate; histCredit += dt * o.histRate; dmCredit += dt * o.dmRate;
            while (chatCredit >= 1.0) {
                chatCredit -= 1.0;
                std::vector<uint8_t> p;
                put32(p, o.room);
                putStr(p, "yuk testi mesaji " + std::to_string(C.sentChat) + " — Türkçe karakterler: çğıöşü");
                if (sendFrame(cs[size_t(rng() % uint32_t(o.clients))].tcp, 5, p)) ++C.sentChat;
            }
            while (histCredit >= 1.0) {
                histCredit -= 1.0;
                std::vector<uint8_t> p;
                put32(p, o.room);
                put64(p, o.histMaxId ? 1 + rng() % o.histMaxId : 0);
                if (sendFrame(cs[size_t(rng() % uint32_t(o.clients))].tcp, 13, p)) ++C.sentHist;
            }
            while (dmCredit >= 1.0) {
                dmCredit -= 1.0;
                if (sendFrame(cs[size_t(rng() % uint32_t(o.clients))].tcp, 18, {})) ++C.sentDm;
            }
        }
        // TCP: drain (so the server queue does not fill); client 0's frames are parsed for Pong
        for (auto& c : cs) {
            if (c.dead) continue;
            if (!tcpDrain(c.tcp, tcpBuf, c.idx == 0 ? &c.rx : nullptr)) { c.dead = true; ++tcpDead; }
        }
        {
            auto& rx = cs[0].rx;
            size_t off = 0;
            while (rx.size() - off >= 6) {
                const uint32_t len = get32(rx.data() + off);
                if (rx.size() - off < 4 + size_t(len)) break;
                if (get16(rx.data() + off + 4) == 111 && len >= 2 + 8) {
                    const uint64_t echoedUs = get64(rx.data() + off + 6), nowUs = nowNs() / 1000;
                    if (echoedUs <= nowUs) {
                        pong.addUs(uint32_t(std::min<uint64_t>(nowUs - echoedUs, 0xFFFFFFFF)));
                        wPong.addUs(uint32_t(std::min<uint64_t>(nowUs - echoedUs, 0xFFFFFFFF)));
                        lastPongNs = nowNs();
                    }
                }
                off += 4 + size_t(len);
            }
            rx.erase(rx.begin(), rx.begin() + long(off));
        }
        if (now >= nextPing) {   // other clients: keepalive every 10 s
            nextPing += 10000000000ull;
            for (auto& c : cs)
                if (c.idx != 0 && !c.dead) { std::vector<uint8_t> p; put64(p, now / 1000000); sendFrame(c.tcp, 12, p); }
        }
        if (now >= nextPing0) {   // client 0: control response time (µs timestamp)
            nextPing0 += uint64_t(o.pingIntervalMs) * 1000000ull;
            std::vector<uint8_t> p;
            put64(p, nowNs() / 1000);
            if (!cs[0].dead) sendFrame(cs[0].tcp, 12, p);
        }
        if (now >= nextReport) {
            nextReport += repNs;
            writeReport(now, false);
        }
        drainUdp(std::min<uint64_t>(now + 1000000ull, tEnd));
    }
    flushHeld(0, true);
    drainUdp(nowNs() + uint64_t(500000000));   // late arrivals
    writeReport(nowNs(), true);
    if (rep) std::fclose(rep);

    stormStop = true;
    if (storm.joinable()) storm.join();
    const auto p1 = sampleProc(o.serverPid);
    const auto e1 = udpErrors();
    const double secs = double(nowNs() - t0) / 1e9;
    const double cpuPct = o.serverPid > 0 ? 100.0 * double(p1.cpuTicks - p0.cpuTicks) / double(tick) / secs : -1;

    std::printf("{\"synthetic\":true,\"publishers\":%zu,\"clients\":%d,\"speakers\":%zu,\"video_pps\":%d,\"video_subs\":%d,\"nack_pps\":%d,"
                "\"stream_audio\":%s,\"duration_s\":%.2f,\"interrupted\":%s,\"rooms\":%d,\"per_publisher_pps\":%s,\"joined\":%s,"
                "\"sent\":{\"voice\":%llu,\"video\":%llu,\"stream_audio\":%llu,\"nack\":%llu,"
                "\"chat\":%llu,\"history\":%llu,\"dm_list\":%llu},",
                pubs.size(), o.clients, speakers.size(), o.videoPps, o.videoSubs, o.nackPps, o.streamAudio ? "true" : "false", secs,
                gStop ? "true" : "false", R, o.perPubPps ? "true" : "false", o.join ? "true" : "false",
                (unsigned long long)C.sentVoice, (unsigned long long)C.sentVideo, (unsigned long long)C.sentSa,
                (unsigned long long)C.sentNack, (unsigned long long)C.sentChat, (unsigned long long)C.sentHist,
                (unsigned long long)C.sentDm);
    const uint64_t expStreamerVoice = C.sentVoice0 * uint64_t(members[0].size() - 1);
    std::printf("%s,%s,%s,%s,\"rtx\":{\"recv\":%llu},\"voice_speaker0_loss_pct\":%.3f,", voice.json("voice", C.expVoice).c_str(),
                vid.json("video", C.expVid).c_str(), vidStable.json("video_stable", C.expStable).c_str(),
                sa.json("stream_audio", C.expSa).c_str(), (unsigned long long)rtx.recv,
                expStreamerVoice ? 100.0 * (1.0 - double(voiceFromStreamer) / double(expStreamerVoice)) : 0.0);
    if (perRoom) {
        std::printf("\"per_room\":[");
        for (int r = 0; r < roomsTracked; ++r)
            std::printf("%s{\"room\":%d,\"members\":%zu,%s}", r ? "," : "", r + 1, members[size_t(r)].size(),
                        roomVoice[size_t(r)].json("voice", roomExp[size_t(r)]).c_str());
        std::printf("],");
    }
    std::printf("\"gen_lag\":{\"p99_us\":%u,\"max_us\":%u},", genLag.pct(0.99), genLag.mx);
    std::printf("\"pong\":{\"n\":%llu,\"p50_us\":%u,\"p99_us\":%u,\"max_us\":%u},\"churn\":{\"sub_events\":%llu,\"pub_events\":%llu},"
                "\"tcp_dead\":%llu,\"imp\":{\"dropped\":%llu,\"duplicated\":%llu,\"reordered\":%llu,\"held_max\":%zu},",
                (unsigned long long)pong.recv, pong.pct(0.5), pong.pct(0.99), pong.mx, (unsigned long long)C.subEvents,
                (unsigned long long)C.pubEvents, (unsigned long long)tcpDead, (unsigned long long)gImp.dropped,
                (unsigned long long)gImp.duplicated, (unsigned long long)gImp.reordered, gImp.maxHeld);
    auto pctOf = [](std::vector<uint32_t>& v, double p) {
        std::sort(v.begin(), v.end());
        return v.empty() ? 0u : v[std::min(v.size() - 1, size_t(p * double(v.size())))];
    };
    std::printf("\"secure\":%s,\"login\":{\"p50_us\":%u,\"p95_us\":%u},\"storm\":{\"rate\":%d,\"ok\":%zu,\"fail\":%llu,\"p50_us\":%u,\"p95_us\":%u},",
                o.secure ? "true" : "false", pctOf(loginUs, 0.5), pctOf(loginUs, 0.95), o.stormRate, stormUs.size(),
                (unsigned long long)stormFail, pctOf(stormUs, 0.5), pctOf(stormUs, 0.95));
    std::printf("\"server\":{\"cpu_pct\":%.1f,\"rss_kb_start\":%ld,\"rss_kb_end\":%ld,\"hwm_kb\":%ld,\"threads\":%ld,\"fds\":%ld},"
                "\"os_udp\":{\"rcvbuf_errors\":%llu,\"sndbuf_errors\":%llu}}\n",
                cpuPct, p0.rssKb, p1.rssKb, p1.hwmKb, p1.threads, p1.fds, (unsigned long long)(e1.rcvbuf - e0.rcvbuf),
                (unsigned long long)(e1.sndbuf - e0.sndbuf));
    std::fflush(stdout);
    for (auto& c : cs) { ::close(c.udp); ::close(c.tcp); }
    return 0;
}
