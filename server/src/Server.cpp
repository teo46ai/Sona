#include "Server.h"
#include "IdentityPolicy.h"
#include "IpKey.h"

#include "Sha256.h"

#include <openssl/crypto.h>
#include <sys/stat.h>
#include <openssl/rand.h>

#include <cstdarg>
#ifdef __linux__
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <cctype>
#include <csignal>
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdio>
#include <ctime>
#include <sstream>
#include <fstream>

// defined with the other chat text helpers below
static bool trimHistoryBytes(std::deque<proto::ChatEntry>& h);

using asio::ip::tcp;
using asio::ip::udp;

namespace {
constexpr size_t kMaxOutBytes = 16 * 1024 * 1024;      // slow client limit
constexpr auto kHandshakeTimeout = std::chrono::seconds(10);
constexpr auto kIdleTimeout = std::chrono::seconds(45);
// Limits on unauthenticated (handshaking) connections: per IP and total
constexpr size_t kMaxPendingPerIp = 16;   // simultaneous sign-ins behind the same NAT (measured with 14)
constexpr size_t kMaxPending = 64;
constexpr auto kKeyForwardInterval = std::chrono::milliseconds(200);
constexpr int kMaxFailures = 5;
constexpr auto kBanTime = std::chrono::seconds(60);
constexpr auto kUploadExpiry = std::chrono::hours(72);
constexpr uint64_t kActivitySessionBytes = 512ull << 20;   // disk limit of an activity session

// Authentication nonce and session tokens must be unpredictable: OpenSSL CSPRNG.
// Without randomness we do not continue with a weak value.
uint64_t secureRandom64() {
    uint64_t v = 0;
    if (RAND_bytes(reinterpret_cast<unsigned char*>(&v), sizeof(v)) != 1) {
        std::fprintf(stderr, "ERROR: could not generate secure random numbers\n");
        std::abort();
    }
    return v;
}

uint64_t nowMs() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

std::string cleanIp(const asio::ip::address& a) {
    std::string s = a.to_string();
    if (s.rfind("::ffff:", 0) == 0) s = s.substr(7);
    return s;
}

std::string lowerAscii(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// Remove control characters (except \n), trim leading/trailing spaces
std::string sanitize(const std::string& in, bool allowNewline) {
    std::string o;
    o.reserve(in.size());
    for (unsigned char c : in) {
        if (c == '\n' && allowNewline) o += char(c);
        else if (c == '\t') o += ' ';
        else if (c >= 0x20 && c != 0x7F) o += char(c);
    }
    return Config::trim(o);
}

bool validUtf8(const std::string& s) {
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t extra;
        if (c < 0x80) extra = 0;
        else if ((c >> 5) == 0x6) extra = 1;
        else if ((c >> 4) == 0xE) extra = 2;
        else if ((c >> 3) == 0x1E) extra = 3;
        else return false;
        if (i + extra >= n) return false;
        for (size_t k = 1; k <= extra; ++k)
            if ((static_cast<unsigned char>(s[i + k]) >> 6) != 0x2) return false;
        i += extra + 1;
    }
    return true;
}

// Strip path separators and dangerous characters from a file name
std::string safeFileName(const std::string& in) {
    std::string o;
    for (unsigned char c : in) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|')
            o += '_';
        else
            o += char(c);
    }
    o = Config::trim(o);
    while (!o.empty() && (o.front() == '.')) o.erase(o.begin());
    if (o.size() > 200) o = o.substr(o.size() - 200);
    if (o.empty() || !validUtf8(o)) o = "dosya";
    return o;
}

std::string fnvHex(const std::vector<uint8_t>& b) {
    uint32_t h = 2166136261u;
    for (uint8_t c : b) { h ^= c; h *= 16777619u; }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08x", h);
    return buf;
}

bool validPreset(const std::string& d) {
    if (d.empty()) return true;
    if (d.rfind("preset:", 0) != 0 || d.size() > 10) return false;
    try { const int n = std::stoi(d.substr(7)); return n >= 0 && n < 100; } catch (...) { return false; }
}
} // namespace

#ifdef SONA_PRESENTATION
static constexpr bool kPresentationEnabled = true;
#else
static constexpr bool kPresentationEnabled = false;
#endif

void logLine(const char* fmt, ...) {
    char ts[32];
    const std::time_t t = std::time(nullptr);
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", std::localtime(&t));
    std::fprintf(stdout, "[%s] ", ts);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stdout, fmt, ap);
    va_end(ap);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

// =============================================================================
//  Session
// =============================================================================
Session::Session(Server& srv, tcp::socket sock, asio::ssl::context& tls) : srv_(srv), stream_(std::move(sock), tls) {
    asio::error_code ec;
    const auto ep = stream_.next_layer().remote_endpoint(ec);
    ip = ec ? "?" : cleanIp(ep.address());
    ipKey = limiterKey(ip);
    created = lastRecv = chatRefill = Clock::now();
    stream_.next_layer().set_option(tcp::no_delay(true), ec);
    stream_.next_layer().set_option(asio::socket_base::keep_alive(true), ec);
}

// Handshake time also counts against housekeeping's kHandshakeTimeout (from created)
void Session::start() {
    auto self = shared_from_this();
    stream_.next_layer().async_receive(
        asio::buffer(peek_), asio::socket_base::message_peek, [this, self](const asio::error_code& ec, size_t n) {
            if (ec) { close(ec.message()); return; }
            // A TLS record starts with 0x16. An old (v4) client's first frame is [u32 len], whose 2nd byte is 0.
            if (n >= 2 && peek_[1] == 0) rejectPlaintext();
            else if (peek_[0] != 0x16) close("not a TLS connection");
            else handshake();
        });
}

void Session::handshake() {
    auto self = shared_from_this();
    stream_.async_handshake(asio::ssl::stream_base::server, [this, self](const asio::error_code& ec) {
        if (ec) { close("TLS handshake failed"); return; }
        if (!tls::alpnOk(stream_.native_handle())) { close("no ALPN"); return; }
        lastRecv = Clock::now();
        readHeader();
    });
}

// The old client gets a readable refusal without secrets. None of its requests are processed.
void Session::rejectPlaintext() {
    proto::Writer w;
    w.u8(0);
    w.str("Bu sunucu güvenli bağlantı gerektiriyor. Lütfen Sona'yı güncelleyin.");
    w.u32(0);
    w.u64(0);
    w.u16(0);
    auto f = std::make_shared<const std::vector<uint8_t>>(proto::makeFrame(proto::Msg::AuthResult, w.buf));
    auto self = shared_from_this();
    asio::async_write(stream_.next_layer(), asio::buffer(*f), [this, self, f](const asio::error_code& ec, size_t) {
        if (ec) { close(ec.message()); return; }
        asio::error_code ignored;
        stream_.next_layer().shutdown(tcp::socket::shutdown_send, ignored);
        drainAndClose(0);
    });
}

// Closing with unread data sends RST and may drop the refusal: drain a bounded amount
void Session::drainAndClose(size_t drained) {
    body_.resize(512);
    auto self = shared_from_this();
    stream_.next_layer().async_read_some(asio::buffer(body_), [this, self, drained](const asio::error_code& ec, size_t n) {
        if (ec || drained + n > 4096) { close("unencrypted client rejected"); return; }
        drainAndClose(drained + n);
    });
}

void Session::readHeader() {
    auto self = shared_from_this();
    asio::async_read(stream_, asio::buffer(hdr_), [this, self](const asio::error_code& ec, size_t) {
        if (ec) {
            close(ec == asio::error::eof ? "closed the connection" : ec.message());
            return;
        }
        const uint32_t len = proto::getU32(hdr_);
        type_ = proto::getU16(hdr_ + 4);
        const uint32_t limit = state == State::Ready ? proto::kMaxTcpFrame : 1024;
        if (len < 2 || len > limit) {
            close("invalid frame");
            return;
        }
        body_.resize(len - 2);
        if (body_.empty()) {
            lastRecv = Clock::now();
            srv_.onMessage(self, proto::Msg(type_), body_);
            if (state != State::Closed) readHeader();
            return;
        }
        readBody();
    });
}

void Session::readBody() {
    auto self = shared_from_this();
    asio::async_read(stream_, asio::buffer(body_), [this, self](const asio::error_code& ec, size_t) {
        if (ec) {
            close(ec.message());
            return;
        }
        lastRecv = Clock::now();
        srv_.onMessage(self, proto::Msg(type_), body_);
        if (state != State::Closed) readHeader();
    });
}

void Session::send(Frame f) {
    if (state == State::Closed) return;
    outBytes_ += f->size();
    outq_.push_back(std::move(f));
    if (outBytes_ > kMaxOutBytes) {
        close("too slow (send queue full)");
        return;
    }
    if (!writing_) doWrite();
}

void Session::send(proto::Msg type, const std::vector<uint8_t>& payload) {
    send(std::make_shared<const std::vector<uint8_t>>(proto::makeFrame(type, payload)));
}

void Session::doWrite() {
    writing_ = true;
    auto self = shared_from_this();
    // The TLS stream writes a scattered buffer list one by one (one record + system call per frame).
    // Small frames are merged into one buffer; a large frame goes without a copy.
    size_t n = 0, bytes = 0;
    for (const auto& f : outq_) {
        if (n == 64 || (n > 0 && bytes + f->size() > (size_t(64) << 10))) break;
        ++n;
        bytes += f->size();
    }
    asio::const_buffer out;
    if (n == 1) {
        out = asio::buffer(*outq_.front());
    } else {
        wbuf_.clear();
        wbuf_.reserve(bytes);
        for (size_t i = 0; i < n; ++i) wbuf_.insert(wbuf_.end(), outq_[i]->begin(), outq_[i]->end());
        out = asio::buffer(wbuf_);
    }
    asio::async_write(stream_, out, [this, self, n](const asio::error_code& ec, size_t) {
        if (ec) {
            writing_ = false;
            close(ec.message());
            return;
        }
        for (size_t i = 0; i < n && !outq_.empty(); ++i) {
            outBytes_ -= outq_.front()->size();
            outq_.pop_front();
        }
        if (fileConn && state != State::Closed) srv_.onWritable(*this); // download pump
        if (!outq_.empty() && state != State::Closed) {
            doWrite();
        } else {
            writing_ = false;
            if (closeAfterWrite_) close("done");
        }
    });
}

void Session::close(const std::string& reason) {
    if (state == State::Closed) return;
    state = State::Closed;
    asio::error_code ec;
    // close_notify is not awaited: frames are length-prefixed, truncation cannot leave a message half done;
    // starting async_shutdown with a read/write pending would complicate the lifetime.
    stream_.next_layer().shutdown(tcp::socket::shutdown_both, ec);
    stream_.next_layer().close(ec);
    srv_.onClosed(shared_from_this(), reason);
}

// =============================================================================
//  Server: startup
// =============================================================================
Server::Server(asio::io_context& io, Config cfg)
    : io_(io), cfg_(std::move(cfg)), storage_(cfg_.dataDir, cfg_.storageBackend == "sqlite"), acceptor_(io), udp_(io), timer_(io),
      udpBuf_(65536), activities_(cfg_.dataDir + "/activities"), probeTimer_(io) {
    adminStore_.setDir(cfg_.dataDir);
    audit_.setDir(cfg_.dataDir);
}

// Measurement probe: how late did the 1 ms timer fire? Disk/commit/checkpoint waits show up here.
void Server::loopProbeTick() {
    probeExpect_ = Clock::now() + std::chrono::milliseconds(1);
    probeTimer_.expires_at(probeExpect_);
    probeTimer_.async_wait([this](const asio::error_code& ec) {
        if (ec) return;
        const auto late = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - probeExpect_).count();
        if (probeLat_.size() < 2000000) probeLat_.push_back(uint32_t(std::max<long long>(0, late)));
        loopProbeTick();
    });
}

namespace {
// mtime (ns), size, inode: also changes when certbot renames files into place
bool tlsStamp(const std::string& cert, const std::string& key, std::array<int64_t, 6>& out) {
    struct stat a, b;
    if (::stat(cert.c_str(), &a) != 0 || ::stat(key.c_str(), &b) != 0) return false;
    out = {int64_t(a.st_mtim.tv_sec) * 1000000000 + a.st_mtim.tv_nsec, int64_t(a.st_size), int64_t(a.st_ino),
           int64_t(b.st_mtim.tv_sec) * 1000000000 + b.st_mtim.tv_nsec, int64_t(b.st_size), int64_t(b.st_ino)};
    return true;
}
}  // namespace

bool Server::reloadTls(const char* why) {
    std::string err, fp, notAfter, fpErr;
    bool expired = false;
    auto ctx = tls::serverContext(cfg_.tlsCert, cfg_.tlsKey, err);
    if (ctx && !tls::fingerprint(cfg_.tlsCert, fp, notAfter, expired, fpErr)) { err = fpErr; ctx.reset(); }
    if (ctx && expired) { err = "the new certificate has expired"; ctx.reset(); }
    if (!ctx) {
        // Key and certificate are written as separate files and may not match for a moment: do not fill the log with it
        const auto now = Clock::now();
        if (err != tlsLastFail_ || now - tlsFailLogged_ > std::chrono::minutes(5)) {
            logLine("! TLS certificate reload failed (%s); keeping the old identity: %s", why, err.c_str());
            tlsLastFail_ = err;
            tlsFailLogged_ = now;
        }
        return false;
    }
    tls_ = std::move(ctx);   // newly accepted connections use the new identity; open sessions are not affected
    tlsLastFail_.clear();
    logLine("TLS certificate reloaded (%s): fingerprint %s%s, expires %s", why, fp.c_str(),
            fp == tlsFp_ ? " (unchanged)" : "", notAfter.c_str());
    tlsFp_ = fp;
    return true;
}

void Server::reloadTlsFromSignal() {
    if (reloadTls("SIGHUP")) tlsStamp(cfg_.tlsCert, cfg_.tlsKey, tlsStamp_);
}

// Called once a second; looks at the files every 5 s
void Server::pollTlsFiles(Clock::time_point now) {
    if (now < tlsNextPoll_) return;
    tlsNextPoll_ = now + std::chrono::seconds(5);
    std::array<int64_t, 6> cur{};
    if (!tlsStamp(cfg_.tlsCert, cfg_.tlsKey, cur) || cur == tlsStamp_) return;
    // on failure the stamp is not updated: retried next time (the second file may not be written yet)
    if (reloadTls("file changed")) tlsStamp_ = cur;
}

bool Server::start(std::string& err) {
    // Without certificate/key the server does NOT start: there is no unencrypted mode
    tls_ = tls::serverContext(cfg_.tlsCert, cfg_.tlsKey, err);
    if (!tls_) {
        err += "  (first setup: sona-server -c <config> --gen-cert)";
        return false;
    }
    {
        std::string fp, notAfter, fpErr;
        bool expired = false;
        if (!tls::fingerprint(cfg_.tlsCert, fp, notAfter, expired, fpErr)) { err = fpErr; return false; }
        logLine("TLS fingerprint (SPKI SHA-256): %s", fp.c_str());
        tlsFp_ = fp;
        tlsStamp(cfg_.tlsCert, cfg_.tlsKey, tlsStamp_);
        logLine("TLS certificate expires: %s", notAfter.c_str());
        if (expired) logLine("WARNING: the TLS certificate has expired, clients cannot connect (--renew-cert)");
    }
    const auto tLoad0 = Clock::now();
    if (!storage_.init(err)) return false;
    reads_ = storage_.loadReads();
    loadBans();
    adminStore_.refresh();
    actClearFiles();   // activity files left over from the previous run
    logLine("activity packages: %zu (%s)", activities_.packages(true).size(), activities_.dir().c_str());

    for (const auto& c : storage_.loadChannels()) {
        channels_[c.id] = c;
        nextChannelId_ = std::max(nextChannelId_, c.id + 1);
    }
    if (channels_.empty()) {
        for (const auto& name : cfg_.defaultChannels) {
            proto::Channel c;
            c.id = nextChannelId_++;
            c.name = name.substr(0, proto::kMaxNameLength);
            channels_[c.id] = c;
        }
        storage_.saveChannels(channels_);
    }
    uint64_t maxId = 0;
    for (const auto& [id, c] : channels_)
    {
        history_[id] = storage_.loadRecent(storage_.channelFile(id), size_t(cfg_.historySize), maxId);
        if (trimHistoryBytes(history_[id])) historyTrimmed_.insert(id);
    }
    // include the highest DM message id (ids must not collide)
    storage_.scanMaxMessageId(maxId);
    nextMessageId_ = maxId + 1;

    profiles_ = storage_.loadProfiles();
    accounts_ = storage_.loadAccounts();
    for (const auto& [l, a] : accounts_) nextAccountId_ = std::max(nextAccountId_, a.id + 1);
    uint64_t maxFile = 0;
    files_ = storage_.loadFiles(maxFile);
    // File numbers are never reused: even after a reset or deleting the newest file, clients' cached
    // "this number = that file" mappings must not collide with new files (time-based start)
    nextFileId_ = std::max<uint64_t>(maxFile + 1, nowMs());
    for (const auto& [id, f] : files_) filesTotal_ += f.size;
    loadPendingUploads();
    logLine("data loaded: %lld ms", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - tLoad0).count());

    asio::error_code ec;
    auto openTcp = [&](const tcp::endpoint& ep, bool dual) {
        acceptor_ = tcp::acceptor(io_);
        acceptor_.open(ep.protocol(), ec);
        if (ec) return false;
        if (dual) acceptor_.set_option(asio::ip::v6_only(false), ec);
        acceptor_.set_option(asio::socket_base::reuse_address(true), ec);
        acceptor_.bind(ep, ec);
        if (ec) { acceptor_.close(); return false; }
        acceptor_.listen(asio::socket_base::max_listen_connections, ec);
        return !ec;
    };
    auto openUdp = [&](const udp::endpoint& ep, bool dual) {
        udp_ = udp::socket(io_);
        udp_.open(ep.protocol(), ec);
        if (ec) return false;
        if (dual) udp_.set_option(asio::ip::v6_only(false), ec);
        udp_.bind(ep, ec);
        if (ec) { udp_.close(); return false; }
        return true;
    };

    bool ok = false;
    if (!cfg_.bindAddress.empty()) {
        const auto addr = asio::ip::make_address(cfg_.bindAddress, ec);
        if (ec) { err = "invalid bind address: " + cfg_.bindAddress; return false; }
        ok = openTcp(tcp::endpoint(addr, cfg_.port), false) && openUdp(udp::endpoint(addr, cfg_.port), false);
    } else {
        ok = openTcp(tcp::endpoint(tcp::v6(), cfg_.port), true) && openUdp(udp::endpoint(udp::v6(), cfg_.port), true);
        if (!ok)
            ok = openTcp(tcp::endpoint(tcp::v4(), cfg_.port), false) &&
                 openUdp(udp::endpoint(udp::v4(), cfg_.port), false);
    }
    if (!ok) {
        err = "port " + std::to_string(cfg_.port) + " could not be opened: " + ec.message() +
              " (another program may be using it)";
        return false;
    }
    udp_.non_blocking(true, ec);
    udp_.set_option(asio::socket_base::send_buffer_size(8 * 1024 * 1024), ec);
    udp_.set_option(asio::socket_base::receive_buffer_size(8 * 1024 * 1024), ec);
#ifdef __linux__
    {
        // DSCP AF41 (interactive video/audio): priority for media on networks that support it
        const int tos = 0x88;
        setsockopt(udp_.native_handle(), IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
        setsockopt(udp_.native_handle(), IPPROTO_IPV6, IPV6_TCLASS, &tos, sizeof(tos));
    }
#endif

    lastStats_ = lastUploadSweep_ = Clock::now();
    accept();
    receiveUdp();
    housekeeping();
    if (const char* p = std::getenv("SONA_LOOP_PROBE"); p && *p == '1') {
        probeOn_ = true;
        probeLat_.reserve(1 << 16);
        loopProbeTick();
    }

    logLine("Sona server started (protocol v%u): '%s'  port %u  rooms: %zu  files: %zu (%.1f / %llu MB)  password: %s",
            unsigned(proto::kProtocolVersion), serverDisplayName().c_str(), unsigned(cfg_.port), channels_.size(),
            files_.size(), double(filesTotal_) / 1048576.0, (unsigned long long)cfg_.fileQuotaMb,
            cfg_.password.empty() ? "NONE (anyone can connect!)" : "set");
    return true;
}

void Server::accept() {
    acceptor_.async_accept([this](const asio::error_code& ec, tcp::socket sock) {
        if (!ec) {
            asio::error_code epEc;
            const auto peer = sock.remote_endpoint(epEc);
            const std::string ip = epEc ? "?" : limiterKey(cleanIp(peer.address()));
            size_t pending = 0, pendingIp = 0;
            for (const auto& x : sessions_) {
                if (x->state == Session::State::Ready) continue;
                ++pending;
                if (x->ipKey == ip) ++pendingIp;
            }
            if (sessions_.size() >= size_t(cfg_.maxUsers) * 3 + 32 || pending >= kMaxPending
                || pendingIp >= kMaxPendingPerIp) {
                asio::error_code ignored;
                sock.close(ignored);
            } else {
                auto s = std::make_shared<Session>(*this, std::move(sock), *tls_);
                sessions_.insert(s);
                s->start();
            }
        }
        if (acceptor_.is_open()) accept();
    });
}

Session* Server::findUser(uint32_t id) {
    auto it = users_.find(id);
    return it == users_.end() ? nullptr : it->second.get();
}

Session* Server::findUserByName(const std::string& lname) {
    for (auto& [id, s] : users_)
        if (s->lname == lname) return s.get();
    return nullptr;
}

void Server::broadcast(proto::Msg type, const std::vector<uint8_t>& payload, uint32_t exceptId) {
    auto f = std::make_shared<const std::vector<uint8_t>>(proto::makeFrame(type, payload));
    // send() may close a slow client; close() -> onClosed() modifies the users_ map.
    // Sending while iterating would invalidate the iterator: copy the target list first.
    std::vector<std::shared_ptr<Session>> targets;
    targets.reserve(users_.size());
    for (auto& [id, s] : users_)
        if (id != exceptId) targets.push_back(s);
    for (auto& s : targets) s->send(f);
}

void Server::broadcastUser(proto::Msg type, const Session& s) {
    proto::Writer w;
    w.user(s.user);
    broadcast(type, w.buf);
}

void Server::sendError(Session& s, const std::string& m) {
    proto::Writer w;
    w.str(m);
    s.send(proto::Msg::Error, w.buf);
}

std::vector<uint8_t> Server::serverStatePayload() const {
    proto::Writer w;
    w.u16(uint16_t(channels_.size()));
    for (const auto& [id, c] : channels_) w.channel(c);
    w.u16(uint16_t(users_.size()));
    for (const auto& [id, s] : users_) w.user(s->user);
    return w.buf;
}

// ---- chat text (it. 24.9)
// A chat message keeps its exact form: indentation, TAB, blank lines, trailing spaces. Only CRLF/CR become LF and control
// characters other than TAB/LF are dropped. blank = nothing but whitespace (such a message is not sent).
static std::string sanitizeChat(const std::string& in, bool& blank) {
    std::string o;
    o.reserve(in.size());
    blank = true;
    for (size_t i = 0; i < in.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c == '\r') {
            if (i + 1 < in.size() && in[i + 1] == '\n') continue;   // CRLF
            o += '\n';
            continue;
        }
        if (c == '\n' || c == '\t') { o += char(c); continue; }
        if (c < 0x20 || c == 0x7F) continue;
        if (c != ' ') blank = false;
        o += char(c);
    }
    return o;
}

// What a client WITHOUT long-chat support gets for a long message: one entry, cut at a character boundary and clearly marked
// (never several messages). Short texts are unchanged.
static std::string legacyChatText(const std::string& t) {
    if (t.size() <= proto::kMaxChatLength) return t;
    static const std::string notice = "\n\xE2\x80\xA6 [Mesaj kısaltıldı: tamamı için Sona 2.14.1 veya üstü gerekir]";
    size_t n = proto::kMaxChatLength - notice.size();
    while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n;
    return t.substr(0, n) + notice;
}

// Keeps the NEWEST entries whose text fits the byte budget (at least one); older ones are dropped. true = something was dropped.
static bool trimToTextBudget(std::vector<proto::ChatEntry>& list, size_t budget) {
    size_t total = 0, keep = 0;
    for (size_t i = list.size(); i-- > 0;) {
        const size_t n = list[i].text.size();
        if (keep > 0 && total + n > budget) break;
        total += n;
        ++keep;
    }
    if (keep == list.size()) return false;
    list.erase(list.begin(), list.end() - std::ptrdiff_t(keep));
    return true;
}

// The in-memory history of a room is bounded by BYTES as well (200 messages of 256 KiB would be 50 MiB per room).
static bool trimHistoryBytes(std::deque<proto::ChatEntry>& h) {
    size_t total = 0;
    for (const auto& e : h) total += e.text.size();
    bool cut = false;
    while (h.size() > 1 && total > proto::kHistoryTextBudget) {
        total -= h.front().text.size();
        h.pop_front();
        cut = true;
    }
    return cut;
}

proto::ChatEntry Server::decorate(proto::ChatEntry e) const {
    e.fileAvailable = e.fileId && files_.count(e.fileId) ? 1 : 0;
    // Bind the message owner to the persistent account: old versions stored the session id, which could collide
    // with another user after reconnecting. The id is always derived from the name; an old name without an account = 0.
    e.userId = accountIdOf(lowerAscii(e.userName));
    return e;
}

void Server::writeEntries(proto::Writer& w, const std::vector<proto::ChatEntry>& list, bool longFmt) const {
    w.u16(uint16_t(list.size()));
    for (const auto& e : list) {
        proto::ChatEntry d = decorate(e);
        if (longFmt) {
            w.chatLong(d);
        } else {
            d.text = legacyChatText(d.text);
            w.chat(d);
        }
    }
}

void Server::sendChat(const std::vector<std::shared_ptr<Session>>& targets, const proto::ChatEntry& e) {
    std::shared_ptr<const std::vector<uint8_t>> legacy, lng;
    for (const auto& s : targets) {
        if (e.text.size() > proto::kMaxChatLength && s->longChat) {
            if (!lng) {
                proto::Writer w;
                w.chatLong(e);
                lng = std::make_shared<const std::vector<uint8_t>>(proto::makeFrame(proto::Msg::ChatMessageLong, w.buf));
            }
            s->send(lng);
        } else {
            if (!legacy) {
                proto::ChatEntry l = e;
                l.text = legacyChatText(e.text);
                proto::Writer w;
                w.chat(l);
                legacy = std::make_shared<const std::vector<uint8_t>>(proto::makeFrame(proto::Msg::ChatMessage, w.buf));
            }
            s->send(legacy);
        }
    }
}

// ------------------------------------------------------------- TCP messages
void Server::onMessage(const std::shared_ptr<Session>& s, proto::Msg type, const std::vector<uint8_t>& body) {
    proto::Reader r(body.data(), body.size());
    switch (s->state) {
    case Session::State::AwaitHello:
        if (type == proto::Msg::Hello) handleHello(s, r);
        else if (type == proto::Msg::FileHelloV5) handleFileHello(s, r);
        else s->close("Hello expected");
        break;
    case Session::State::AwaitAuth:
        if (type != proto::Msg::Auth) { s->close("Auth expected"); return; }
        handleAuth(s, r);
        break;
    case Session::State::Ready:
        if (s->fileConn) handleFile(s, type, r);
        else handleReady(s, type, r);
        break;
    case Session::State::Closed:
        break;
    }
}

void Server::authFail(const std::shared_ptr<Session>& s, const std::string& reason, uint8_t failCode) {
    proto::Writer w;
    w.u8(0);
    w.str(reason);
    w.u32(0);
    w.u64(0);
    w.u16(0);
    if (failCode) w.u8(failCode);
    s->send(proto::Msg::AuthResult, w.buf);
    s->closeAfterFlush();
}

// Only authentication failures over TCP are counted: UDP source addresses can be forged, so blocking there
// would let an attacker get others blocked (UDP has its own rate bucket).
void Server::noteFailure(const std::string& ip) {
    const auto now = Clock::now();
    auto& fail = failures_[ip];
    if (now - fail.first > std::chrono::minutes(5)) { fail.count = 0; fail.first = now; }
    if (++fail.count >= kMaxFailures) {
        fail.bannedUntil = now + kBanTime;
        logLine("! %s too many failed sign-in attempts -> blocked for 60 s", ip.c_str());
    }
}

void Server::handleHello(const std::shared_ptr<Session>& s, proto::Reader& r) {
    const uint16_t ver = r.u16();
    r.str();
    if (!r.ok()) { s->close("bozuk Hello"); return; }
    if (ver != proto::kProtocolVersion) {
        authFail(s, "Sürüm uyumsuz: sunucu v" + std::to_string(proto::kProtocolVersion) + ", uygulama v" +
                        std::to_string(ver) + ". Lütfen uygulamanın son sürümünü kullanın.");
        return;
    }
    for (auto& b : s->nonce) b = uint8_t(secureRandom64());
    proto::Writer w;
    w.raw(s->nonce, sizeof(s->nonce));
    w.str(serverDisplayName());
    s->send(proto::Msg::Challenge, w.buf);
    s->state = Session::State::AwaitAuth;
}

void Server::handleFileHello(const std::shared_ptr<Session>& s, proto::Reader& r) {
    const uint32_t uid = r.u32();
    uint8_t token[32]{};
    r.raw(token, sizeof(token));
    const auto now = Clock::now();
    if (const auto f = failures_.find(s->ipKey); f != failures_.end() && f->second.bannedUntil > now) { s->close("blocked address"); return; }
    Session* owner = r.ok() ? findUser(uid) : nullptr;
    if (!owner || CRYPTO_memcmp(owner->fileToken, token, sizeof(token)) != 0) {
        noteFailure(s->ipKey);
        s->close("invalid file session");
        return;
    }
    s->fileConn = true;
    s->fileOwner = uid;
    s->lname = owner->lname;
    s->user.name = owner->user.name;
    s->state = Session::State::Ready;
    s->send(proto::Msg::FileHelloOk);
}

void Server::applyProfile(Session& s) {
    auto it = profiles_.find(s.lname);
    if (it == profiles_.end()) {
        profiles_[s.lname] = {s.user.name, Profile{}};
        saveProfiles();
        it = profiles_.find(s.lname);
    } else if (it->second.first != s.user.name) {
        it->second.first = s.user.name; // update the spelling (upper/lower case)
        saveProfiles();
    }
    s.user.avatar = it->second.second.avatar;
    s.user.banner = it->second.second.banner;
}

static std::string hexOf(const std::string& bin) {
    static const char* d = "0123456789abcdef";
    std::string o;
    for (unsigned char c : bin) { o += d[c >> 4]; o += d[c & 15]; }
    return o;
}

void Server::handleAuth(const std::shared_ptr<Session>& s, proto::Reader& r) {
    const std::string rawName = r.str();
    uint8_t proof[32];
    if (!r.raw(proof, sizeof(proof))) { s->close("bozuk Auth"); return; }
    std::string deviceHash;
    {
        uint8_t dev[32];
        if (r.raw(dev, sizeof(dev))) {
            const auto h = proto::Sha256::hash(dev, sizeof(dev));
            deviceHash.assign(reinterpret_cast<const char*>(h.data()), h.size());
        }
    }

    const auto now = Clock::now();
    auto& fail = failures_[s->ipKey];
    if (fail.bannedUntil > now) {
        authFail(s, "Çok fazla hatalı deneme. Lütfen 1 dakika sonra tekrar deneyin.");
        return;
    }

    const auto expected = proto::computeAuthProof(s->nonce, sizeof(s->nonce), cfg_.password);
    if (!proto::constantTimeEqual(proof, expected.data(), 32)) {
        noteFailure(s->ipKey);
        // the name is not verified yet: strip control characters (forged log lines), limit the length
        logLine("- %s wrong password (%.64s)", s->ip.c_str(), sanitize(rawName, false).c_str());
        authFail(s, "Sunucu şifresi yanlış");
        return;
    }
    failures_.erase(s->ipKey);

    // No name sent (first sign-in): the password was verified, the client asks the user and reconnects.
    // No account is created; with a wrong password we never get here (the error comes without asking for a name).
    if (rawName.empty()) {
        authFail(s, "Kullanıcı adı gerekli", 1);
        return;
    }
    const std::string name = sanitize(rawName, false);
    if (name.empty() || name.size() > proto::kMaxNameLength || !validUtf8(name) || name[0] == '#') {
        authFail(s, "Geçersiz kullanıcı adı (1-32 karakter, # ile başlayamaz)");
        return;
    }
    const std::string lname = lowerAscii(name);
    {   // administrator ban (name or registered device); expired ones are cleared
        const std::string dh = deviceHash.empty() ? std::string() : hexOf(deviceHash);
        if (const Ban* b = activeBan(lname, dh)) {
            logLine("- %s: banned user rejected (%s)", s->ip.c_str(), lname.c_str());
            authFail(s, b->untilMs ? "Bu sunucudan geçici olarak yasaklandın." : "Bu sunucudan yasaklandın.");
            return;
        }
    }
    // device identity (v4): the name is bound to the first device; another device cannot use it
    const std::string devHash = deviceHash.empty() ? std::string() : hexOf(deviceHash);
    auto acc = accounts_.find(lname);
    const bool deviceOk = acc == accounts_.end() || acc->second.deviceHash.empty() ||
        (devHash.size() == acc->second.deviceHash.size() &&
         proto::constantTimeEqual(reinterpret_cast<const uint8_t*>(devHash.data()),
                                  reinterpret_cast<const uint8_t*>(acc->second.deviceHash.data()), devHash.size()));
    if (!deviceOk) {
        logLine("- %s: name '%s' is registered to another device, rejected", s->ip.c_str(), name.c_str());
        authFail(s, "'" + name + "' adı başka bir bilgisayara kayıtlı. Başka bir ad seç ya da sunucu yöneticisine "
                    "kaydı kaldırmasını söyle (sudo sona-admin serbest " + name + ").");
        return;
    }
    if (Session* old = findUserByName(lname)) {
        // Reconnect from the same device (connection lost, old session not dropped yet): close the old one
        if (acc != accounts_.end() && !devHash.empty()) {
            old->close("reconnected from the same device");
        } else {
            authFail(s, "'" + name + "' adı şu an kullanımda");
            return;
        }
    }
    if (users_.size() >= size_t(cfg_.maxUsers)) {
        authFail(s, "Sunucu dolu");
        return;
    }
    bool newAccount = false, claimed = false;
    if (acc == accounts_.end()) {
        // New identity: invisible/direction characters and names too similar to a registered one are rejected (registered ones unaffected)
        if (const std::string why = identity::check(name); !why.empty()) { authFail(s, why); return; }
        const std::u32string key = identity::skeleton(name);
        for (const auto& [l, other] : accounts_) {
            if (identity::skeleton(other.name) != key) continue;
            authFail(s, "Bu ada çok benzeyen bir kullanıcı adı zaten kayıtlı. Başka bir ad seç.");
            return;
        }
        newAccount = true;
        Account a;
        a.id = nextAccountId_++;
        a.name = name;
        a.deviceHash = devHash;
        a.createdMs = nowMs();
        acc = accounts_.emplace(lname, a).first;
        logLine("  new account: %s (id %u)", name.c_str(), a.id);
    } else if (acc->second.deviceHash.empty() && !devHash.empty()) {
        acc->second.deviceHash = devHash;   // released name: this device claims it
        claimed = true;
    }
    const std::string prevName = acc->second.name;
    const uint64_t prevSeen = acc->second.lastSeenMs;
    acc->second.name = name;
    acc->second.lastSeenMs = nowMs();
    if (!storage_.saveAccounts(accounts_) && (newAccount || claimed)) {
        // no account id/device binding unless it is persisted (after a restart the id could go to someone else)
        logLine("! account could not be saved, sign-in rejected (%s)", name.c_str());
        if (newAccount) { accounts_.erase(acc); --nextAccountId_; }
        else { acc->second.deviceHash.clear(); acc->second.name = prevName; acc->second.lastSeenMs = prevSeen; }
        authFail(s, "Sunucu şu an hesap kaydedemiyor (disk hatası). Daha sonra tekrar deneyin.");
        return;
    }

    s->user = proto::User{};
    s->user.id = acc->second.id;
    s->user.name = name;
    s->lname = lname;
    s->state = Session::State::Ready;
    applyProfile(*s);
    users_[s->user.id] = s;

    proto::Writer w;
    w.u8(1);
    w.str("");
    w.u32(s->user.id);
    w.u64(0);   // v5: no UDP token; keys come with MediaKeys
    w.u16(0);
    s->send(proto::Msg::AuthResult, w.buf);
    if (!issueMediaKeys(*s)) { users_.erase(s->user.id); s->close("could not generate keys"); return; }
    s->send(proto::Msg::ServerState, serverStatePayload());
    s->send(proto::Msg::ServerInfo, serverInfoPayload());
    {   // capabilities (old clients ignore this message): the client sends long chat only if it sees kCapLongChat here
        proto::Writer cw;
        cw.u32(uint32_t(proto::kMaxChatBytes));
        cw.u32(proto::kCapLongChat);
        s->send(proto::Msg::ServerCaps, cw.buf);
    }
    for (const auto& [id, c] : channels_) {   // room color/icon (old clients ignore this message)
        if (!c.color && c.icon.empty()) continue;
        proto::Writer cw;
        cw.channelMeta(c);
        s->send(proto::Msg::ChannelMeta, cw.buf);
    }
    s->send(proto::Msg::ActivityStatus, activityStatusPayload());

    proto::Writer uw;
    uw.user(s->user);
    broadcast(proto::Msg::UserJoined, uw.buf, s->user.id);
    logLine("+ %s connected (id=%u, %s)  online: %zu", name.c_str(), s->user.id, s->ip.c_str(), users_.size());
}

void Server::stopStream(Session& s) {
    if (!(s.user.flags & proto::FlagStreaming)) return;
    s.user.flags &= uint8_t(~proto::FlagStreaming);
    s.user.streamWidth = s.user.streamHeight = 0;
    s.user.streamFps = s.user.streamHasAudio = 0;
    s.user.streamKbps = 0;
    s.user.streamDegraded = 0;
    s.subscribers.clear();
    s.rtx.reset();
    proto::Writer w;
    w.u32(s.user.id);
    broadcast(proto::Msg::StreamStopped, w.buf);
    broadcastUser(proto::Msg::UserUpdate, s);
    logLine("  %s stopped streaming", s.user.name.c_str());
}

void Server::forwardKeyRequest(Session& streamer) {
    const auto now = Clock::now();
    if (now - streamer.lastKeyForward < kKeyForwardInterval) return;
    streamer.lastKeyForward = now;
    streamer.send(proto::Msg::KeyframeNeeded);
}

// Store a channel or DM message and send it to the people concerned
bool Server::postMessage(proto::ChatEntry e, const std::string& dmPeerL) {
    bool saved = true;
    e.messageId = nextMessageId_++;
    e.timestampMs = nowMs();
    proto::Writer w;
    if (dmPeerL.empty()) {
        if (!storage_.append(storage_.channelFile(e.channelId), e)) {
            // persistent write failed: NOT added to history and NOT broadcast (memory == disk); the sender gets Error
            logLine("! could not write chat record (disk/permission problem): channel %u", e.channelId);
            return false;
        }
        auto& h = history_[e.channelId];
        h.push_back(e);
        while (h.size() > size_t(cfg_.historySize)) h.pop_front();
        if (trimHistoryBytes(h)) historyTrimmed_.insert(e.channelId);
        std::vector<std::shared_ptr<Session>> targets;   // copy first: send() may close a slow client and change users_
        targets.reserve(users_.size());
        for (auto& [id, sess] : users_) targets.push_back(sess);
        sendChat(targets, decorate(e));
    } else {
        const std::string fromL = lowerAscii(e.userName);
        if (!storage_.append(storage_.dmFile(fromL, dmPeerL), e)) {
            logLine("! could not write DM record (disk/permission problem)");
            return false;   // iletilmez
        }
        std::vector<std::shared_ptr<Session>> targets;
        if (Session* a = findUserByName(fromL)) targets.push_back(a->shared_from_this());
        if (dmPeerL != fromL)
            if (Session* b = findUserByName(dmPeerL)) targets.push_back(b->shared_from_this());
        sendChat(targets, decorate(e));
    }
    return saved;
}

std::string Server::serverDisplayName() const {
    auto it = profiles_.find(proto::kServerIconName);
    return it != profiles_.end() && !it->second.first.empty() ? it->second.first : cfg_.serverName;
}

std::vector<uint8_t> Server::serverInfoPayload() const {
    auto it = profiles_.find(proto::kServerIconName);
    proto::Writer w;
    w.str(serverDisplayName());
    w.str(it != profiles_.end() ? it->second.second.avatar : std::string());
    return w.buf;
}

// With the file back end loadBefore/findEntry scan the channel's WHOLE file on the event loop (~100 ms in a busy room);
// one authenticated client at 100 msg/s could stall the loop for everyone. Normal use (scroll paging)
// stays far below this limit: 4 requests/s, burst 8.
bool Server::historyAllowed(Session& s) {
    const auto now = Clock::now();
    s.histTokens = std::min(8.0, s.histTokens + std::chrono::duration<double>(now - s.histRefill).count() * 4.0);
    s.histRefill = now;
    if (s.histTokens < 1.0) { sendError(s, "Çok hızlı geçmiş isteği, biraz yavaşla."); return false; }
    s.histTokens -= 1.0;
    return true;
}

// A user deletes their own message: a tombstone is recorded, the attached file removed, those concerned told
void Server::deleteMessage(Session& s, uint32_t ch, const std::string& peerL, uint64_t mid) {
    const bool dm = ch == 0;
    if (dm && (peerL.empty() || !profiles_.count(peerL))) return;
    if (!dm && !channels_.count(ch)) return;
    const std::string file = dm ? storage_.dmFile(s.lname, peerL) : storage_.channelFile(ch);
    proto::ChatEntry e;
    if (!storage_.findEntry(file, mid, e)) { sendError(s, "Mesaj bulunamadı"); return; }
    // ownership: persistent account id (name + device) — someone else's message can never be deleted
    if (lowerAscii(e.userName) != s.lname || accountIdOf(s.lname) != s.user.id) {
        sendError(s, "Yalnızca kendi mesajlarını silebilirsin");
        return;
    }
    if (!storage_.markDeleted(file, mid)) {   // if the persistent write fails memory does not change either (it must not come back after a restart)
        logLine("! could not write deletion record: message #%llu", (unsigned long long)mid);
        sendError(s, "Mesaj silinemedi (sunucu diske yazamadı)");
        return;
    }

    if (!dm) {
        for (auto& h : history_[ch])
            if (h.messageId == mid) {
                h.deleted = 1; h.text.clear(); h.fileId = 0; h.fileName.clear(); h.fileSize = 0;
            }
    }
    // remove the attached file too (frees quota)
    if (e.fileId) {
        auto fit = files_.find(e.fileId);
        if (fit != files_.end()) {
            std::error_code ec;
            fs::remove(storage_.filePath(fit->first), ec);
            filesTotal_ -= fit->second.size;
            files_.erase(fit);
            storage_.saveFiles(files_);
            proto::Writer fw;
            fw.u64(e.fileId);
            broadcast(proto::Msg::FileRemoved, fw.buf);
        }
    }
    logLine("  message deleted #%llu (%s)", (unsigned long long)mid, s.user.name.c_str());

    if (!dm) {
        proto::Writer w;
        w.u32(ch); w.str(""); w.u64(mid); w.str(s.user.name);
        broadcast(proto::Msg::MessageDeleted, w.buf);
    } else {
        auto peerIt = profiles_.find(peerL);
        const std::string peerName = peerIt != profiles_.end() ? peerIt->second.first : peerL;
        // to both sides, with the other side's name
        if (Session* a = findUserByName(s.lname)) {
            proto::Writer w;
            w.u32(0); w.str(peerName); w.u64(mid); w.str(s.user.name);
            a->send(proto::Msg::MessageDeleted, w.buf);
        }
        if (peerL != s.lname)
            if (Session* b = findUserByName(peerL)) {
                proto::Writer w;
                w.u32(0); w.str(s.user.name); w.u64(mid); w.str(s.user.name);
                b->send(proto::Msg::MessageDeleted, w.buf);
            }
    }
}

// Room icon: "", "preset:<key>", "emoji:<emoji>" (shared check of CreateChannel and UpdateChannel)
bool validChannelIcon(const std::string& ic) {
    if (ic.empty()) return true;
    if (ic.rfind("preset:", 0) == 0) {
        const std::string k = ic.substr(7);
        if (k.empty() || k.size() > 24) return false;
        for (unsigned char ch : k)
            if (!(std::isalnum(ch) || ch == '-' || ch == '_')) return false;
        return true;
    }
    if (ic.rfind("emoji:", 0) == 0) return ic.size() > 6 && ic.size() <= 6 + 32 && validUtf8(ic);
    return false;
}

// ChatSend/DmSend (u16 text, up to 4000 bytes) and ChatSendLong/DmSendLong (u32 text, up to 256 KiB): one message either way.
void Server::handleChatText(Session& s, proto::Msg type, proto::Reader& r) {
    const bool isChannel = type == proto::Msg::ChatSend || type == proto::Msg::ChatSendLong;
    const bool isLong = type == proto::Msg::ChatSendLong || type == proto::Msg::DmSendLong;
    uint32_t ch = 0;
    std::string toName;
    if (isChannel) ch = r.u32();
    else toName = r.str();
    // the text before CRLF -> LF can be a little longer than the limit (the limit is checked after normalizing)
    std::string raw = isLong ? r.lstr(proto::kMaxChatBytes * 2) : r.str();
    if (!r.ok()) {
        if (isLong) sendError(s, "Mesaj biçimi geçersiz ya da çok büyük");
        return;
    }
    bool blank = true;
    std::string text = sanitizeChat(raw, blank);
    if (text.empty() || blank) return;
    const size_t limit = isLong ? proto::kMaxChatBytes : proto::kMaxChatLength;
    if (text.size() > limit) {
        sendError(s, "Mesaj çok uzun (en fazla " + std::to_string(limit) + " bayt)");
        return;
    }
    if (!validUtf8(text)) { sendError(s, "Mesaj geçerli UTF-8 değil"); return; }

    const auto now = Clock::now();
    s.chatTokens = std::min(8.0, s.chatTokens + std::chrono::duration<double>(now - s.chatRefill).count() * 1.5);
    s.chatRefill = now;
    if (s.chatTokens < 1.0) { sendError(s, "Çok hızlı mesaj gönderiyorsun, biraz yavaşla."); return; }
    s.chatTokens -= 1.0;
    // byte budget: 1 MiB burst, 128 KiB/s per session (about 4 maximum-size messages, then one per 2 s)
    s.chatByteTokens = std::min(1024.0 * 1024.0, s.chatByteTokens + std::chrono::duration<double>(now - s.chatByteRefill).count() * 128.0 * 1024.0);
    s.chatByteRefill = now;
    const double cost = double(text.size());
    if (s.chatByteTokens < cost) { sendError(s, "Çok fazla veri gönderiyorsun, biraz bekle."); return; }
    if (text.size() > proto::kMaxChatLength) {   // long messages also draw on a server-wide budget (many senders at once)
        chatGlobalBytes_ = std::min(4.0 * 1024 * 1024, chatGlobalBytes_ + std::chrono::duration<double>(now - chatGlobalRefill_).count() * 1024.0 * 1024.0);
        chatGlobalRefill_ = now;
        if (chatGlobalBytes_ < cost) { sendError(s, "Sunucu şu an yoğun, uzun mesajı biraz sonra tekrar gönder."); return; }
        chatGlobalBytes_ -= cost;
    }
    s.chatByteTokens -= cost;

    proto::ChatEntry e;
    e.userId = s.user.id;
    e.userName = s.user.name;
    e.text = std::move(text);
    if (isChannel) {
        if (!channels_.count(ch)) return;
        e.channelId = ch;
        if (!postMessage(std::move(e), "")) sendError(s, "Mesaj kaydedilemedi (sunucuda disk sorunu)");
    } else {
        const std::string peerL = lowerAscii(sanitize(toName, false));
        auto pit = profiles_.find(peerL);
        if (pit == profiles_.end() || peerL == s.lname || peerL.empty() || peerL[0] == '#') {
            sendError(s, "Kullanıcı bulunamadı");
            return;
        }
        e.toName = pit->second.first;
        if (!postMessage(std::move(e), peerL)) sendError(s, "Mesaj kaydedilemedi (sunucuda disk sorunu)");
    }
}

void Server::handleReady(const std::shared_ptr<Session>& sp, proto::Msg type, proto::Reader& r) {
    Session& s = *sp;
    // Limit control-plane floods (SetState/Stream*/Subscribe/room operations...) per session.
    // A normal client stays far below this (chat has its own token bucket).
    {
        const auto now = Clock::now();
        s.ctrlTokens =
            std::min(100.0, s.ctrlTokens + std::chrono::duration<double>(now - s.ctrlRefill).count() * 100.0);
        s.ctrlRefill = now;
        if (s.ctrlTokens < 1.0) return;
        s.ctrlTokens -= 1.0;
    }
    switch (type) {
    case proto::Msg::JoinChannel: {
        const uint32_t ch = r.u32();
        if (!r.ok() || !channels_.count(ch) || s.user.channelId == ch) break;
        s.user.channelId = ch;
        broadcastUser(proto::Msg::UserUpdate, s);
        break;
    }
    case proto::Msg::LeaveChannel:
        if (s.user.channelId == 0) break;
        s.user.channelId = 0;
        broadcastUser(proto::Msg::UserUpdate, s);
        break;

    case proto::Msg::ClientCaps: {
        const uint32_t flags = r.u32();
        if (r.ok()) s.longChat = (flags & proto::kCapLongChat) != 0;
        break;
    }
    case proto::Msg::ChatSend:
    case proto::Msg::DmSend:
    case proto::Msg::ChatSendLong:
    case proto::Msg::DmSendLong:
        handleChatText(s, type, r);
        break;
    case proto::Msg::RequestHistory: {
        const uint32_t ch = r.u32();
        const uint64_t before = r.u64();
        if (!r.ok() || !channels_.count(ch)) break;
        std::vector<proto::ChatEntry> list;
        bool hasMore = false;
        if (before == 0) {
            const auto& h = history_[ch];
            list.assign(h.begin(), h.end());
            hasMore = (h.size() >= size_t(cfg_.historySize) && cfg_.historySize > 0) || historyTrimmed_.count(ch) > 0;
        } else {
            if (!historyAllowed(s)) break;
            list = storage_.loadBefore(storage_.channelFile(ch), before, proto::kHistoryPage, hasMore);
        }
        if (trimToTextBudget(list, proto::kHistoryTextBudget)) hasMore = true;   // byte budget, not only a message count
        proto::Writer w;
        w.u32(ch);
        w.u64(before);
        w.u8(hasMore ? 1 : 0);
        writeEntries(w, list, s.longChat);
        s.send(s.longChat ? proto::Msg::ChatHistoryLong : proto::Msg::ChatHistory, w.buf);
        if (before == 0) sendReadState(s, ch, {});
        break;
    }
    case proto::Msg::AdminLogin:
        adminLoginMsg(sp, r);
        break;
    case proto::Msg::AdminLogout:
        adminLogout(s, "çıkış", true);
        break;
    case proto::Msg::AdminRequest:
        adminRequestMsg(s, r);
        break;
    case proto::Msg::ClearDm: {
        const std::string peerL = lowerAscii(sanitize(r.str(), false));
        if (!r.ok() || peerL.empty() || peerL == s.lname || !profiles_.count(peerL)) break;
        // Limit = highest message number issued so far: this user's view only; files and the other side's copy are not deleted
        const uint64_t through = nextMessageId_ - 1;
        const std::string key = "x:" + convKey(0, s.lname, peerL);
        uint64_t& cur = reads_[key][s.lname];
        if (through > cur) {
            cur = through;
            readsDirty_ = true;
            storage_.noteRead(key, s.lname);
        }
        // the read mark is raised to the limit too: no old unread ones stay in a cleared conversation
        const std::string rk = convKey(0, s.lname, peerL);
        uint64_t& rd = reads_[rk][s.lname];
        if (through > rd) { rd = through; storage_.noteRead(rk, s.lname); }
        readsDirty_ = true;
        proto::Writer w;
        w.str(displayName(peerL));
        const auto f = std::make_shared<const std::vector<uint8_t>>(proto::makeFrame(proto::Msg::DmCleared, w.buf));
        for (const auto& sess : sessions_) if (sess->state == Session::State::Ready && sess->lname == s.lname) sess->send(f);
        break;
    }
    case proto::Msg::RequestDmHistory: {
        const std::string peerL = lowerAscii(sanitize(r.str(), false));
        const uint64_t before = r.u64();
        if (!r.ok()) break;
        auto pit = profiles_.find(peerL);
        if (pit == profiles_.end()) break;
        if (!historyAllowed(s)) break;
        bool hasMore = false;
        auto list = storage_.loadBefore(storage_.dmFile(s.lname, peerL), before, proto::kHistoryPage, hasMore);
        if (const uint64_t cut = dmClearedThrough(s.lname, peerL)) {   // clear limit: older records are not shown to this user
            const auto n0 = list.size();
            list.erase(std::remove_if(list.begin(), list.end(), [&](const proto::ChatEntry& e) { return e.messageId <= cut; }), list.end());
            if (list.size() != n0) hasMore = false;
        }
        if (trimToTextBudget(list, proto::kHistoryTextBudget)) hasMore = true;
        proto::Writer w;
        w.str(pit->second.first);
        w.u64(before);
        w.u8(hasMore ? 1 : 0);
        writeEntries(w, list, s.longChat);
        s.send(s.longChat ? proto::Msg::DmHistoryLong : proto::Msg::DmHistory, w.buf);
        if (before == 0) sendReadState(s, 0, peerL);
        break;
    }
    case proto::Msg::MarkRead: {
        const uint32_t ch = r.u32();
        const std::string peerL = lowerAscii(sanitize(r.str(), false));
        uint64_t mid = r.u64();
        if (!r.ok() || mid == 0) break;
        if (mid >= nextMessageId_) mid = nextMessageId_ - 1;
        std::string key;
        if (peerL.empty()) {
            if (!channels_.count(ch)) break;
            key = convKey(ch, {}, {});
        } else {
            if (!profiles_.count(peerL) || peerL == s.lname) break;
            key = convKey(0, s.lname, peerL);
        }
        uint64_t& cur = reads_[key][s.lname];
        if (mid <= cur) break;   // only moves forward
        cur = mid;
        readsDirty_ = true;
        storage_.noteRead(key, s.lname);
        if (peerL.empty()) {
            proto::Writer w;
            w.u32(ch);
            w.str({});
            w.str(s.user.name);
            w.u64(mid);
            broadcast(proto::Msg::ReadUpdate, w.buf);
        } else {
            // to the other side: conversation = the reader; to the reader: conversation = the other side
            proto::Writer a;
            a.u32(0);
            a.str(s.user.name);
            a.str(s.user.name);
            a.u64(mid);
            if (Session* p = findUserByName(peerL)) p->send(proto::Msg::ReadUpdate, a.buf);
            proto::Writer b;
            b.u32(0);
            b.str(displayName(peerL));
            b.str(s.user.name);
            b.u64(mid);
            s.send(proto::Msg::ReadUpdate, b.buf);
        }
        break;
    }
    case proto::Msg::ActivityList:
    case proto::Msg::ActivityStart:
    case proto::Msg::ActivityJoin:
    case proto::Msg::ActivityLeave:
    case proto::Msg::ActivityStop:
    case proto::Msg::ActivityManifestReq:
    case proto::Msg::ActivityFileReq:
    case proto::Msg::ActivitySend:
    case proto::Msg::ActivitySet:
    case proto::Msg::ActivityDeleteFile:
    case proto::Msg::ActivityClearPrefix:
        handleActivity(s, type, r);
        break;
    case proto::Msg::RequestDmList: {
        if (!historyAllowed(s)) break;
        auto peers = storage_.dmPeers(s.lname);
        proto::Writer w;
        std::vector<proto::DmPeer> out;
        for (const auto& [peerL, last] : peers) {
            auto pit = profiles_.find(peerL);
            if (pit == profiles_.end()) continue;
            if (const uint64_t cut = dmClearedThrough(s.lname, peerL)) {   // cleared and no message since → not listed
                bool more = false;
                const auto latest = storage_.loadBefore(storage_.dmFile(s.lname, peerL), 0, 1, more);
                if (latest.empty() || latest.back().messageId <= cut) continue;
            }
            out.push_back({pit->second.first, last, pit->second.second.avatar, pit->second.second.banner});
        }
        w.u16(uint16_t(out.size()));
        for (const auto& p : out) { w.str(p.name); w.u64(p.lastTs); w.str(p.avatar); w.str(p.banner); }
        s.send(proto::Msg::DmList, w.buf);
        break;
    }
    case proto::Msg::SetProfile: {
        const uint8_t kind = r.u8();
        const std::string desc = r.str();
        if (!r.ok() || kind > proto::ProfileBanner || !validPreset(desc)) break;
        auto& prof = profiles_[s.lname];
        prof.first = s.user.name;
        (kind == proto::ProfileAvatar ? prof.second.avatar : prof.second.banner) = desc;
        saveProfiles();
        applyProfile(s);
        broadcastUser(proto::Msg::UserUpdate, s);
        break;
    }
    case proto::Msg::SetProfileImage: {
        const uint8_t kind = r.u8();
        const auto bytes = r.bytes();
        if (!r.ok() || kind > proto::ProfileBanner) break;
        const bool jpeg = bytes.size() > 3 && bytes[0] == 0xFF && bytes[1] == 0xD8;
        const bool png = bytes.size() > 8 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G';
        if (bytes.empty() || bytes.size() > proto::kMaxProfileImage || !(jpeg || png)) {
            sendError(s, "Resim geçersiz veya çok büyük (en fazla 1.5 MB JPEG/PNG)");
            break;
        }
        {
            std::ofstream o(storage_.profileImagePath(s.lname, kind), std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            o.close();   // flush the buffer: an error (ENOSPC) only shows at flush
            if (!o) {   // disk full / no permission: do not change the profile record
                sendError(s, "Profil resmi kaydedilemedi (sunucuda disk/izin sorunu)");
                break;
            }
        }
        auto& prof = profiles_[s.lname];
        prof.first = s.user.name;
        (kind == proto::ProfileAvatar ? prof.second.avatar : prof.second.banner) = "img:" + fnvHex(bytes);
        saveProfiles();
        applyProfile(s);
        broadcastUser(proto::Msg::UserUpdate, s);
        break;
    }
    case proto::Msg::RequestProfileImage: {
        const std::string peerL = lowerAscii(sanitize(r.str(), false));
        const uint8_t kind = r.u8();
        if (!r.ok() || kind > proto::ProfileBanner) break;
        auto pit = profiles_.find(peerL);
        if (pit == profiles_.end()) break;
        const std::string& desc = kind == proto::ProfileAvatar ? pit->second.second.avatar : pit->second.second.banner;
        const std::string& shown = peerL == proto::kServerIconName ? peerL : pit->second.first;   // server icon: pseudo name
        const std::string key = peerL + char('0' + kind);
        ImgFrame& e = imgFrames_[key];   // number of entries is bounded by the number of profiles
        if (e.desc == desc && e.name == shown) {
            if (Frame hit = e.strong ? e.strong : e.weak.lock()) {
                s.send(std::move(hit));   // shared frame: no read/copy
                break;
            }
        }
        std::vector<uint8_t> bytes;
        if (desc.rfind("img:", 0) == 0) {
            std::ifstream in(storage_.profileImagePath(peerL, kind), std::ios::binary | std::ios::ate);
            const std::streamoff n = in ? std::streamoff(in.tellg()) : 0;
            if (n > 0 && uint64_t(n) <= uint64_t(proto::kMaxProfileImage)) {   // single read (not a byte-by-byte iterator)
                bytes.resize(size_t(n));
                in.seekg(0);
                if (!in.read(reinterpret_cast<char*>(bytes.data()), n)) bytes.clear();
            }
        }
        proto::Writer w;
        w.buf.reserve(bytes.size() + shown.size() + desc.size() + 16);
        w.str(shown);
        w.u8(kind);
        w.str(desc);
        w.bytes(bytes);
        Frame f = std::make_shared<const std::vector<uint8_t>>(proto::makeFrame(proto::Msg::ProfileImage, w.buf));
        constexpr size_t kImgFrameCacheBytes = 32u << 20;
        if (e.strong) imgFrameBytes_ -= e.strong->size();
        e = {shown, desc, nullptr, f};
        for (auto it = imgFrames_.begin(); imgFrameBytes_ + f->size() > kImgFrameCacheBytes && it != imgFrames_.end(); ++it)
            if (it->second.strong) {   // budget: drop strong references of other entries (weak ones remain)
                imgFrameBytes_ -= it->second.strong->size();
                it->second.strong.reset();
            }
        if (imgFrameBytes_ + f->size() <= kImgFrameCacheBytes) {
            e.strong = f;
            imgFrameBytes_ += f->size();
        }
        s.send(std::move(f));
        break;
    }
    case proto::Msg::SetState: {
        const uint8_t f = r.u8();
        if (!r.ok()) break;
        uint8_t nf = uint8_t((s.user.flags & proto::FlagStreaming) | (f & (proto::FlagMuted | proto::FlagDeafened)));
        if (s.serverMuted) nf |= proto::FlagMuted;   // an administrator mute cannot be lifted by the client
        if (nf == s.user.flags) break;
        s.user.flags = nf;
        broadcastUser(proto::Msg::UserUpdate, s);
        break;
    }
    case proto::Msg::StreamStart: {
        const uint16_t w = r.u16(), h = r.u16();
        const uint8_t fps = r.u8(), audio = r.u8();
        if (!r.ok() || w == 0 || h == 0 || w > 7680 || h > 4320 || fps == 0 || fps > 240) break;
        s.user.flags |= proto::FlagStreaming;
        s.user.streamWidth = w;
        s.user.streamHeight = h;
        s.user.streamFps = fps;
        s.user.streamHasAudio = audio ? 1 : 0;
        s.user.streamKbps = 0;
        s.user.streamDegraded = 0;
        proto::Writer pw;
        pw.u32(s.user.id); pw.u16(w); pw.u16(h); pw.u8(fps); pw.u8(audio ? 1 : 0);
        broadcast(proto::Msg::StreamStarted, pw.buf);
        broadcastUser(proto::Msg::UserUpdate, s);
        logLine("  %s started streaming: %ux%u @%u fps%s", s.user.name.c_str(), w, h, fps, audio ? " +audio" : "");
        break;
    }
    case proto::Msg::StreamStop:
        stopStream(s);
        break;
    case proto::Msg::StreamQuality: {
        const uint32_t kbps = r.u32();
        const uint8_t fps = r.u8(), degraded = r.u8();
        if (!r.ok() || !(s.user.flags & proto::FlagStreaming)) break;
        s.user.streamKbps = kbps;
        if (fps > 0 && fps <= 240) s.user.streamFps = fps;
        s.user.streamDegraded = degraded ? 1 : 0;
        proto::Writer w;
        w.u32(s.user.id); w.u32(kbps); w.u8(s.user.streamFps); w.u8(s.user.streamDegraded);
        broadcast(proto::Msg::StreamQualityInfo, w.buf);
        break;
    }
    case proto::Msg::StreamFeedback: {
        const uint32_t sid = r.u32();
        const uint16_t loss = r.u16();
        const uint32_t kbps = r.u32();
        const uint16_t rawLoss = r.u16();
        const uint16_t qdelay = r.u16();
        Session* t = r.ok() ? findUser(sid) : nullptr;
        if (!t || !t->subscribers.count(s.user.id)) break;
        proto::Writer w;
        w.u32(s.user.id); w.u16(loss); w.u32(kbps); w.u16(rawLoss); w.u16(qdelay);
        t->send(proto::Msg::StreamFeedbackFwd, w.buf);
        break;
    }
    case proto::Msg::SetServerInfo: {
        std::string name = sanitize(r.str(), false);
        const uint8_t op = r.u8();
        const std::string preset = r.str();
        const auto bytes = r.bytes();
        if (!r.ok()) break;
        // Server name/icon change only through the admin panel (owner session); normal users and old clients are refused
        if (!adminStillValid(s) || s.adminRole != "owner") {
            sendError(s, "Sunucu adı ve simgesi yalnız Admin Panelinden (owner yönetici) değiştirilebilir");
            break;
        }
        if (name.size() > 48 || !validUtf8(name)) { sendError(s, "Sunucu adı en fazla 48 karakter olabilir"); break; }
        auto& prof = profiles_[proto::kServerIconName];
        if (!name.empty() && name != prof.first)
            if (const std::string why = identity::check(name); !why.empty()) { sendError(s, why); break; }
        if (!name.empty()) prof.first = name;
        if (op == 1) {
            if (!validPreset(preset)) break;
            prof.second.avatar = preset;
        } else if (op == 2) {
            const bool jpeg = bytes.size() > 3 && bytes[0] == 0xFF && bytes[1] == 0xD8;
            const bool png = bytes.size() > 8 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G';
            if (bytes.empty() || bytes.size() > proto::kMaxProfileImage || !(jpeg || png)) {
                sendError(s, "Resim geçersiz veya çok büyük (en fazla 1.5 MB JPEG/PNG)");
                break;
            }
            std::ofstream o(storage_.profileImagePath(proto::kServerIconName, proto::ProfileAvatar), std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            o.close();   // flush the buffer: an error (ENOSPC) only shows at flush
            if (!o) {   // disk full / no permission: do not change the server icon
                sendError(s, "Sunucu simgesi kaydedilemedi (sunucuda disk/izin sorunu)");
                break;
            }
            prof.second.avatar = "img:" + fnvHex(bytes);
        } else if (op == 3) {
            prof.second.avatar.clear();
        }
        saveProfiles();
        logLine("  server info changed: '%s' (%s, admin %s)", serverDisplayName().c_str(), s.user.name.c_str(), s.adminName.c_str());
        audit_.add(s.adminName, s.ip, "sunucu.bilgi", op ? "simge" : "ad", true, "");
        broadcast(proto::Msg::ServerInfo, serverInfoPayload());
        break;
    }
    case proto::Msg::Typing: {
        const uint32_t ch = r.u32();
        const std::string peer = r.str();
        if (!r.ok()) break;
        const auto now = Clock::now();
        if (now - s.lastTyping < std::chrono::milliseconds(1500)) break;   // rate limit
        s.lastTyping = now;
        if (ch != 0) {
            if (!channels_.count(ch)) break;
            proto::Writer w;
            w.u32(ch); w.str(""); w.u32(s.user.id); w.str(s.user.name);
            broadcast(proto::Msg::TypingInfo, w.buf, s.user.id);
        } else if (Session* b = findUserByName(lowerAscii(peer))) {
            if (b == &s) break;
            proto::Writer w;
            w.u32(0); w.str(s.user.name); w.u32(s.user.id); w.str(s.user.name);
            b->send(proto::Msg::TypingInfo, w.buf);
        }
        break;
    }
    case proto::Msg::DeleteMessage: {
        const uint32_t ch = r.u32();
        const std::string peer = r.str();
        const uint64_t mid = r.u64();
        if (!r.ok() || mid == 0 || !historyAllowed(s)) break;
        deleteMessage(s, ch, lowerAscii(peer), mid);
        break;
    }
    case proto::Msg::StreamSubscribe: {
        const uint32_t id = r.u32();
        Session* t = r.ok() ? findUser(id) : nullptr;
        if (!t || t == &s || !(t->user.flags & proto::FlagStreaming)) break;
        t->subscribers.insert(s.user.id);
        t->lastKeyForward = {};
        forwardKeyRequest(*t);
        break;
    }
    case proto::Msg::StreamUnsubscribe: {
        Session* t = findUser(r.u32());
        if (t) t->subscribers.erase(s.user.id);
        break;
    }
    case proto::Msg::KeyframeRequest: {
        Session* t = findUser(r.u32());
        if (t && (t->user.flags & proto::FlagStreaming) && t->subscribers.count(s.user.id)) forwardKeyRequest(*t);
        break;
    }
    case proto::Msg::Ping: {
        const uint64_t t = r.u64();
        if (!r.ok()) break;
        proto::Writer w;
        w.u64(t);
        w.u64(nowMs());   // server time (clients sync activity clocks to it; old clients do not read it)
        s.send(proto::Msg::Pong, w.buf);
        break;
    }
    case proto::Msg::CreateChannel: {
        const std::string name = sanitize(r.str(), false);
        if (!r.ok()) break;
        // optional trailing fields (old clients do not send them): validate all first, then create the room in ONE step
        uint32_t newColor = 0;
        std::string newIcon;
        if (r.remaining() > 0) {
            newColor = r.u32();
            newIcon = sanitize(r.str(), false);
            if (!r.ok()) { sendError(s, "Geçersiz oda ayarları"); break; }
            if (newColor) newColor |= 0xFF000000u;
            if (!validChannelIcon(newIcon)) { sendError(s, "Geçersiz oda simgesi"); break; }
        }
        if (!cfg_.allowChannelEdit) { sendError(s, "Bu sunucuda oda oluşturma kapalı"); break; }
        if (name.empty() || name.size() > proto::kMaxChannelName || !validUtf8(name)) { sendError(s, "Geçersiz oda adı"); break; }
        if (const std::string why = identity::check(name); !why.empty()) { sendError(s, why); break; }
        if (channels_.size() >= size_t(cfg_.maxChannels)) { sendError(s, "Oda sınırına ulaşıldı"); break; }
        bool dup = false;
        for (const auto& [id, c] : channels_) dup |= lowerAscii(c.name) == lowerAscii(name);
        if (dup) { sendError(s, "Bu isimde bir oda zaten var"); break; }
        proto::Channel c;
        c.id = nextChannelId_++;
        c.name = name;
        c.color = newColor;
        c.icon = newIcon;
        {   // if the persistent write fails memory does not change (no broadcast, the client gets an error)
            auto next = channels_;
            next[c.id] = c;
            if (!storage_.saveChannels(next)) { sendError(s, "Oda kaydedilemedi (sunucu diske yazamadı)"); break; }
        }
        channels_[c.id] = c;
        history_[c.id] = {};
        proto::Writer w;
        w.channel(c);
        broadcast(proto::Msg::ChannelAdded, w.buf);
        if (c.color || !c.icon.empty()) {   // ChannelAdded carries no color/icon; show the chosen settings at once
            proto::Writer mw;
            mw.channelMeta(c);
            broadcast(proto::Msg::ChannelMeta, mw.buf);
        }
        logLine("  %s created room: %s", s.user.name.c_str(), name.c_str());
        break;
    }
    case proto::Msg::UpdateChannel: {
        const uint32_t id = r.u32();
        const std::string name = sanitize(r.str(), false);
        uint32_t color = r.u32();
        const std::string icon = sanitize(r.str(), false);
        if (!r.ok()) break;
        auto it = channels_.find(id);
        if (it == channels_.end()) { sendError(s, "Oda bulunamadı"); break; }
        if (!cfg_.allowChannelEdit) { sendError(s, "Bu sunucuda oda düzenleme kapalı"); break; }
        if (name.empty() || name.size() > proto::kMaxChannelName || !validUtf8(name)) { sendError(s, "Geçersiz oda adı"); break; }
        if (name != it->second.name)   // an unchanged name (color/icon change) is not re-checked
            if (const std::string why = identity::check(name); !why.empty()) { sendError(s, why); break; }
        bool dup = false;
        for (const auto& [cid, c] : channels_) dup |= cid != id && lowerAscii(c.name) == lowerAscii(name);
        if (dup) { sendError(s, "Bu isimde bir oda zaten var"); break; }
        if (color) color |= 0xFF000000u;   // her zaman opak
        if (!validChannelIcon(icon)) { sendError(s, "Geçersiz oda simgesi"); break; }
        proto::Channel& c = it->second;
        if (c.name == name && c.color == color && c.icon == icon) break;
        {
            auto next = channels_;
            next[id].name = name; next[id].color = color; next[id].icon = icon;
            if (!storage_.saveChannels(next)) { sendError(s, "Oda kaydedilemedi (sunucu diske yazamadı)"); break; }
        }
        logLine("  %s edited room: %s -> %s", s.user.name.c_str(), c.name.c_str(), name.c_str());
        c.name = name;
        c.color = color;
        c.icon = icon;
        proto::Writer w;
        w.channelMeta(c);
        broadcast(proto::Msg::ChannelMeta, w.buf);
        break;
    }
    case proto::Msg::DeleteChannel: {
        const uint32_t id = r.u32();
        if (!r.ok() || !channels_.count(id)) break;
        if (!cfg_.allowChannelEdit) { sendError(s, "Bu sunucuda oda silme kapalı"); break; }
        if (channels_.size() <= 1) { sendError(s, "Son oda silinemez"); break; }
        {   // persist first: if it fails nothing changes
            auto next = channels_;
            next.erase(id);
            if (!storage_.saveChannels(next)) { sendError(s, "Oda silinemedi (sunucu diske yazamadı)"); break; }
        }
        // broadcastUser -> send() may close a session and modify users_: take the list first
        std::vector<std::shared_ptr<Session>> inChannel;
        for (auto& [uid, u] : users_)
            if (u->user.channelId == id) inChannel.push_back(u);
        for (auto& u : inChannel) {
            u->user.channelId = 0;
            broadcastUser(proto::Msg::UserUpdate, *u);
        }
        logLine("  %s deleted room: %s (history kept in the archive)", s.user.name.c_str(), channels_[id].name.c_str());
        channels_.erase(id);
        history_.erase(id);
        // Drop the read marks of the deleted room too: they must not accumulate
        if (reads_.erase("c:" + std::to_string(id))) readsDirty_ = true;
        storage_.dropReads("c:" + std::to_string(id));
        // Note: message records are not deleted (all messages are kept on the server)
        proto::Writer w;
        w.u32(id);
        broadcast(proto::Msg::ChannelRemoved, w.buf);
        break;
    }
    default:
        break;
    }
}

// =============================================================================
//  File connection
// =============================================================================
void Server::writeUploadMeta(const Upload& up) const {
    std::string body = up.ownerL + '\t' + Storage::clean(up.ownerName) + '\t' + Storage::clean(up.fileName) + '\t' +
                       std::to_string(up.size) + '\t' + std::to_string(up.channelId) + '\t' +
                       Storage::clean(up.dmTo) + '\t' + Storage::clean(up.caption) + '\n';
    Storage::atomicWrite(up.path + ".meta", body);
}

void Server::loadPendingUploads() {
    std::error_code ec;
    for (const auto& ent : fs::directory_iterator(storage_.dir() + "/uploads", ec)) {
        if (ent.path().extension() != ".meta") continue;
        std::ifstream in(ent.path());
        std::string line;
        std::getline(in, line);
        const auto f = Storage::split(line, 7);
        if (f.size() < 7) continue;
        Upload up;
        up.ownerL = f[0];
        up.ownerName = f[1];
        up.fileName = f[2];
        try {
            up.size = std::stoull(f[3]);
            up.channelId = uint32_t(std::stoul(f[4]));
        } catch (...) { continue; }
        up.dmTo = f[5];
        up.caption = f[6];
        up.path = ent.path().string().substr(0, ent.path().string().size() - 5); // strip ".meta"
        std::error_code e2;
        up.received = fs::exists(up.path, e2) ? uint64_t(fs::file_size(up.path, e2)) : 0;
        up.last = Clock::now();
        // the key is not stored in the meta file because it cannot be recovered from the (hex) file name;
        // matching is done by path (see UploadBegin)
        uploads_["@" + up.path] = up;
    }
}

void Server::enforceQuota(uint64_t keepId) {
    const uint64_t quota = cfg_.fileQuotaMb * 1024ull * 1024ull;
    while (filesTotal_ > quota && files_.size() > 1) {
        auto oldest = files_.begin();
        if (oldest->first == keepId) ++oldest;
        if (oldest == files_.end()) break;
        std::error_code ec;
        fs::remove(storage_.filePath(oldest->first), ec);
        filesTotal_ -= oldest->second.size;
        logLine("  quota: old file deleted #%llu %s (%.1f MB)", (unsigned long long)oldest->first,
                oldest->second.name.c_str(), double(oldest->second.size) / 1048576.0);
        proto::Writer w;
        w.u64(oldest->first);
        broadcast(proto::Msg::FileRemoved, w.buf);
        files_.erase(oldest);
    }
}

uint64_t Server::finalizeUpload(const std::string& key, Upload& up) {
    if (up.out) {   // flush and close the buffer (before moving)
        up.out->close();
        // if the stream is unhealthy after close() (ENOSPC etc.) the buffer was not written:
        // do not record a file smaller than declared as a success.
        const bool flushed = up.out->good();
        up.out.reset();
        if (!flushed) {
            logLine("! upload could not be completed (disk write failed): %s", up.path.c_str());
            std::error_code rm;
            fs::remove(up.path, rm);
            fs::remove(up.path + ".meta", rm);
            return 0;
        }
    }
    if (up.dmTo == "#etkinlik") return finalizeActivityUpload(up);
    if (up.dmTo == "#eklenti") return finalizePluginUpload(up);
    const uint64_t id = nextFileId_++;
    std::error_code ec;
    const std::string dest = storage_.filePath(id);
    fs::create_directories(fs::path(dest).parent_path(), ec);
    ec.clear();
    fs::rename(up.path, dest, ec);
    if (ec) {   // different file systems etc.: copy + delete
        ec.clear();
        fs::copy_file(up.path, dest, fs::copy_options::overwrite_existing, ec);
        if (!ec) fs::remove(up.path, ec), ec.clear();
    }
    if (ec) {
        logLine("! could not move file: %s", ec.message().c_str());
        // The record is removed by the caller: leave no orphan .part/.meta (must not revive after a restart)
        std::error_code rm;
        fs::remove(up.path, rm);
        fs::remove(up.path + ".meta", rm);
        return 0;
    }
    fs::remove(up.path + ".meta", ec);

    StoredFile f;
    f.id = id;
    f.size = up.size;
    f.name = up.fileName;
    f.uploader = up.ownerName;
    f.ts = nowMs();
    f.channelId = up.channelId;
    std::string dmPeerL;
    if (!up.dmTo.empty()) {
        dmPeerL = lowerAscii(up.dmTo);
        f.dmA = std::min(up.ownerL, dmPeerL);
        f.dmB = std::max(up.ownerL, dmPeerL);
    }
    files_[id] = f;
    filesTotal_ += f.size;
    enforceQuota(id);
    storage_.saveFiles(files_);
    logLine("  file uploaded #%llu %s (%.1f MB) - %s  [total %.1f MB]", (unsigned long long)id, f.name.c_str(),
            double(f.size) / 1048576.0, up.ownerName.c_str(), double(filesTotal_) / 1048576.0);

    proto::ChatEntry e;
    e.channelId = dmPeerL.empty() ? up.channelId : 0;
    Session* owner = findUserByName(up.ownerL);
    e.userId = owner ? owner->user.id : 0;
    e.userName = up.ownerName;
    e.text = up.caption;
    e.fileId = id;
    e.fileName = f.name;
    e.fileSize = f.size;
    if (!dmPeerL.empty()) {
        auto pit = profiles_.find(dmPeerL);
        e.toName = pit != profiles_.end() ? pit->second.first : up.dmTo;
    }
    (void)key;
    if (dmPeerL.empty() && !channels_.count(e.channelId)) return id; // the message is skipped if the room was deleted
    if (!postMessage(std::move(e), dmPeerL))
        logLine("! could not save file message (disk/permission problem): #%llu", (unsigned long long)id);
    return id;
}

void Server::handleFile(const std::shared_ptr<Session>& sp, proto::Msg type, proto::Reader& r) {
    Session& s = *sp;
    if (!findUser(s.fileOwner)) { s.close("owner session closed"); return; }

    switch (type) {
    case proto::Msg::Ping: {
        const uint64_t t = r.u64();
        proto::Writer w;
        w.u64(t);
        s.send(proto::Msg::Pong, w.buf);
        break;
    }
    case proto::Msg::UploadBegin: {
        const std::string ukey = r.str();
        const std::string name = safeFileName(r.str());
        const uint64_t size = r.u64();
        const uint32_t ch = r.u32();
        const std::string dmTo = sanitize(r.str(), false);
        const std::string caption = sanitize(r.str(), true).substr(0, 1000);
        if (!r.ok() || ukey.empty() || ukey.size() > 64) break;
        auto reject = [&](const std::string& why) {
            proto::Writer w;
            w.str(ukey);
            w.str(why);
            s.send(proto::Msg::UploadRejected, w.buf);
        };
        const uint64_t maxFile = std::min(cfg_.maxFileMb, cfg_.fileQuotaMb) * 1024ull * 1024ull;
        if (size == 0) { reject("Boş dosya gönderilemez"); break; }
        if (size > maxFile) { reject("Dosya çok büyük (en fazla " + std::to_string(maxFile >> 20) + " MB)"); break; }
        const std::string key = s.lname + "|" + ukey;
        if (dmTo == "#etkinlik") {
            // file for an activity session: participants only, at most 200 MB
            if (!act_.active || !isParticipant(s.lname)) { reject("Etkinliğe katılmadınız"); break; }
            if (size > std::min<uint64_t>(maxFile, 200ull << 20)) { reject("Dosya çok büyük (etkinlik için en fazla 200 MB)"); break; }
            // Session total (files + pending uploads) limit: .part files must not fill the disk in advance
            uint64_t actUsed = 0;
            for (const auto& [bid, b] : actBlobs_) actUsed += b.size;
            for (const auto& [did, doc] : actDocs_) actUsed += doc.size;
            for (const auto& [k, u] : uploads_)
                if (k != key && u.dmTo == "#etkinlik") actUsed += u.size;   // not counted as a continuation of the same file
            if (actUsed + size > kActivitySessionBytes) { reject("Etkinlik dosya alanı doldu"); break; }
        } else if (dmTo == "#eklenti") {
            // plugin package: admin panel 'owner' session only; archive limit; single-stage slot
            Session* own = findUser(s.fileOwner);
            if (!own || !adminStillValid(*own) || own->adminRole != "owner") { reject("Eklenti yüklemek için Admin Panelinde 'owner' oturumu gerekir"); break; }
            if (size > plugin::Limits{}.maxArchive) { reject("Paket çok büyük (en çok 40 MB)"); break; }
            if (plugin_.state == 1) { reject("Önceki paket hâlâ doğrulanıyor; biraz sonra deneyin"); break; }
        } else if (dmTo.empty()) {
            if (!channels_.count(ch)) { reject("Oda bulunamadı"); break; }
        } else if (!profiles_.count(lowerAscii(dmTo))) {
            reject("Kullanıcı bulunamadı");
            break;
        }

        const std::string path = storage_.uploadPath(key);
        auto it = uploads_.find(key);
        if (it == uploads_.end()) {
            // after a server restart match the uploaded record from the meta file by path
            auto old = uploads_.find("@" + path);
            if (old != uploads_.end()) {
                it = uploads_.emplace(key, old->second).first;
                uploads_.erase(old);
            }
        }
        if (it != uploads_.end() && (it->second.size != size || it->second.fileName != name)) {
            it->second.out.reset();
            std::error_code ec;
            fs::remove(it->second.path, ec);
            uploads_.erase(it);
            it = uploads_.end();
        }
        if (it == uploads_.end()) {
            // If the quota applied only at finalize, .part files could fill the disk beforehand:
            // limit the number of pending uploads and the total declared size here.
            constexpr size_t kMaxPendingUploads = 32;
            if (uploads_.size() >= kMaxPendingUploads) {
                reject("Aynı anda çok fazla bekleyen yükleme var; bitenleri bekleyin");
                break;
            }
            // a single account must not monopolize the global slots/quota (the client uploads one at a time)
            constexpr size_t kMaxPendingPerUser = 4;
            size_t mine = 0;
            for (const auto& [k, u] : uploads_) mine += u.ownerL == s.lname;
            if (mine >= kMaxPendingPerUser) {
                reject("Bekleyen yüklemelerin çok fazla; önce bitenleri ya da iptal ettiklerini bekle");
                break;
            }
            if (dmTo != "#etkinlik" && dmTo != "#eklenti") {
                const uint64_t quota = cfg_.fileQuotaMb * 1024ull * 1024ull;
                uint64_t pending = 0;
                for (const auto& [k, u] : uploads_)
                    if (k != key && u.dmTo != "#etkinlik" && u.dmTo != "#eklenti") pending += u.size;
                if (filesTotal_ + pending + size > quota) {
                    reject("Sunucu dosya kotası yetersiz");
                    break;
                }
            }
            Upload up;
            up.ownerL = s.lname;
            up.ownerName = s.user.name;
            up.fileName = name;
            up.size = size;
            up.channelId = dmTo.empty() ? ch : 0;
            up.dmTo = dmTo;
            up.caption = caption;
            up.path = path;
            std::ofstream(path, std::ios::binary | std::ios::trunc).close();
            writeUploadMeta(up);
            it = uploads_.emplace(key, up).first;
        }
        it->second.last = Clock::now();
        proto::Writer w;
        w.str(ukey);
        w.u64(it->second.received);
        s.send(proto::Msg::UploadReady, w.buf);
        break;
    }
    case proto::Msg::UploadChunk: {
        const std::string ukey = r.str();
        const uint64_t offset = r.u64();
        size_t n = 0;
        const uint8_t* data = r.rest(n);
        if (!r.ok() || n == 0) break;   // empty chunk: no progress, wasted loop/CPU
        const std::string key = s.lname + "|" + ukey;
        auto it = uploads_.find(key);
        if (it == uploads_.end()) {
            proto::Writer w;
            w.str(ukey);
            w.str("Yükleme bulunamadı, yeniden başlatın");
            s.send(proto::Msg::UploadRejected, w.buf);
            break;
        }
        Upload& up = it->second;
        if (offset != up.received || up.received + n > up.size) {
            proto::Writer w; // report the resume point again
            w.str(ukey);
            w.u64(up.received);
            s.send(proto::Msg::UploadReady, w.buf);
            break;
        }
        if (!up.out || !up.out->is_open()) {
            up.out = std::make_shared<std::ofstream>(up.path, std::ios::binary | std::ios::app);
        }
        up.out->write(reinterpret_cast<const char*>(data), std::streamsize(n));
        if (!*up.out) {
            logLine("! could not write upload (disk full?)");
            up.out.reset();
            proto::Writer w;
            w.str(ukey);
            w.str("Sunucuda yer kalmadı");
            s.send(proto::Msg::UploadRejected, w.buf);
            break;
        }
        up.received += n;
        up.last = Clock::now();
        if (up.received == up.size) {
            const uint64_t fileId = finalizeUpload(key, up);
            uploads_.erase(it);
            proto::Writer w;
            if (fileId) {
                w.str(ukey);
                w.u64(fileId);
                s.send(proto::Msg::UploadDone, w.buf);
            } else {
                w.str(ukey);
                w.str("Sunucuda dosya kaydedilemedi");
                s.send(proto::Msg::UploadRejected, w.buf);
            }
        }
        break;
    }
    case proto::Msg::UploadCancel: {
        const std::string ukey = r.str();
        auto it = uploads_.find(s.lname + "|" + ukey);
        if (it == uploads_.end()) break;
        it->second.out.reset();
        std::error_code ec;
        fs::remove(it->second.path, ec);
        fs::remove(it->second.path + ".meta", ec);
        uploads_.erase(it);
        break;
    }
    case proto::Msg::DownloadBegin: {
        const uint64_t id = r.u64();
        const uint64_t offset = r.u64();
        if (!r.ok()) break;
        auto err = [&](const std::string& why) {
            proto::Writer w;
            w.u64(id);
            w.str(why);
            s.send(proto::Msg::DownloadError, w.buf);
        };
        auto fit = files_.find(id);
        std::string path, fname;
        uint64_t fsize = 0;
        if (fit != files_.end()) {
            const StoredFile& f = fit->second;
            if (!f.dmA.empty() && s.lname != f.dmA && s.lname != f.dmB) { err("Bu dosyaya erişim izniniz yok"); break; }
            if (f.dmA.empty() && !channels_.count(f.channelId)) { err("Bu dosyanın odası silinmiş"); break; }
            path = storage_.filePath(id);
            fname = f.name;
            fsize = f.size;
        } else if (auto bit = actBlobs_.find(id); bit != actBlobs_.end()) {
            // activity file: current participants only
            if (!isParticipant(s.lname)) { err("Bu dosya yalnızca etkinliğe katılanlar içindir"); break; }
            path = bit->second.path;
            fname = bit->second.name;
            fsize = bit->second.size;
        } else {
            err("Dosya artık sunucuda yok (kota nedeniyle silinmiş olabilir)");
            break;
        }
        if (offset > fsize) { err("Geçersiz devam noktası"); break; }
        bool existing = false;
        for (auto& d : s.downloads)
            if (d.fileId == id) { d.offset = offset; existing = true; }
        // The concurrent download queue was unbounded: a client not reading could pile up requests
        // and grow memory per connection.
        if (!existing && s.downloads.size() >= 8) { err("Aynı anda en fazla 8 dosya indirilebilir"); break; }
        if (!existing) s.downloads.push_back({id, offset, fsize, path, nullptr});
        proto::Writer w;
        w.u64(id);
        w.u64(fsize);
        w.str(fname);
        s.send(proto::Msg::DownloadInfo, w.buf);
        onWritable(s);
        break;
    }
    case proto::Msg::DownloadCancel: {
        const uint64_t id = r.u64();
        for (auto it = s.downloads.begin(); it != s.downloads.end(); ++it)
            if (it->fileId == id) { s.downloads.erase(it); break; }
        break;
    }
    default:
        break;
    }
}

// Download pump: send the next chunk as the send queue drains (at TCP speed)
void Server::onWritable(Session& s) {
    std::vector<uint8_t> buf;
    while (!s.downloads.empty() && s.pendingOut() < 2 * proto::kFileChunk && s.state != Session::State::Closed) {
        auto& d = s.downloads.front();
        if (d.offset >= d.size) {
            proto::Writer w;
            w.u64(d.fileId);
            s.send(proto::Msg::DownloadDone, w.buf);
            s.downloads.pop_front();
            continue;
        }
        const size_t n = size_t(std::min<uint64_t>(proto::kFileChunk, d.size - d.offset));
        buf.resize(n);
        if (!d.in || !d.in->is_open()) d.in = std::make_shared<std::ifstream>(d.path, std::ios::binary);
        std::ifstream& in = *d.in;
        in.clear();
        in.seekg(std::streamoff(d.offset));
        in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(n));
        if (size_t(in.gcount()) != n) {
            proto::Writer w;
            w.u64(d.fileId);
            w.str("Dosya okunamadı");
            s.send(proto::Msg::DownloadError, w.buf);
            s.downloads.pop_front();
            continue;
        }
        proto::Writer w;
        w.buf.reserve(n + 32);
        w.u64(d.fileId);
        w.u64(d.offset);
        w.raw(buf.data(), n);
        d.offset += n;
        s.send(proto::Msg::DownloadChunk, w.buf);
    }
}

void Server::onClosed(const std::shared_ptr<Session>& s, const std::string& reason) {
    sessions_.erase(s);
    if (s->fileConn) return;
    if (s->user.id == 0) return;
    {
        auto it = users_.find(s->user.id);
        if (it == users_.end() || it->second.get() != s.get()) return;   // replaced by a new session
    }

    const uint32_t uid = s->user.id;
    users_.erase(uid);
    activityRemove(s->lname);   // leave the activity (hand over if host)
    if (s->connId) connMap_.erase(s->connId);
    for (auto& [id, other] : users_) other->subscribers.erase(uid);
    if (s->user.flags & proto::FlagStreaming) {
        proto::Writer w;
        w.u32(uid);
        broadcast(proto::Msg::StreamStopped, w.buf);
    }
    proto::Writer w;
    w.u32(uid);
    broadcast(proto::Msg::UserLeft, w.buf);
    logLine("- %s left (%s)  online: %zu", s->user.name.c_str(), reason.c_str(), users_.size());

    // close the user's file connections too
    std::vector<std::shared_ptr<Session>> fileSessions;
    for (const auto& x : sessions_)
        if (x->fileConn && x->fileOwner == uid) fileSessions.push_back(x);
    for (auto& x : fileSessions) x->close("owner left");
}

// ------------------------------------------------------------------ UDP
// On Linux up to 64 packets are read with one recvmmsg call when readable, and outgoing packets are sent in
// batches with sendmmsg: at high packet rates (1080p60 stream + voice) system calls drop ~30 x.
void Server::receiveUdp() {
#ifdef __linux__
    udp_.async_wait(udp::socket::wait_read, [this](const asio::error_code& ec) {
        if (!udp_.is_open() || ec == asio::error::operation_aborted) return;
        if (!ec) drainUdp();
        receiveUdp();
    });
#else
    if (udpBuf_.size() < 2048) udpBuf_.resize(2048);
    udp_.async_receive_from(asio::buffer(udpBuf_), udpFrom_, [this](const asio::error_code& ec, size_t n) {
        if (!ec) {
            handleUdp(udpBuf_.data(), n, udpFrom_);
            flushUdp();
        }
        if (udp_.is_open()) receiveUdp();
    });
#endif
}

void Server::drainUdp() {
#ifdef __linux__
    constexpr int kBatch = 64;
    if (rxBufs_.size() != kBatch) rxBufs_.assign(kBatch, std::vector<uint8_t>(2048));
    mmsghdr msgs[kBatch];
    iovec iov[kBatch];
    sockaddr_storage addrs[kBatch];
    const int fd = udp_.native_handle();
    for (int round = 0; round < 16; ++round) {   // at most 1024 packets; then TCP gets its turn
        for (int i = 0; i < kBatch; ++i) {
            iov[i].iov_base = rxBufs_[size_t(i)].data();
            iov[i].iov_len = rxBufs_[size_t(i)].size();
            std::memset(&msgs[i].msg_hdr, 0, sizeof(msghdr));
            msgs[i].msg_hdr.msg_iov = &iov[i];
            msgs[i].msg_hdr.msg_iovlen = 1;
            msgs[i].msg_hdr.msg_name = &addrs[i];
            msgs[i].msg_hdr.msg_namelen = sizeof(sockaddr_storage);
        }
        const int n = recvmmsg(fd, msgs, kBatch, MSG_DONTWAIT, nullptr);
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) {
            udp::endpoint from;
            const socklen_t al = msgs[i].msg_hdr.msg_namelen;
            if (al > from.capacity()) continue;
            std::memcpy(from.data(), &addrs[i], al);
            from.resize(al);
            handleUdp(rxBufs_[size_t(i)].data(), msgs[i].msg_len, from);
        }
        flushUdp();
        if (n < kBatch) break;
    }
#endif
}

void Server::sendUdp(Session& to, const uint8_t* inner, size_t n) {
    static_assert(sizeof(OutPkt::data) >= sona::media::kMaxWire);
    if (!to.udpBound || !to.sealer) return;
    if (outN_ == outQ_.size()) flushUdp();
    OutPkt& o = outQ_[outN_];
    const size_t wire = to.sealer->seal(inner, n, o.data);
    if (!wire) { ++udpDropped_; return; }
    o.to = to.udpEndpoint;
    o.len = uint16_t(wire);
    ++outN_;
}

bool Server::issueMediaKeys(Session& s) {
    using sona::crypto::randomBytes;
    proto::MediaKeys k;
    const bool first = !s.connId;
    if (first) {
        do {
            if (!randomBytes(&k.connId, sizeof(k.connId))) return false;
        } while (!k.connId || connMap_.count(k.connId));
        if (!randomBytes(s.fileToken, sizeof(s.fileToken))) return false;
    } else {
        k.connId = s.connId;
    }
    k.epoch = uint8_t(first ? 0 : s.epoch + 1);
    std::memcpy(k.fileToken, s.fileToken, sizeof(k.fileToken));
    if (!randomBytes(k.c2sKey, sizeof(k.c2sKey)) || !randomBytes(k.c2sIv, sizeof(k.c2sIv)) ||
        !randomBytes(k.s2cKey, sizeof(k.s2cKey)) || !randomBytes(k.s2cIv, sizeof(k.s2cIv))) return false;
    auto sealer = sona::media::Sealer::create(k.s2cKey, k.s2cIv, k.connId, k.epoch);
    auto opener = sona::media::Opener::create(k.c2sKey, k.c2sIv, k.connId, k.epoch);
    if (!sealer || !opener) return false;
    if (first) {
        s.connId = k.connId;
        connMap_[k.connId] = s.user.id;
        s.sealer = std::move(sealer);
        s.opener = std::move(opener);
    } else {
        // packets use the old key until the client sends its first packet with the new one
        s.nextSealer = std::move(sealer);
        s.nextOpener = std::move(opener);
    }
    s.keyedAt = Clock::now();
    proto::Writer w;
    w.mediaKeys(k);
    s.send(proto::Msg::MediaKeys, w.buf);
    sona::crypto::secureWipe(&k, sizeof(k));
    if (!w.buf.empty()) sona::crypto::secureWipe(w.buf.data(), w.buf.size());
    return true;
}

Session* Server::openUdp(const uint8_t* wire, size_t n, const udp::endpoint& from, uint8_t* inner, size_t& innerLen) {
    sona::media::Header h;
    if (!sona::media::parseHeader(wire, n, h)) return nullptr;
    const auto it = connMap_.find(h.connId);   // unknown id: no key operation
    if (it == connMap_.end()) return nullptr;
    Session* s = findUser(it->second);
    if (!s) return nullptr;
    const auto now = Clock::now();
    const bool known = s->udpBound && s->udpEndpoint == from;
    if (!known) {   // limit floods with forged sources; those from a bound address are unaffected
        badOpenTokens_ = std::min(200.0, badOpenTokens_ + std::chrono::duration<double>(now - badOpenRefill_).count() * 200.0);
        badOpenRefill_ = now;
        if (badOpenTokens_ < 1.0) { ++udpRateLimited_; return nullptr; }
    }

    if (s->prevOpener && now > s->prevUntil) s->prevOpener.reset();
    bool newest = false;
    int len = -1;
    if (s->opener && h.epoch == s->opener->epoch()) {
        len = s->opener->open(wire, n, inner, &newest);
    } else if (s->nextOpener && h.epoch == s->nextOpener->epoch()) {
        len = s->nextOpener->open(wire, n, inner, &newest);
        if (len >= 0) {   // the client switched to the new key
            s->prevOpener = std::move(s->opener);
            s->prevUntil = now + std::chrono::seconds(5);
            s->opener = std::move(s->nextOpener);
            s->sealer = std::move(s->nextSealer);
            s->epoch = h.epoch;
        }
    } else if (s->prevOpener && h.epoch == s->prevOpener->epoch()) {
        len = s->prevOpener->open(wire, n, inner, nullptr);   // an old key cannot change the address
    }
    if (len < 0) {
        ++udpRejected_;
        if (!known) badOpenTokens_ -= 1.0;
        return nullptr;
    }
    // The address changes only on an authenticated packet that is the newest so far, at most once a second
    if (!known && newest && (!s->udpBound || now - s->lastRebind >= std::chrono::seconds(1))) {
        s->udpEndpoint = from;
        s->udpBound = true;
        s->lastRebind = now;
    }
    innerLen = size_t(len);
    return s;
}

void Server::flushUdp() {
    if (outN_ == 0) return;
#ifdef __linux__
    constexpr size_t kBatch = 64;
    const int fd = udp_.native_handle();
    size_t done = 0;
    while (done < outN_) {
        mmsghdr msgs[kBatch];
        iovec iov[kBatch];
        const size_t cnt = std::min(kBatch, outN_ - done);
        for (size_t i = 0; i < cnt; ++i) {
            OutPkt& o = outQ_[done + i];
            iov[i].iov_base = o.data;
            iov[i].iov_len = o.len;
            std::memset(&msgs[i].msg_hdr, 0, sizeof(msghdr));
            msgs[i].msg_hdr.msg_iov = &iov[i];
            msgs[i].msg_hdr.msg_iovlen = 1;
            msgs[i].msg_hdr.msg_name = o.to.data();
            msgs[i].msg_hdr.msg_namelen = socklen_t(o.to.size());
        }
        const int r = sendmmsg(fd, msgs, unsigned(cnt), MSG_DONTWAIT);
        if (r <= 0) {
            // EAGAIN (send buffer full) or bad destination: drop this packet, continue with the rest
            ++udpDropped_;
            ++done;
            continue;
        }
        for (int i = 0; i < r; ++i) udpOut_ += outQ_[done + size_t(i)].len;
        udpPktOut_ += uint64_t(r);
        done += size_t(r);
    }
#else
    for (size_t i = 0; i < outN_; ++i) {
        asio::error_code ec;
        udp_.send_to(asio::buffer(outQ_[i].data, outQ_[i].len), outQ_[i].to, 0, ec);
        if (!ec) { udpOut_ += outQ_[i].len; ++udpPktOut_; }
        else ++udpDropped_;
    }
#endif
    outN_ = 0;
}

void Server::handleNack(Session& viewer, const uint8_t* body, size_t n) {
    if (n < 10) return;
    const uint32_t sid = proto::getU32(body);
    const uint32_t frameId = proto::getU32(body + 4);
    const uint16_t cnt = proto::getU16(body + 8);
    if (cnt == 0 || cnt > proto::kMaxNackEntries || n < 10 + size_t(cnt) * 2) return;
    Session* t = findUser(sid);
    if (!t || !t->rtx || !t->subscribers.count(viewer.user.id) || !viewer.udpBound) return;

    // Two-level rate limit. The former fixed 600 pkt/s + 300 burst could not resend a 40 Mbps 4K key frame
    // (~900+ packets) completely (frame timeout → new IDR request). The increase is measured:
    //   per viewer  1500 pkt/s, 1500 burst (covers one 4K IDR; sustained ≈14 Mbps RTX ceiling)
    //   server wide 12000 pkt/s, 12000 burst (a NACK flood's encrypt+send CPU is bounded regardless of session count)
    const auto now = Clock::now();
    viewer.nackTokens = std::min(kNackViewerBurst, viewer.nackTokens +
        std::chrono::duration<double>(now - viewer.nackRefill).count() * kNackViewerRate);
    viewer.nackRefill = now;
    rtxGlobalTokens_ = std::min(kNackGlobalBurst, rtxGlobalTokens_ +
        std::chrono::duration<double>(now - rtxGlobalRefill_).count() * kNackGlobalRate);
    rtxGlobalRefill_ = now;

    auto resend = [&](const RtxCache::Slot* sl) {
        if (!sl || viewer.nackTokens < 1) return false;
        if (rtxGlobalTokens_ < 1) { ++rtxGlobalLimited_; return false; }
        viewer.nackTokens -= 1;
        rtxGlobalTokens_ -= 1;
        sendUdp(viewer, sl->data, sl->len);   // sealed again with a new counter
        ++rtxSent_;
        return true;
    };
    for (uint16_t i = 0; i < cnt; ++i) {
        const uint16_t idx = proto::getU16(body + 10 + size_t(i) * 2);
        if (idx == proto::kNackWholeFrame) {
            const RtxCache::Slot* first = t->rtx->get(frameId, 0);
            if (!first || first->len < proto::kVideoHeaderSize) continue;
            const uint16_t fragCount = proto::getU16(first->data + proto::kUdpHeaderSize + 6);
            for (uint16_t k = 0; k < fragCount; ++k)
                if (!resend(t->rtx->get(frameId, k))) break;
        } else {
            resend(t->rtx->get(frameId, idx));
        }
    }
}

void Server::handleUdp(uint8_t* wire, size_t wireLen, const udp::endpoint& from) {
    udpIn_ += wireLen;
    ++udpPktIn_;
    uint8_t p[proto::kMaxUdpPacket];
    size_t n = 0;
    Session* s = openUdp(wire, wireLen, from, p, n);
    if (!s) return;
    proto::UdpHeader h;
    if (!proto::parseUdpHeader(p, n, h)) return;
    proto::putU32(p + 4, s->user.id);   // the server writes the sender id

    if (h.type == proto::Udp::Hello) {
        uint8_t ack[proto::kUdpHeaderSize];
        proto::writeUdpHeader(ack, proto::Udp::HelloAck, 0);
        sendUdp(*s, ack, sizeof(ack));
        return;
    }

    // Limit data packets per session: an authenticated client must not choke the server and viewers with
    // room/subscriber fan-out at line rate.
    // Voice and video spend from separate buckets: a video flood (or excess NACK) does not drop the same
    // session's voice (measured: with a shared bucket a 12k pkt/s flood lost 9.7% of microphone, 62% of stream audio).
    //   audio (Voice + StreamAudio): 300 pkt/s — normally 50–100 (10/20 ms) + stream audio 50 + VAD pre-roll burst
    //   video + NACK: 8000 pkt/s — 4K60 40 Mbps + 25% FEC ≈ 5300 pkt/s
    {
        const bool audio = h.type == proto::Udp::Voice || h.type == proto::Udp::StreamAudio;
        const bool media = h.type == proto::Udp::Video || h.type == proto::Udp::VideoNack;
        if (audio || media) {
            const auto now = Clock::now();
            double& tokens = audio ? s->audioTokens : s->udpTokens;
            Clock::time_point& refill = audio ? s->audioRefill : s->udpRefill;
            const double rate = audio ? 300.0 : 8000.0;
            tokens = std::min(rate, tokens + std::chrono::duration<double>(now - refill).count() * rate);
            refill = now;
            if (tokens < 1.0) { ++udpRateLimited_; return; }
            tokens -= 1.0;
        }
    }

    switch (h.type) {
    case proto::Udp::Ping:
        p[1] = uint8_t(proto::Udp::Pong);
        sendUdp(*s, p, n);
        break;
    case proto::Udp::Voice: {
        const uint32_t ch = s->user.channelId;
        if (ch == 0 || s->serverMuted || (s->user.flags & (proto::FlagMuted | proto::FlagDeafened))) break;
        for (const auto& [id, o] : users_) {
            if (id == s->user.id || !o->udpBound || o->user.channelId != ch) continue;
            if (o->user.flags & proto::FlagDeafened) continue;
            sendUdp(*o, p, n);
        }
        break;
    }
    case proto::Udp::Video:
        if (!(s->user.flags & proto::FlagStreaming)) break;
        if (n >= proto::kVideoHeaderSize && !(p[proto::kUdpHeaderSize + 8] & proto::VideoFec)) {
            if (!s->rtx) s->rtx = std::make_unique<RtxCache>();
            s->rtx->put(proto::getU32(p + proto::kUdpHeaderSize), proto::getU16(p + proto::kUdpHeaderSize + 4), p, n);
        }
        [[fallthrough]];
    case proto::Udp::StreamAudio:
        if (!(s->user.flags & proto::FlagStreaming)) break;
        for (uint32_t sub : s->subscribers) {
            Session* o = findUser(sub);
            if (o) sendUdp(*o, p, n);
        }
        break;
    case proto::Udp::VideoNack:
        handleNack(*s, p + proto::kUdpHeaderSize, n - proto::kUdpHeaderSize);
        break;
    default:
        break;
    }
}

// Shutdown: write pending state, final sqlite checkpoint + clean close (no open statement)
void Server::flush() {
    stopConversions();
    if (readsDirty_) { storage_.saveReads(reads_); readsDirty_ = false; }
    saveActivityPersist();
    retryPendingActivityData();
    if (!storage_.close()) logLine("! storage did not close cleanly (open statement or checkpoint error)");
}

// -------------------------------------------------------------- maintenance
void Server::housekeeping() {
    timer_.expires_after(std::chrono::seconds(1));
    timer_.async_wait([this](const asio::error_code& ec) {
        if (ec) return;
        const auto now = Clock::now();
        pollTlsFiles(now);
        adminSweep(now);
        std::vector<std::shared_ptr<Session>> expired;
        for (const auto& s : sessions_) {
            if (s->state != Session::State::Ready && now - s->created > kHandshakeTimeout) expired.push_back(s);
            else if (now - s->lastRecv > kIdleTimeout) expired.push_back(s);
        }
        for (auto& s : expired) s->close("timed out");

        std::vector<std::shared_ptr<Session>> stale;
        for (const auto& [id, s] : users_)
            if (s->sealer && !s->nextOpener &&
                (now - s->keyedAt >= std::chrono::seconds(cfg_.rekeySeconds) || s->sealer->sent() >= (1ull << 30)))
                stale.push_back(s);
        for (auto& s : stale)
            if (!issueMediaKeys(*s)) s->close("key renewal failed");

        for (auto it = failures_.begin(); it != failures_.end();) {
            if (it->second.bannedUntil < now && now - it->second.first > std::chrono::minutes(5)) it = failures_.erase(it);
            else ++it;
        }

        storage_.maintenance();   // sqlite: checkpoint above the WAL threshold (does nothing in file mode)
        if (storage_.sqliteMode() && storage_.stats().checkpoints != ckptSeen_) {   // her tekil duraklama kaydedilir
            ckptSeen_ = storage_.stats().checkpoints;
            logLine("  checkpoint #%llu: %llu µs (WAL %lld KB)", (unsigned long long)ckptSeen_,
                    (unsigned long long)storage_.stats().lastCheckpointUs, (long long)(storage_.stats().lastCheckpointWalBytes / 1024));
        }

        // write read marks and persistent activity data to disk at most every 5 s
        if (now - readsSaved_ > std::chrono::seconds(5)) {
            if (readsDirty_) storage_.saveReads(reads_);
            readsDirty_ = false;
            saveActivityPersist();
            retryPendingActivityData();
            readsSaved_ = now;
        }

        // close the file handle of uploads without data for 1 minute (open files must not accumulate)
        for (auto& [k, up] : uploads_)
            if (up.out && now - up.last > std::chrono::seconds(60)) up.out.reset();

        // remove half uploads untouched for 72 hours
        if (now - lastUploadSweep_ > std::chrono::minutes(10)) {
            lastUploadSweep_ = now;
            for (auto it = uploads_.begin(); it != uploads_.end();) {
                // a reservation that received no byte is dropped after 1 hour; an upload with data (resumable) after 72 hours
                const auto ttl = it->second.received == 0 ? std::chrono::hours(1) : kUploadExpiry;
                if (now - it->second.last > ttl) {
                    it->second.out.reset();
                    std::error_code e2;
                    fs::remove(it->second.path, e2);
                    fs::remove(it->second.path + ".meta", e2);
                    it = uploads_.erase(it);
                } else {
                    ++it;
                }
            }
        }

        if (now - lastStats_ >= std::chrono::seconds(cfg_.statsIntervalSec) && !users_.empty()) {
            const double secs = std::chrono::duration<double>(now - lastStats_).count();
            int streams = 0;
            for (const auto& [id, s] : users_) streams += (s->user.flags & proto::FlagStreaming) ? 1 : 0;
            logLine("status: %zu users, %d streams, UDP in %.2f Mbps / out %.2f Mbps, retransmits %llu, dropped %llu, "
                    "rate-limited %llu, rejected (AEAD/replay) %llu, RTX budget refusals %llu, packets in %llu / out %llu",
                    users_.size(), streams,
                    double(udpIn_ - lastUdpIn_) * 8 / secs / 1e6, double(udpOut_ - lastUdpOut_) * 8 / secs / 1e6,
                    (unsigned long long)(rtxSent_ - lastRtx_), (unsigned long long)udpDropped_,
                    (unsigned long long)udpRateLimited_, (unsigned long long)udpRejected_,
                    (unsigned long long)rtxGlobalLimited_, (unsigned long long)udpPktIn_, (unsigned long long)udpPktOut_);
            // Upload loss (client -> server), per user: separates a bad uplink / server receive drops from download loss.
            for (const auto& [id, s] : users_) {
                if (!s->opener) continue;
                uint64_t expected = 0, received = 0;
                s->opener->takeLossWindow(expected, received);
                if (expected < 200 || received >= expected) continue;
                const double pct = 100.0 * double(expected - received) / double(expected);
                const bool streaming = (s->user.flags & proto::FlagStreaming) != 0;
                if (pct < 1.0 && !streaming) continue;
                logLine("uplink loss: %s %.1f%% (%llu of %llu packets)%s", s->user.name.c_str(), pct,
                        (unsigned long long)(expected - received), (unsigned long long)expected,
                        streaming ? " [streaming]" : "");
            }
            if (storage_.sqliteMode()) {
                const auto& ss = storage_.stats();
                logLine("storage (sqlite): WAL %lld KB (peak %lld KB), checkpoints %llu (failed %llu), max %llu µs, total %.1f ms, write errors %llu, pending frames peak %llu, WAL>256MB warnings %llu",
                        (long long)(ss.walBytes / 1024), (long long)(ss.walMaxBytes / 1024), (unsigned long long)ss.checkpoints, (unsigned long long)ss.checkpointFails,
                        (unsigned long long)ss.checkpointMaxUs, double(ss.checkpointTotalUs) / 1000.0, (unsigned long long)ss.writeFails,
                        (unsigned long long)ss.pendingFramesMax, (unsigned long long)ss.walWarn);
            }
            if (probeOn_ && !probeLat_.empty()) {
                std::sort(probeLat_.begin(), probeLat_.end());
                const auto pct = [&](double q) { return probeLat_[size_t(q * double(probeLat_.size() - 1))]; };
                logLine("loop latency (µs): samples %zu p50 %u p99 %u p99.9 %u max %u", probeLat_.size(), pct(0.5),
                        pct(0.99), pct(0.999), probeLat_.back());
                probeLat_.clear();
            }
            lastRtx_ = rtxSent_;
            lastUdpIn_ = udpIn_;
            lastUdpOut_ = udpOut_;
            lastStats_ = now;
        }
        housekeeping();
    });
}

// =============================================================================
//  Read marks
// =============================================================================
std::string Server::convKey(uint32_t ch, const std::string& aL, const std::string& bL) {
    if (aL.empty()) return "c:" + std::to_string(ch);
    return "d:" + std::min(aL, bL) + "|" + std::max(aL, bL);
}

// Per-user DM clear limit: under "x:<conversation key>" in the read map (same path for file and sqlite back ends)
uint64_t Server::dmClearedThrough(const std::string& meL, const std::string& peerL) const {
    auto it = reads_.find("x:" + convKey(0, meL, peerL));
    if (it == reads_.end()) return 0;
    auto jt = it->second.find(meL);
    return jt == it->second.end() ? 0 : jt->second;
}

std::string Server::displayName(const std::string& lname) const {
    auto it = profiles_.find(lname);
    return it == profiles_.end() ? lname : it->second.first;
}

void Server::sendReadState(Session& s, uint32_t ch, const std::string& peerL) {
    const std::string key = peerL.empty() ? convKey(ch, {}, {}) : convKey(0, s.lname, peerL);
    proto::Writer w;
    w.u32(peerL.empty() ? ch : 0);
    w.str(peerL.empty() ? std::string() : displayName(peerL));
    auto it = reads_.find(key);
    if (it == reads_.end()) {
        w.u16(0);
    } else {
        w.u16(uint16_t(std::min<size_t>(it->second.size(), 4000)));
        size_t n = 0;
        for (const auto& [l, id] : it->second) {
            if (++n > 4000) break;
            w.str(displayName(l));
            w.u64(id);
        }
    }
    s.send(proto::Msg::ReadState, w.buf);
}

// =============================================================================
//  Etkinlikler
// =============================================================================
bool Server::isParticipant(const std::string& lname) const {
    return act_.active && std::find(act_.participants.begin(), act_.participants.end(), lname) != act_.participants.end();
}

std::vector<uint8_t> Server::activityStatusPayload() const {
    proto::Writer w;
    w.u8(act_.active ? 1 : 0);
    w.str(act_.id);
    w.str(act_.name);
    w.str(act_.icon);
    w.str(act_.version);
    w.str(act_.entry);
    w.str(act_.hostL.empty() ? std::string() : displayName(act_.hostL));
    w.str(act_.starterL.empty() ? std::string() : displayName(act_.starterL));
    w.u64(act_.startedMs);
    w.u16(uint16_t(act_.maxPlayers));
    w.u16(uint16_t(act_.participants.size()));
    for (const auto& l : act_.participants) w.str(displayName(l));
    return w.buf;
}

void Server::broadcastActivityStatus() { broadcast(proto::Msg::ActivityStatus, activityStatusPayload()); }

void Server::sendToParticipants(proto::Msg type, const std::vector<uint8_t>& payload, const std::string& onlyL) {
    for (const auto& l : act_.participants) {
        if (!onlyL.empty() && l != onlyL) continue;
        if (Session* p = findUserByName(l)) p->send(type, payload);
    }
}

void Server::endActivity(const std::string& why) {
    if (!act_.active) return;
    saveActivityPersist();
    if (act_.persistDirty)   // not written: keep the content separately because act_ is reset
        pendingPersist_[act_.id] = activityDataBody();
    if (!actDocs_.empty()) logLine("  activity files deleted (%zu)", actDocs_.size());
    actClearFiles();
    logLine("  activity ended: %s (%s)", act_.name.c_str(), why.c_str());
    act_ = ActivitySession{};
    broadcastActivityStatus();
}

// keys starting with "kalici/" survive the end of an activity (such as an all-time score table) and are restored
// with the state when it starts again. File: <data>/activity-data/<id>.tsv (key<TAB>JSON)
void Server::loadActivityPersist() {
    std::ifstream file(activityDataPath(act_.id));
    std::istringstream mem;
    const auto pending = pendingPersist_.find(act_.id);
    if (pending != pendingPersist_.end()) {   // the version in memory is newer than disk: load from there, the session will write it
        mem.str(pending->second);
        pendingPersist_.erase(pending);
        act_.persistDirty = true;
    }
    std::istream& in = act_.persistDirty ? static_cast<std::istream&>(mem) : static_cast<std::istream&>(file);
    std::string line;
    while (std::getline(in, line)) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        std::string k = line.substr(0, tab), v = line.substr(tab + 1);
        if (!isPersistKey(k) || v.empty() || act_.state.size() >= 1024) continue;
        if (act_.stateBytes + k.size() + v.size() > (2u << 20)) break;
        act_.stateBytes += k.size() + v.size();
        act_.state[std::move(k)] = std::move(v);
    }
}

std::string Server::activityDataBody() const {
    std::string body;
    for (const auto& [k, v] : act_.state)
        if (isPersistKey(k) && k.find_first_of("\t\n") == std::string::npos && v.find_first_of("\t\n") == std::string::npos)
            body += k + '\t' + v + '\n';
    return body;
}

void Server::saveActivityPersist() {
    if (!act_.active || !act_.persistDirty) return;
    act_.persistDirty = false;
    const std::string body = activityDataBody();
    if (!writeActivityData(act_.id, body)) act_.persistDirty = true;   // sonraki turda yeniden denenir
}

bool Server::writeActivityData(const std::string& id, const std::string& body) {
    std::error_code ec;
    fs::create_directories(cfg_.dataDir + "/activity-data", ec);
    const std::string path = activityDataPath(id), tmp = path + ".tmp";
    if (body.empty()) { fs::remove(path, ec); return true; }
    bool ok;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << body;
        out.close();          // ENOSPC may surface at close()/flush from the buffer
        ok = !out.fail();
    }
    if (ok) {
        fs::rename(tmp, path, ec);
        ok = !ec;
    }
    if (!ok) {
        fs::remove(tmp, ec);
        logLine("ERROR: could not write activity data: %s", path.c_str());
    }
    return ok;
}

void Server::retryPendingActivityData() {
    for (auto it = pendingPersist_.begin(); it != pendingPersist_.end();)
        it = writeActivityData(it->first, it->second) ? pendingPersist_.erase(it) : std::next(it);
}

void Server::activityRemove(const std::string& lname) {
    if (!isParticipant(lname)) return;
    act_.participants.erase(std::remove(act_.participants.begin(), act_.participants.end(), lname), act_.participants.end());
    if (act_.participants.empty()) {
        endActivity("herkes ayrıldı");
        return;
    }
    if (act_.hostL == lname) act_.hostL = act_.participants.front();   // hosting passes to the next one
    broadcastActivityStatus();
}

void Server::handleActivity(Session& s, proto::Msg type, proto::Reader& r) {
    // at most 60 event/state messages per second
    auto rateOk = [&s] {
        const auto now = Clock::now();
        if (now - s.actWindow > std::chrono::seconds(1)) { s.actWindow = now; s.actCount = 0; }
        return ++s.actCount <= 60;
    };
    auto sendSnapshot = [this, &s] {
        proto::Writer w;
        w.u16(uint16_t(act_.state.size()));
        for (const auto& [k, v] : act_.state) { w.str(k); w.str(v); }
        s.send(proto::Msg::ActivitySnapshot, w.buf);
    };

    switch (type) {
    case proto::Msg::ActivityList: {
        // 1 list per second per session. Scan cost is bounded in the registry:
        // the change signature is checked every 500 ms, a full scan happens only when it
        // changes or the 5 s fallback expires.
        const auto now = Clock::now();
        if (now - s.actListAt < std::chrono::seconds(1)) break;
        s.actListAt = now;
        const auto& pk = activities_.packages(true);
        proto::Writer w;
        size_t allowedCount = 0;
        for (const auto& [id, p] : pk) allowedCount += activityAllowed(id) ? 1 : 0;
        w.u16(uint16_t(std::min<size_t>(allowedCount, 500)));
        size_t n = 0;
        // packages not in the allowlist are not counted: filtered before the count is written
        for (const auto& [id, p] : pk) {
            if (!activityAllowed(id)) continue;
            if (++n > 500) break;
            w.str(p.id);
            w.str(p.name);
            w.str(p.description);
            w.str(p.icon);
            w.str(p.version);
            w.u16(uint16_t(p.minPlayers));
            w.u16(uint16_t(p.maxPlayers));
        }
        s.send(proto::Msg::ActivityCatalog, w.buf);
        break;
    }
    case proto::Msg::ActivityStart: {
        const std::string id = r.str();
        if (!r.ok()) break;
        if (act_.active) { sendError(s, "Zaten aktif bir etkinlik var: " + act_.name); break; }
        const ActivityPackage* p = ActivityRegistry::validId(id) ? activities_.find(id) : nullptr;
        if (p && !activityAllowed(id)) { sendError(s, "Bu etkinlik bu sunucuda etkin değil"); break; }
        if (!p) { sendError(s, "Etkinlik bulunamadı"); break; }
        act_ = ActivitySession{};
        act_.active = true;
        act_.id = p->id;
        act_.name = p->name;
        act_.icon = p->icon;
        act_.version = p->version;
        act_.entry = p->entry;
        act_.maxPlayers = p->maxPlayers;
        act_.starterL = act_.hostL = s.lname;
        act_.participants = {s.lname};
        act_.startedMs = nowMs();
        actClearFiles();
        loadActivityPersist();
        logLine("  %s started activity: %s", s.user.name.c_str(), act_.name.c_str());
        broadcastActivityStatus();
        sendSnapshot();
        break;
    }
    case proto::Msg::ActivityJoin: {
        if (!act_.active) { sendError(s, "Aktif etkinlik yok"); break; }
        if (!isParticipant(s.lname)) {
            if (int(act_.participants.size()) >= act_.maxPlayers) { sendError(s, "Etkinlik dolu"); break; }
            act_.participants.push_back(s.lname);
            if (act_.hostL.empty()) act_.hostL = s.lname;
            broadcastActivityStatus();
        }
        sendSnapshot();
        break;
    }
    case proto::Msg::ActivityLeave:
        activityRemove(s.lname);
        break;
    case proto::Msg::ActivityStop:
        if (!act_.active) break;
        if (!isParticipant(s.lname) || (s.lname != act_.starterL && s.lname != act_.hostL)) { sendError(s, "Etkinliği yalnızca başlatan ya da ev sahibi bitirebilir"); break; }
        endActivity(s.user.name + " bitirdi");
        break;
    case proto::Msg::ActivityManifestReq: {
        const std::string id = r.str();
        if (!r.ok() || !ActivityRegistry::validId(id)) break;
        const ActivityPackage* p = activityAllowed(id) ? activities_.find(id) : nullptr;
        if (!p) { sendError(s, "Etkinlik bulunamadı"); break; }
        proto::Writer w;
        w.str(p->id);
        w.str(p->version);
        w.str(p->entry);
        w.u16(uint16_t(p->files.size()));
        for (const auto& f : p->files) {
            w.str(f.path);
            w.u32(uint32_t(f.size));
            w.str(f.sha256);
        }
        s.send(proto::Msg::ActivityManifest, w.buf);
        break;
    }
    case proto::Msg::ActivityFileReq: {
        const std::string id = r.str(), path = r.str();
        const uint32_t offset = r.u32();
        if (!r.ok() || !ActivityRegistry::validId(id)) break;
        const ActivityPackage* p = activityAllowed(id) ? activities_.find(id) : nullptr;
        const ActivityFile* f = p ? p->file(path) : nullptr;
        if (!f || offset > f->size) break;
        const size_t n = size_t(std::min<uint64_t>(proto::kActivityChunk, f->size - offset));
        std::vector<uint8_t> buf(n);
        if (n) {
            std::ifstream in(activities_.filePath(*p, f->path), std::ios::binary);
            in.seekg(std::streamoff(offset));
            in.read(reinterpret_cast<char*>(buf.data()), std::streamsize(n));
            if (size_t(in.gcount()) != n) break;
        }
        proto::Writer w;
        w.str(p->id);
        w.str(f->path);
        w.u32(offset);
        w.u32(uint32_t(f->size));
        w.u32(uint32_t(n));
        w.raw(buf.data(), n);
        s.send(proto::Msg::ActivityFileChunk, w.buf);
        break;
    }
    case proto::Msg::ActivitySend: {
        const std::string t = r.str(), to = lowerAscii(r.str()), payload = r.str();
        if (!r.ok() || !isParticipant(s.lname)) break;
        if (t.empty() || t.size() > 64 || payload.size() > proto::kActivityValueMax || !validUtf8(t) || !rateOk()) break;
        proto::Writer w;
        w.str(s.user.name);
        w.str(t);
        w.str(payload);
        sendToParticipants(proto::Msg::ActivityEvent, w.buf, to);
        break;
    }
    case proto::Msg::ActivitySet: {
        const std::string key = r.str(), value = r.str();
        if (!r.ok() || !isParticipant(s.lname)) break;
        if (key.empty() || key.size() > 128 || value.size() > proto::kActivityValueMax || !validUtf8(key) || !rateOk()) break;
        if (key[0] == '_') break;   // keys starting with "_" are written only by the server (such as _dosya/)
        auto it = act_.state.find(key);
        const size_t old = it == act_.state.end() ? 0 : key.size() + it->second.size();
        const size_t add = value.empty() ? 0 : key.size() + value.size();
        if (it == act_.state.end() && !value.empty() && act_.state.size() >= 1024) { sendError(s, "Etkinlik durumu dolu"); break; }
        if (act_.stateBytes - old + add > (2u << 20)) { sendError(s, "Etkinlik durumu dolu"); break; }
        if (value.empty()) {
            if (it == act_.state.end()) break;
            act_.state.erase(it);
        } else {
            act_.state[key] = value;
        }
        act_.stateBytes = act_.stateBytes - old + add;
        if (isPersistKey(key)) act_.persistDirty = true;
        proto::Writer w;
        w.str(key);
        w.str(value);
        w.str(s.user.name);
        sendToParticipants(proto::Msg::ActivityStateKey, w.buf);
        break;
    }
    case proto::Msg::ActivityClearPrefix: {
        const std::string prefix = r.str();
        if (!r.ok() || !isParticipant(s.lname) || prefix.empty() || prefix.size() > 128 || prefix[0] == '_' || !rateOk()) break;
        std::vector<std::string> gone;
        for (auto it = act_.state.lower_bound(prefix); it != act_.state.end() && it->first.rfind(prefix, 0) == 0;) {
            act_.stateBytes -= it->first.size() + it->second.size();
            if (isPersistKey(it->first)) act_.persistDirty = true;
            gone.push_back(it->first);
            it = act_.state.erase(it);
        }
        for (const auto& k : gone) {
            proto::Writer w;
            w.str(k);
            w.str("");
            w.str(s.user.name);
            sendToParticipants(proto::Msg::ActivityStateKey, w.buf);
        }
        break;
    }
    case proto::Msg::ActivityDeleteFile: {
        const uint64_t id = r.u64();
        if (!r.ok() || !isParticipant(s.lname)) break;
        auto it = actDocs_.find(id);
        if (it == actDocs_.end()) break;
        if (s.lname != it->second.uploaderL && s.lname != act_.starterL && s.lname != act_.hostL) {
            sendError(s, "Dosyayı yalnızca yükleyen, başlatan ya da ev sahibi silebilir");
            break;
        }
        logLine("  activity file deleted: %s (%s)", it->second.name.c_str(), s.user.name.c_str());
        actDeleteDoc(id);
        break;
    }
    default:
        break;
    }
}

// =============================================================================
//  Activity files and presentation conversion
// =============================================================================
namespace {
std::string jsonStr(const std::string& in) {
    std::string o = "\"";
    for (unsigned char c : in) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
            else o += char(c);
        }
    }
    return o + "\"";
}

}  // namespace

void Server::setServerKey(const std::string& key, const std::string& value) {
    if (key.empty() || key.size() > 128 || value.size() > proto::kActivityValueMax) return;
    auto it = act_.state.find(key);
    const size_t old = it == act_.state.end() ? 0 : key.size() + it->second.size();
    const size_t add = value.empty() ? 0 : key.size() + value.size();
    // same limits as ActivitySet: key count and total bytes (the u16 counter of the snapshot is protected too)
    if (it == act_.state.end() && !value.empty() && act_.state.size() >= 1024) return;
    if (act_.stateBytes - old + add > (2u << 20)) return;
    if (value.empty()) {
        if (it == act_.state.end()) return;
        act_.state.erase(it);
        act_.stateBytes -= old;
    } else {
        act_.state[key] = value;
        act_.stateBytes = act_.stateBytes - old + key.size() + value.size();
    }
    proto::Writer w;
    w.str(key);
    w.str(value);
    w.str("");   // server
    sendToParticipants(proto::Msg::ActivityStateKey, w.buf);
}

void Server::actPublishDoc(const ActDoc& d) {
    std::string j = "{\"id\":" + std::to_string(d.id) + ",\"name\":" + jsonStr(d.name) + ",\"size\":" + std::to_string(d.size) +
                    ",\"uploader\":" + jsonStr(d.uploader) + ",\"kind\":" + jsonStr(d.kind) + ",\"status\":" + jsonStr(d.status) +
                    ",\"error\":" + jsonStr(d.error) + ",\"width\":" + std::to_string(d.width) +
                    ",\"height\":" + std::to_string(d.height) + ",\"pages\":[";
    for (size_t i = 0; i < d.pages.size(); ++i) {
        auto b = actBlobs_.find(d.pages[i]);
        j += (i ? ",{\"id\":" : "{\"id\":") + std::to_string(d.pages[i]) +
             ",\"size\":" + std::to_string(b != actBlobs_.end() ? b->second.size : 0) + "}";
    }
    j += "]}";
    setServerKey("_dosya/" + std::to_string(d.id), j);
}

uint64_t Server::finalizeActivityUpload(Upload& up) {
    std::error_code ec;
    auto discard = [&] {
        std::error_code rm;
        fs::remove(up.path, rm);
        fs::remove(up.path + ".meta", rm);
    };
    if (!act_.active || !isParticipant(up.ownerL)) {   // activity ended or the person left
        discard();
        return 0;
    }
    // Activity files do not count against the file quota: limit count and total size per session
    // and the conversion queue (else disk/CPU grow without bound).
    constexpr size_t kMaxActivityDocs = 128;
    constexpr size_t kMaxConvertQueue = 8;
    if (actDocs_.size() >= kMaxActivityDocs) {
        discard();
        return 0;
    }
    uint64_t used = 0;
    for (const auto& [bid, b] : actBlobs_) used += b.size;
    for (const auto& [did, doc] : actDocs_) used += doc.size;
    if (used + up.size > kActivitySessionBytes) {
        discard();
        return 0;
    }
    if (up.caption == "slides" && convertQueue_.size() >= kMaxConvertQueue) {
        discard();
        return 0;
    }
    const uint64_t id = nextFileId_++;
    ActDoc d;
    d.id = id;
    d.dir = actFilesDir() + "/" + std::to_string(id);
    fs::create_directories(d.dir, ec);
    // extension (lower-case letters/digits only): the file name is never used, to avoid shell/path confusion
    std::string ext;
    if (const auto dot = up.fileName.rfind('.'); dot != std::string::npos)
        for (char c : up.fileName.substr(dot + 1))
            if (std::isalnum(static_cast<unsigned char>(c)) && ext.size() < 6) ext += char(std::tolower(static_cast<unsigned char>(c)));
    if (ext.empty()) ext = "bin";
    const std::string src = d.dir + "/kaynak." + ext;
    ec.clear();
    fs::rename(up.path, src, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(up.path, src, fs::copy_options::overwrite_existing, ec);
        std::error_code e2;
        fs::remove(up.path, e2);
    }
    fs::remove(up.path + ".meta", ec);
    d.name = up.fileName;
    d.size = up.size;
    d.uploaderL = up.ownerL;
    d.uploader = up.ownerName;
    if (up.caption == "slides") {
        d.kind = "slides";
        static const std::set<std::string> ok = {"pptx", "ppt", "pps", "ppsx", "pptm", "odp", "key", "pdf"};
        if (!kPresentationEnabled) {
            d.status = "hata";
            d.error = "Sunum dönüştürme bu sunucuda etkin değil";
        } else if (!ok.count(ext)) {
            d.status = "hata";
            d.error = "Bu dosya sunuma dönüştürülemez (pptx, ppt, odp ya da pdf olmalı)";
        } else {
            d.status = "donusturuluyor";
            convertQueue_.push_back({id, d.dir, src, ext});
        }
    } else {
        d.kind = "raw";
        d.status = "hazir";
        actBlobs_[id] = {src, up.fileName, up.size};
        d.pages = {id};
    }
    actDocs_[id] = d;
    logLine("  file uploaded to activity: %s (%.1f MB) - %s", d.name.c_str(), double(d.size) / 1048576.0, d.uploader.c_str());
    actPublishDoc(d);
    actStartConvert();
    return id;
}

void Server::actDeleteDoc(uint64_t id) {
    auto it = actDocs_.find(id);
    if (it == actDocs_.end()) return;
    for (uint64_t p : it->second.pages) actBlobs_.erase(p);
    actBlobs_.erase(id);
    std::error_code ec;
    fs::remove_all(it->second.dir, ec);
    actDocs_.erase(it);
    for (auto q = convertQueue_.begin(); q != convertQueue_.end();)
        q = q->docId == id ? convertQueue_.erase(q) : q + 1;
    setServerKey("_dosya/" + std::to_string(id), "");
}

void Server::actClearFiles() {
    ++actSession_;   // the result of a running conversion is discarded
    convertQueue_.clear();
    actDocs_.clear();
    actBlobs_.clear();
    std::error_code ec;
    fs::remove_all(actFilesDir(), ec);
}

#ifndef SONA_PRESENTATION
// Presentation conversion is not built (SONA_ENABLE_PRESENTATION=OFF): no worker thread, no external tools.
void Server::actStartConvert() { convertQueue_.clear(); }
int Server::convertSelfTest(const std::string&) {
    logLine("ERROR: presentation conversion is not built into this server (SONA_ENABLE_PRESENTATION=OFF)");
    return 2;
}
#endif

void Server::stopConversions() {
    stopping_ = true;
    convertCancel_ = true;   // runChild kills the process group with SIGKILL (soffice.bin grandchildren included)
    if (convertThread_.joinable()) convertThread_.join();
    if (pluginThread_.joinable()) pluginThread_.join();   // plugin verification (bounded: at most a 40 MB archive)
}

// Administration panel (same translation unit: uses the anonymous namespace helpers above)
#include "ServerAdmin.inl"
