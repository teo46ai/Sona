#include "SafeFetcher.h"

#include "AddressPolicy.h"
#include "UrlPolicy.h"

#include <QDebug>
#include <QHostInfo>
#include <QNetworkProxy>
#include <QPointer>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslSocket>
#include <QTimer>

namespace linkpreview {

namespace {
constexpr int kMaxRedirects = 3;
constexpr int kMaxHeaderBytes = 16 * 1024;
}  // namespace

class FetchJob : public QObject {
public:
    FetchJob(SafeFetcher* owner, QUrl url, FetchOptions opt, SafeFetcher::Done done)
        : QObject(owner), owner_(owner), url_(std::move(url)), opt_(std::move(opt)), done_(std::move(done)) {
        if (owner_) ++owner_->active_;
        timer_.setSingleShot(true);
        QObject::connect(&timer_, &QTimer::timeout, this, [this] { fail("zaman aşımı"); });
        timer_.start(opt_.timeoutMs);
    }
    ~FetchJob() override { if (owner_) --owner_->active_; }
    void start() { begin(url_); }

private:
    enum class St { Resolving, Connecting, Headers, Body, Done };

    void begin(const QUrl& u) {
        resetConn();
        // Test/measurement: with TELSIZ_LINKPREVIEW_OFFLINE set NO network request is made (cache only); it only restricts.
        static const bool offline = qEnvironmentVariableIsSet("TELSIZ_LINKPREVIEW_OFFLINE");
        if (offline) { qInfo().noquote() << "linkpreview-offline" << u.host(); return fail("çevrimdışı (TELSIZ_LINKPREVIEW_OFFLINE)"); }
        const UrlCheck c = checkUrl(u.toString(QUrl::FullyEncoded));
        if (!c.ok) return fail("url ilkesi: " + c.reason);
        cur_ = c.url;
        st_ = St::Resolving;
        QHostAddress testAddr;
        quint16 testPort = 443;
#ifdef TELSIZ_LINKPREVIEW_TEST
        if (SafeFetcher::testResolve && SafeFetcher::testResolve(c.host, testAddr, testPort)) { connectTo(c.host, testAddr, testPort); return; }
#endif
        QPointer<FetchJob> self(this);
        QHostInfo::lookupHost(c.host, this, [self, host = c.host](const QHostInfo& info) {
            if (!self || self->st_ != St::Resolving) return;
            if (info.error() != QHostInfo::NoError) return self->fail("DNS");
            if (!allPublic(info.addresses())) return self->fail("özel/yerel adres (SSRF engeli)");   // one private → ALL are refused
            // IPv4 first (on networks with a broken IPv6 path it would time out)
            QHostAddress pick = info.addresses().first();
            for (const auto& a : info.addresses())
                if (a.protocol() == QAbstractSocket::IPv4Protocol) { pick = a; break; }
            self->connectTo(host, pick, 443);
        });
    }

    void connectTo(const QString& host, const QHostAddress& addr, quint16 port) {
        st_ = St::Connecting;
        sock_ = new QSslSocket(this);
        sock_->setProxy(QNetworkProxy::NoProxy);   // a system proxy must not redirect the preview request
        QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
        cfg.setProtocol(QSsl::TlsV1_2OrLater);
        cfg.setPeerVerifyMode(QSslSocket::VerifyPeer);
#ifdef TELSIZ_LINKPREVIEW_TEST
        if (!SafeFetcher::testCa.isEmpty()) cfg.setCaCertificates(SafeFetcher::testCa);
#endif
        sock_->setSslConfiguration(cfg);
        QObject::connect(sock_, &QSslSocket::encrypted, this, [this] { sendRequest(); });
        QObject::connect(sock_, &QSslSocket::sslErrors, this, [this](const QList<QSslError>& e) {
#ifdef TELSIZ_LINKPREVIEW_TEST
            // Tests ONLY: Schannel may not accept a private root → pass only if the errors are "untrusted/self-signed" AND the certificate is exactly
            // the test certificate. Name mismatch, validity etc. are still refused.
            if (!SafeFetcher::testCa.isEmpty()) {
                bool onlyTrust = true;
                for (const auto& er : e)
                    onlyTrust = onlyTrust && (er.error() == QSslError::SelfSignedCertificate || er.error() == QSslError::HostNameMismatch ? er.error() == QSslError::SelfSignedCertificate
                                                                                                                                       : false);
                if (onlyTrust && !e.isEmpty() && e.first().certificate() == SafeFetcher::testCa.first()) { sock_->ignoreSslErrors(e); return; }
            }
#endif
            fail("TLS doğrulama: " + (e.isEmpty() ? QString() : e.first().errorString()));   // not ignored
        });
        QObject::connect(sock_, &QAbstractSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
            if (st_ == St::Body && !chunked_ && contentLength_ < 0) return finish();          // body ended by close
            if (st_ != St::Done) fail("bağlantı: " + sock_->errorString());
        });
        QObject::connect(sock_, &QSslSocket::readyRead, this, [this] { onData(); });
        QObject::connect(sock_, &QAbstractSocket::disconnected, this, [this] {
            if (st_ == St::Body && !chunked_ && contentLength_ < 0) finish();
            else if (st_ != St::Done) fail("bağlantı kapandı");
        });
        // Connect to the VERIFIED IP; certificate/SNI against the original host name
        sock_->connectToHostEncrypted(addr.toString(), port, host);
    }

    void sendRequest() {
        st_ = St::Headers;
        QByteArray req = "GET " + (cur_.path(QUrl::FullyEncoded).isEmpty() ? QByteArray("/") : cur_.path(QUrl::FullyEncoded).toLatin1());
        if (cur_.hasQuery()) req += "?" + cur_.query(QUrl::FullyEncoded).toLatin1();
        req += " HTTP/1.1\r\nHost: " + cur_.host().toLatin1() +
               "\r\nUser-Agent: Mozilla/5.0 (compatible; SonaLinkPreview/1.0)\r\nAccept: " + opt_.accept +
               "\r\nAccept-Language: tr,en;q=0.8\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n";
        sock_->write(req);
    }

    void onData() {
        if (st_ == St::Done) return;
        raw_ += sock_->readAll();
        if (st_ == St::Headers) {
            const int end = raw_.indexOf("\r\n\r\n");
            if (end < 0) { if (raw_.size() > kMaxHeaderBytes) fail("başlık çok büyük"); return; }
            if (end > kMaxHeaderBytes) { fail("başlık çok büyük"); return; }
            if (!parseHeaders(raw_.left(end))) return;
            raw_.remove(0, end + 4);
            if (st_ == St::Done) return;           // redirect started
            st_ = St::Body;
        }
        if (st_ == St::Body) consumeBody();
    }

    bool parseHeaders(const QByteArray& block) {
        const QList<QByteArray> lines = block.split('\n');
        if (lines.isEmpty()) { fail("durum satırı yok"); return false; }
        const QList<QByteArray> sl = lines[0].trimmed().split(' ');
        if (sl.size() < 2 || !sl[0].startsWith("HTTP/1.")) { fail("durum satırı"); return false; }
        status_ = sl[1].toInt();
        hdr_.clear();
        for (int i = 1; i < lines.size() && i < 100; ++i) {
            const int c = lines[i].indexOf(':');
            if (c <= 0) continue;
            hdr_.insert(QString::fromLatin1(lines[i].left(c).trimmed().toLower()), QString::fromLatin1(lines[i].mid(c + 1).trimmed()));
        }
        if (status_ >= 300 && status_ < 400 && status_ != 304) {
            const QString loc = hdr_.value("location");
            if (loc.isEmpty()) { fail("yönlendirme hedefi yok"); return false; }
            if (++redirects_ > kMaxRedirects) { fail("çok fazla yönlendirme"); return false; }
            const QUrl next = cur_.resolved(QUrl(loc, QUrl::StrictMode));
            st_ = St::Done;                 // this connection is done
            QPointer<FetchJob> self(this);
            QTimer::singleShot(0, this, [self, next] { if (self) self->begin(next); });   // every step is verified from the start (policy + DNS)
            return true;
        }
        if (status_ != 200) { fail("HTTP " + QString::number(status_)); return false; }
        if (!hdr_.value("content-encoding").isEmpty() && hdr_.value("content-encoding").toLower() != "identity") { fail("sıkıştırılmış yanıt"); return false; }
        ctype_ = hdr_.value("content-type").toLower();
        if (!opt_.allowedTypes.isEmpty()) {
            bool okType = false;
            for (const QString& t : opt_.allowedTypes) okType = okType || ctype_.startsWith(t);
            if (!okType) { fail("içerik türü: " + ctype_.left(40)); return false; }
        }
        chunked_ = hdr_.value("transfer-encoding").toLower().contains("chunked");
        contentLength_ = hdr_.contains("content-length") ? hdr_.value("content-length").toLongLong() : -1;
        if (contentLength_ > (64LL << 20)) { fail("içerik çok büyük"); return false; }   // absurdly sized responses refused at once; reasonably large ones are cut at maxBytes
        return true;
    }

    void consumeBody() {
        if (chunked_) {
            for (;;) {
                if (chunkRemain_ < 0) {   // size line
                    const int e = raw_.indexOf("\r\n");
                    if (e < 0) { if (raw_.size() > 64) fail("parça boyutu"); return; }
                    bool ok = false;
                    const qint64 n = raw_.left(e).split(';')[0].trimmed().toLongLong(&ok, 16);
                    if (!ok || n < 0) return fail("parça boyutu");
                    raw_.remove(0, e + 2);
                    if (n == 0) return finish();
                    chunkRemain_ = n;
                }
                if (chunkRemain_ > 0) {
                    const qint64 take = qMin<qint64>(chunkRemain_, raw_.size());
                    if (take == 0) return;
                    if (!append(raw_.left(take))) return;
                    raw_.remove(0, int(take));
                    chunkRemain_ -= take;
                    if (chunkRemain_ > 0) return;
                }
                if (chunkRemain_ == 0) {   // veri sonu CRLF
                    if (raw_.size() < 2) return;
                    raw_.remove(0, 2);
                    chunkRemain_ = -1;
                }
            }
        }
        if (!raw_.isEmpty()) { if (!append(raw_)) return; raw_.clear(); }
        if (contentLength_ >= 0 && body_.size() >= contentLength_) finish();
    }

    bool append(const QByteArray& d) {
        const qint64 room = opt_.maxBytes - body_.size();
        if (d.size() >= room) {
            body_ += d.left(int(room));
            truncated_ = true;
            finish();
            return false;
        }
        body_ += d;
        return true;
    }

    void resetConn() {
        if (sock_) { sock_->disconnect(this); sock_->abort(); sock_->deleteLater(); sock_ = nullptr; }
        raw_.clear(); body_.clear(); chunked_ = false; contentLength_ = -1; chunkRemain_ = -1; truncated_ = false;
    }

    void finish() {
        if (st_ == St::Done && !sock_) return;
        st_ = St::Done;
        FetchResult r;
        r.ok = true; r.status = status_; r.contentType = ctype_; r.body = body_; r.truncated = truncated_; r.finalUrl = cur_;
        const QString cc = hdr_.value("cache-control").toLower();
        r.noStore = cc.contains("no-store") || cc.contains("private");
        complete(r);
    }
    void fail(const QString& why) {
        if (finished_) return;
        FetchResult r;
        r.error = why; r.status = status_; r.finalUrl = cur_;
        st_ = St::Done;
        complete(r);
    }
    void complete(const FetchResult& r) {
        if (finished_) return;
        finished_ = true;
        timer_.stop();
        if (sock_) { sock_->disconnect(this); sock_->abort(); }
        auto cb = std::move(done_);
        if (cb) cb(r);
        deleteLater();
    }

    QPointer<SafeFetcher> owner_;
    QUrl url_, cur_;
    FetchOptions opt_;
    SafeFetcher::Done done_;
    QSslSocket* sock_ = nullptr;
    QTimer timer_;
    St st_ = St::Resolving;
    QByteArray raw_, body_;
    QHash<QString, QString> hdr_;
    QString ctype_;
    int status_ = 0, redirects_ = 0;
    bool chunked_ = false, truncated_ = false, finished_ = false;
    qint64 contentLength_ = -1, chunkRemain_ = -1;
};

void SafeFetcher::fetch(const QUrl& url, const FetchOptions& opt, Done done) {
    auto* job = new FetchJob(this, url, opt, std::move(done));
    job->start();
}

}  // namespace linkpreview
