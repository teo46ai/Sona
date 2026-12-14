#pragma once
#include "ReleaseProvider.h"

#include <QHash>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QSet>

class QNetworkReply;

namespace sona::update {

// GitHub Releases (anonymous; NO token). apiBase can be pointed to a loopback address only in a test build.
class GitHubReleaseProvider : public ReleaseProvider {
    Q_OBJECT
public:
    GitHubReleaseProvider(const QString& repository, const QString& platform, const QUrl& apiBase, QObject* parent);

    void fetch(bool beta, std::function<void(FetchResult)> done) override;
    void download(const QUrl& url, const QString& file, qint64 limit, std::function<void(qint64)> progress,
                  std::function<void(QString)> done) override;
    void cancel() override;

private:
    struct Response {
        QString error;
        int retryAfterSec = 0;
        QByteArray body;
    };
    struct Cached {
        QByteArray etag, body;
    };
    bool allowed(const QUrl& url) const;
    QNetworkReply* start(const QUrl& url, bool api);
    void get(const QUrl& url, qint64 limit, bool api, std::function<void(Response)> done);
    void nextCandidate(std::shared_ptr<struct FetchJob> job);

    QNetworkAccessManager nam_;
    QString repo_, platform_;
    QUrl apiBase_;
    bool loopback_ = false;
    QSet<QNetworkReply*> active_;
    QHash<QString, Cached> cache_;   // ETag → 304 kota harcamaz
};

}  // namespace sona::update
