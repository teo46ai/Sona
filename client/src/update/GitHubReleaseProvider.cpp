#include "GitHubReleaseProvider.h"

#include "SonaVersion.h"
#include "update/Manifest.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>

#include <algorithm>
#include <deque>
#include <memory>

namespace sona::update {

namespace {
constexpr qint64 kMaxApiBytes = 1024 * 1024;
constexpr int kTransferTimeoutMs = 30000;   // cancel if no data arrives for this long
}

struct FetchJob {
    struct Release {
        QHash<QString, QUrl> assets;
        QUrl page;
    };
    std::deque<Release> pending;
    FetchResult result;
    std::function<void(FetchResult)> done;
};

GitHubReleaseProvider::GitHubReleaseProvider(const QString& repository, const QString& platform, const QUrl& apiBase,
                                             QObject* parent)
    : ReleaseProvider(parent), repo_(repository), platform_(platform), apiBase_(apiBase) {
#ifdef TELSIZ_UPDATE_TEST_KEYS
    loopback_ = apiBase_.host() == QLatin1String("127.0.0.1");
#endif
}

bool GitHubReleaseProvider::allowed(const QUrl& url) const {
    if (!url.isValid() || !url.userInfo().isEmpty()) return false;
    if (loopback_) return url.host() == QLatin1String("127.0.0.1") && url.port() == apiBase_.port();
    if (url.scheme() != QLatin1String("https") || (url.port() != -1 && url.port() != 443)) return false;
    const QString h = url.host();
    return h == QLatin1String("api.github.com") || h == QLatin1String("github.com") ||
           h == QLatin1String("objects.githubusercontent.com") ||
           h == QLatin1String("release-assets.githubusercontent.com");
}

QNetworkReply* GitHubReleaseProvider::start(const QUrl& url, bool api) {
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Sona-Updater/" SONA_VERSION_STRING));
    req.setRawHeader("Accept-Language", "en");   // the Qt default would send the user's locale
    req.setRawHeader("Accept", api ? "application/vnd.github+json" : "application/octet-stream");
    if (api) {
        req.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
        const auto it = cache_.constFind(url.toString());
        if (it != cache_.constEnd()) req.setRawHeader("If-None-Match", it->etag);
    }
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setMaximumRedirectsAllowed(5);
    int timeout = kTransferTimeoutMs;
#ifdef TELSIZ_UPDATE_TEST_KEYS
    if (const int t = qEnvironmentVariableIntValue("SONA_UPDATE_TEST_TIMEOUT")) timeout = t * 1000;
#endif
    req.setTransferTimeout(timeout);
    QNetworkReply* reply = nam_.get(req);
    active_.insert(reply);
    connect(reply, &QNetworkReply::redirected, reply, [this, reply](const QUrl& to) {
        if (allowed(reply->url().resolved(to))) emit reply->redirectAllowed();
        else {
            reply->setProperty("badRedirect", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        active_.remove(reply);
        reply->deleteLater();
    });
    return reply;
}

static QString replyError(QNetworkReply* r, int& retryAfter) {
    if (r->property("badRedirect").toBool()) return QStringLiteral("redirect");
    if (r->property("tooLarge").toBool()) return QStringLiteral("too-large");
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 403 || status == 429) {
        const int after = r->rawHeader("Retry-After").toInt();
        const qint64 reset = r->rawHeader("x-ratelimit-reset").toLongLong();
        if (after > 0) retryAfter = after;
        else if (r->rawHeader("x-ratelimit-remaining") == "0" && reset > 0)
            retryAfter = int(std::clamp<qint64>(reset - QDateTime::currentSecsSinceEpoch(), 60, 86400));
        return QStringLiteral("rate-limit");
    }
    if (status >= 400) return QStringLiteral("http-%1").arg(status);
    if (r->error() == QNetworkReply::OperationCanceledError || r->error() == QNetworkReply::TimeoutError)
        return QStringLiteral("timeout");
    if (r->error() != QNetworkReply::NoError) return QStringLiteral("network");
    return {};
}

void GitHubReleaseProvider::get(const QUrl& url, qint64 limit, bool api, std::function<void(Response)> done) {
    if (!allowed(url)) {
        done({QStringLiteral("redirect"), 0, {}});
        return;
    }
    QNetworkReply* reply = start(url, api);
    auto body = std::make_shared<QByteArray>();
    connect(reply, &QNetworkReply::readyRead, this, [reply, body, limit] {
        body->append(reply->read(limit + 1 - body->size()));
        if (body->size() > limit) {
            reply->setProperty("tooLarge", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, body, url, api, limit, done] {
        if (reply->property("cancelled").toBool()) return;
        Response res;
        res.error = replyError(reply, res.retryAfterSec);
        if (res.error.isEmpty()) {
            body->append(reply->read(limit + 1 - body->size()));
            if (body->size() > limit) res.error = QStringLiteral("too-large");
            else if (api && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 304) {
                res.body = cache_.value(url.toString()).body;
            } else {
                res.body = *body;
                const QByteArray etag = reply->rawHeader("ETag");
                if (api && !etag.isEmpty()) cache_.insert(url.toString(), {etag, *body});
            }
        }
        done(res);
    });
}

void GitHubReleaseProvider::fetch(bool beta, std::function<void(FetchResult)> done) {
    QUrl url = apiBase_;
    url.setPath(apiBase_.path() + QStringLiteral("/repos/") + repo_ +
                (beta ? QStringLiteral("/releases") : QStringLiteral("/releases/latest")));
    if (beta) url.setQuery(QStringLiteral("per_page=10"));
    get(url, kMaxApiBytes, true, [this, beta, done](const Response& res) {
        auto job = std::make_shared<FetchJob>();
        job->done = done;
        // with no release yet /releases/latest returns 404: not an error, no update
        if (res.error == QLatin1String("http-404") && !beta) {
            job->result.ok = true;
            done(job->result);
            return;
        }
        if (!res.error.isEmpty()) {
            job->result.error = res.error;
            job->result.retryAfterSec = res.retryAfterSec;
            done(job->result);
            return;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(res.body);
        const QJsonArray releases = beta ? doc.array() : QJsonArray{doc.object()};
        if (doc.isNull() || (beta ? !doc.isArray() : !doc.isObject())) {
            job->result.error = QStringLiteral("format");
            done(job->result);
            return;
        }
        const QString name = QStringLiteral("sona-update-%1-x64.json").arg(platform_);
        for (const QJsonValue& v : releases) {
            const QJsonObject r = v.toObject();
            if (r.value("draft").toBool()) continue;
            FetchJob::Release rel;
            rel.page = QUrl(r.value("html_url").toString());
            for (const QJsonValue& a : r.value("assets").toArray()) {
                const QJsonObject o = a.toObject();
                const QUrl u(o.value("browser_download_url").toString());
                if (allowed(u)) rel.assets.insert(o.value("name").toString(), u);
            }
            if (rel.assets.contains(name) && rel.assets.contains(name + ".sig")) job->pending.push_back(rel);
            if (job->pending.size() >= 5) break;
        }
        job->result.ok = true;
        nextCandidate(job);
    });
}

void GitHubReleaseProvider::nextCandidate(std::shared_ptr<FetchJob> job) {
    if (job->pending.empty()) {
        job->done(job->result);
        return;
    }
    const FetchJob::Release rel = job->pending.front();
    job->pending.pop_front();
    const QString name = QStringLiteral("sona-update-%1-x64.json").arg(platform_);
    auto failed = [job](const Response& r) {
        job->result.ok = false;
        job->result.error = r.error;
        job->result.retryAfterSec = r.retryAfterSec;
        job->done(job->result);
    };
    get(rel.assets.value(name), kMaxManifestBytes, false, [this, job, rel, name, failed](const Response& m) {
        if (!m.error.isEmpty()) return failed(m);
        get(rel.assets.value(name + ".sig"), kMaxSignatureBytes, false,
            [this, job, rel, manifest = m.body, failed](const Response& s) {
                if (!s.error.isEmpty()) return failed(s);
                Candidate c;
                c.manifest = manifest;
                c.signature = s.body;
                c.pageUrl = rel.page;
                c.assetUrl = [assets = rel.assets](const QString& n) { return assets.value(n); };
                job->result.candidates.push_back(std::move(c));
                nextCandidate(job);
            });
    });
}

void GitHubReleaseProvider::download(const QUrl& url, const QString& path, qint64 limit,
                                     std::function<void(qint64)> progress, std::function<void(QString)> done) {
    if (!allowed(url)) {
        done(QStringLiteral("redirect"));
        return;
    }
    auto file = std::make_shared<QFile>(path);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        done(QStringLiteral("io"));
        return;
    }
    QNetworkReply* reply = start(url, false);
    reply->setReadBufferSize(1 << 20);
    auto got = std::make_shared<qint64>(0);
    auto drain = [reply, file, got, limit, progress] {
        while (reply->bytesAvailable() > 0) {
            const QByteArray chunk = reply->read(1 << 16);
            if (chunk.isEmpty()) break;
            *got += chunk.size();
            if (*got > limit || file->write(chunk) != chunk.size()) {
                reply->setProperty(*got > limit ? "tooLarge" : "ioError", true);
                reply->abort();
                return;
            }
        }
        progress(*got);
    };
    connect(reply, &QNetworkReply::readyRead, this, drain);
    connect(reply, &QNetworkReply::finished, this, [reply, file, got, drain, done] {
        if (reply->property("cancelled").toBool()) {
            file->close();
            file->remove();
            return;
        }
        int retry = 0;
        QString error = replyError(reply, retry);
        if (error.isEmpty()) drain();
        if (reply->property("ioError").toBool() || !file->flush()) error = QStringLiteral("io");
        file->close();
        if (!error.isEmpty()) file->remove();
        done(error);
    });
}

void GitHubReleaseProvider::cancel() {
    const auto replies = active_;
    for (QNetworkReply* r : replies) {
        r->setProperty("cancelled", true);
        r->abort();
    }
}

}  // namespace sona::update
