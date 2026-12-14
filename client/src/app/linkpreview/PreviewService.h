#pragma once
// Link preview service: card data for links in chat messages.
// ZERO work when idle: no timer/thread. A request starts ONLY when the chat view reports visible lines (`request`);
// `preview()` is read only (starts no network request) → cached/invisible lines produce no request.
// Queue: prioritized (visible > prefetch > background refresh), bounded (kMaxQueued), one job per URL (dedup);
// at most 3 metadata + 2 thumbnail requests at once, ≤2 per host; host backoff after 429/403.
// Cache: L1 memory (metadata ≈4 MB budget, by approximate bytes), L2 disk (CacheLocation/linkpreviews: meta/*.json + *.jpg,
// 128 MB total, atomic QSaveFile). Only `persist` requests are written to disk (DM links and no-store responses are not).
// HTML/JSON parsing, disk read/write and image decoding on the thread pool; the main thread is not blocked.
// moc leaks `namespace` declarations from #included headers and makes the class name linkpreview::linkpreview → hide from moc
#ifndef Q_MOC_RUN
#include "Adapters.h"
#include "SafeFetcher.h"
#endif

#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QVariantMap>
#include <QVector>

class Settings;

namespace linkpreview {

class PreviewService : public QObject {
    Q_OBJECT
    Q_PROPERTY(int revision READ revision NOTIFY updated)
    Q_PROPERTY(double diskUsage READ diskUsage NOTIFY diskUsageChanged)
public:
    enum Priority { Visible = 0, Prefetch = 1, Background = 2 };
    explicit PreviewService(Settings* settings, QObject* parent = nullptr);
    ~PreviewService() override;

    int revision() const { return revision_; }
    double diskUsage() const { return double(diskBytes_); }
    // First ≤3 links of the text that satisfy the policy (code blocks and `inline code` excluded); empty if the setting is off
    Q_INVOKABLE QStringList extract(const QString& text) const;
    // Same filtering from the chat model's `html` role (ChatFormat makes links <a href>; code blocks have none)
    Q_INVOKABLE QStringList extractHtml(const QString& html) const;
    // Card data (read only, no network): {state: none|idle|loading|ready|fallback, ..., image, imageW, imageH, imagePending}
    Q_INVOKABLE QVariantMap preview(const QString& url) const;
    // Chat view: these URLs are visible (priority 0) / will be visible soon (1). persist=false: no disk read/write (DM).
    Q_INVOKABLE void request(const QStringList& urls, int priority, bool persist);
    // Room/DM changed: queued (not started) work of the previous context is dropped; running work fills the cache
    Q_INVOKABLE void setContext(const QString& key);
    Q_INVOKABLE void hide(const QString& url);
    Q_INVOKABLE bool isHidden(const QString& url) const { return hidden_.contains(url); }
    // Settings: clear the cache (memory + disk), remeasure disk use (in the background)
    Q_INVOKABLE void clearCache();
    Q_INVOKABLE void refreshDiskUsage();

    // test/diagnostics
    struct Stats { int metaRequests = 0, imageRequests = 0, diskHits = 0, memHits = 0, dropped = 0, deduped = 0; };
    const Stats& stats() const { return stats_; }
    int activeRequests() const { return activeMeta_ + activeImg_; }
    int queued() const { return int(metaQ_.size() + imgQ_.size()) + probing_; }
    int cacheSize() const { return int(mem_.size()); }
    qint64 memBytes() const { return memBytes_; }
    SafeFetcher* fetcher() { return &fetcher_; }
    void setCacheDirForTest(const QString& dir);
    QString cacheDir() const;
    // For the image provider (image://linkpreview/<id>): id → disk file (40 hex digits only; no escaping the directory)
    static QString imageFileFor(const QString& dir, const QString& id);
    // Called from the image provider thread (thread safe): L1 decoded image store, else from disk (≤640 px)
    static QImage imageFor(const QString& id);

signals:
    void updated();
    void diskUsageChanged();
    void cacheCleared();

private:
    struct Entry {
        enum class St { Idle, Loading, Ready, Fallback, Failed } st = St::Idle;
        Preview p;
        QString imageId;        // id of the thumbnail on disk (sha1 hex); empty = none
        int imageW = 0, imageH = 0;
        bool imagePending = false, imageFailed = false, stale = false;
        bool persist = false;
        qint64 atMs = 0, ttlMs = 0;
        quint64 seq = 0, gen = 0;
        int pri = Background;
        qint64 bytes = 0;
    };
    struct Job { QString url; int pri; quint64 gen; quint64 order; };

    QStringList filterUrls(const QStringList& raw) const;
    bool enabled() const;
    bool genericEnabled() const;
    void enqueueMeta(const QString& url, int pri);
    void enqueueImage(const QString& url, int pri);
    void pump();
    void startMeta(const QString& url);
    void startImage(const QString& url);
    void probeDisk(const QString& url, int pri);
    void applyParsed(const QString& url, const Plan& plan, bool parsed, const Preview& p, int status, bool noStore);
    void writeMeta(const QString& url, const Entry& e);
    void touch(Entry& e) { e.seq = ++seq_; }
    void account(Entry& e);
    void trim();
    QString metaPath(const QString& url) const;
    QString imageIdFor(const QString& imageUrl) const;
    void sweepDisk();
    void bump();
    qint64 ttlFor(const Plan& plan, Entry::St st) const;
    bool hostBlocked(const QString& host) const;

    Settings* settings_;
    SafeFetcher fetcher_;
    QHash<QString, Entry> mem_;
    QVector<Job> metaQ_, imgQ_;
    QHash<QString, int> perHost_;
    QHash<QString, qint64> hostBlockedUntil_;
    QSet<QString> hidden_;
    int activeMeta_ = 0, activeImg_ = 0, revision_ = 0, probing_ = 0;
    quint64 seq_ = 0, gen_ = 1, order_ = 0;
    qint64 memBytes_ = 0, diskBytes_ = 0;
    QString cacheDir_, ctx_;
    bool swept_ = false, bumpQueued_ = false;
    Stats stats_;
    QThreadPool pool_;      // last member: destroyed first, waits for running jobs (jobs move results to the main thread with QPointer)
};

}  // namespace linkpreview
