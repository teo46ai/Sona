#pragma once
// Link preview: safe HTTPS client. Event based, on the main thread; no new thread.
// Defences: scheme/host policy (UrlPolicy), ALL resolved addresses must be global (AddressPolicy), the connection is made to the VERIFIED IP
// but with SNI + certificate verification against the original host name (closes DNS rebinding), certificate errors are NEVER ignored,
// ≤3 redirects (each verified from the start, never down from https), body/header/time limits, no compression (no bombs), no cookies/identity.
#include <QByteArray>
#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

#ifdef TELSIZ_LINKPREVIEW_TEST
#include <QSslCertificate>
#include <QList>
#endif

namespace linkpreview {

struct FetchOptions {
    qint64 maxBytes = 512 * 1024;    // HTML/JSON; 2 MB for images
    int timeoutMs = 6000;            // total (resolve + TLS + redirects + body)
    QByteArray accept = "text/html,application/json;q=0.9,*/*;q=0.5";
    QStringList allowedTypes;        // empty = all; e.g. {"text/html","application/json"} / {"image/"}; matched by prefix
};

struct FetchResult {
    bool ok = false;                 // only HTTP 200 + within the limits
    int status = 0;
    QString error;                   // short reason (log/test; not shown to the user)
    QString contentType;             // lowercase, including charset
    QByteArray body;
    bool truncated = false;          // maxBytes reached (may be enough for the HTML head)
    QUrl finalUrl;
    bool noStore = false;            // Cache-Control: no-store / private → not written to the persistent cache
};

class SafeFetcher : public QObject {
    Q_OBJECT
public:
    using Done = std::function<void(const FetchResult&)>;
    explicit SafeFetcher(QObject* parent = nullptr) : QObject(parent) {}
    void fetch(const QUrl& url, const FetchOptions& opt, Done done);
    int active() const { return active_; }

#ifdef TELSIZ_LINKPREVIEW_TEST
    // Test build ONLY: local fake HTTPS server (this code does not go into the production binary)
    static inline std::function<bool(const QString& host, QHostAddress& addr, quint16& port)> testResolve;
    static inline QList<QSslCertificate> testCa;
#endif

private:
    friend class FetchJob;
    int active_ = 0;
};

}  // namespace linkpreview
