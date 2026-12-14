#pragma once
// Update source. Nothing the provider returns is trusted: the decision comes from the signed manifest.

#include <QByteArray>
#include <QObject>
#include <QUrl>

#include <functional>
#include <vector>

namespace sona::update {

struct Candidate {
    QByteArray manifest, signature;
    QUrl packageBase;        // paket adresi: packageUrl(manifest.package.name)
    QUrl pageUrl;            // release page (display/manual download only)
    std::function<QUrl(const QString&)> assetUrl;
};

struct FetchResult {
    bool ok = false;
    QString error;           // short technical code: network, timeout, rate-limit, http-xxx, too-large, redirect, format
    int retryAfterSec = 0;
    std::vector<Candidate> candidates;
};

class ReleaseProvider : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    virtual void fetch(bool beta, std::function<void(FetchResult)> done) = 0;
    // streams url into file; error if the limit is exceeded. progress: bytes received.
    virtual void download(const QUrl& url, const QString& file, qint64 limit, std::function<void(qint64)> progress,
                          std::function<void(QString)> done) = 0;
    virtual void cancel() = 0;
};

}  // namespace sona::update
