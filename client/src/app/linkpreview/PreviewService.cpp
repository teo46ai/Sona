#include "PreviewService.h"

#include "../Settings.h"
#include "UrlPolicy.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>

#include <algorithm>
#include <atomic>

namespace linkpreview {

namespace {
constexpr int kMaxMeta = 3;               // concurrent metadata requests
constexpr int kMaxImg = 2;                // concurrent thumbnail requests
constexpr int kPerHost = 2;
constexpr int kMaxQueued = 48;            // limit of pending work (metadata + image separately)
constexpr qint64 kMemBudget = 4LL << 20;  // L1 metadata ≈4 MB (approximate bytes)
constexpr qint64 kImgBudget = 24LL << 20; // L1 decoded thumbnails 24 MB
constexpr qint64 kDiskBudget = 128LL << 20;
constexpr qint64 kHour = 3600LL * 1000;
constexpr qint64 kOkTtlMs = 24 * kHour;          // general successful metadata
constexpr qint64 kDynTtlMs = 1 * kHour;          // volatile information such as price/listing
constexpr qint64 kFailTtlMs = 15LL * 60 * 1000;  // failed / fallback card
constexpr qint64 kStaleMaxMs = 7 * 24 * kHour;   // an expired record is "stale but shown" up to this age (refreshed in the background)
constexpr qint64 kThumbTtlMs = 7 * 24 * kHour;
constexpr int kMaxLinksPerMessage = 3;
constexpr int kImgMaxDim = 4096;          // largest side of the source image (bomb protection)
constexpr int kImgOutW = 640;             // largest stored width

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
std::atomic<quint64> g_cacheGen{1};       // increases when the cache is cleared: old writes in the pool are discarded

bool validId(const QString& id, bool allowMem) {
    QString h = id;
    if (allowMem && h.startsWith('m')) h = h.mid(1);
    if (h.size() != 40) return false;
    for (QChar c : h) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// L1 decoded thumbnail store: shared by the QML image provider (separate thread) and the service; byte budgeted LRU.
// ids with "m" prefix are memory only (DM): if dropped they do not come back from disk.
struct ImageStore {
    QMutex m;
    struct Slot { QImage img; quint64 seq = 0; };
    QHash<QString, Slot> imgs;
    qint64 bytes = 0;
    quint64 seq = 0;
    QString dir;
    void put(const QString& id, const QImage& img) {
        QMutexLocker l(&m);
        auto it = imgs.find(id);
        if (it != imgs.end()) bytes -= it->img.sizeInBytes();
        imgs[id] = Slot{img, ++seq};
        bytes += img.sizeInBytes();
        while (bytes > kImgBudget && imgs.size() > 1) {
            auto victim = imgs.end();
            for (auto i = imgs.begin(); i != imgs.end(); ++i) if (i.key() != id && (victim == imgs.end() || i->seq < victim->seq)) victim = i;
            if (victim == imgs.end()) break;
            bytes -= victim->img.sizeInBytes();
            imgs.erase(victim);
        }
    }
    QImage get(const QString& id) {
        QMutexLocker l(&m);
        auto it = imgs.find(id);
        if (it == imgs.end()) return {};
        it->seq = ++seq;
        return it->img;
    }
    void clear() { QMutexLocker l(&m); imgs.clear(); bytes = 0; }
    QString dirPath() { QMutexLocker l(&m); return dir; }
    void setDir(const QString& d) { QMutexLocker l(&m); dir = d; }
};
ImageStore& store() { static ImageStore s; return s; }

// On a pool thread: safe decoding (format/size/memory limit), ≤640 px width.
QImage decodeSafe(const QByteArray& data) {
    QBuffer buf;
    buf.setData(data);
    buf.open(QIODevice::ReadOnly);
    QImageReader rd(&buf);
    rd.setDecideFormatFromContent(true);
    rd.setAllocationLimit(96);   // MB: the decoder does not allocate above this
    const QByteArray fmt = rd.format().toLower();
    if (fmt != "png" && fmt != "jpeg" && fmt != "jpg" && fmt != "webp" && fmt != "gif") return {};   // no svg/bmp/tiff/ico
    const QSize sz = rd.size();
    if (!sz.isValid() || sz.width() < 16 || sz.height() < 16 || sz.width() > kImgMaxDim || sz.height() > kImgMaxDim) return {};
    rd.setAutoTransform(true);
    if (sz.width() > kImgOutW) rd.setScaledSize(QSize(kImgOutW, qMax(1, int(qint64(sz.height()) * kImgOutW / sz.width()))));
    QImage img = rd.read();
    if (img.isNull()) return {};
    if (img.width() > kImgOutW) img = img.scaledToWidth(kImgOutW, Qt::SmoothTransformation);
    if (img.hasAlphaChannel()) {   // saydam arka plan beyaz (JPEG'e uygun)
        QImage bg(img.size(), QImage::Format_RGB32);
        bg.fill(Qt::white);
        QPainter p(&bg);
        p.drawImage(0, 0, img);
        p.end();
        img = bg;
    }
    return img.convertToFormat(QImage::Format_RGB32);
}

bool saveJpeg(const QImage& img, const QString& out) {
    QDir().mkpath(QFileInfo(out).absolutePath());
    QSaveFile f(out);
    if (!f.open(QIODevice::WriteOnly)) return false;
    if (!img.save(&f, "JPEG", 82)) return false;
    return f.commit();
}

// Move the result to the main thread (through the application object; QPointer empties if the service was deleted)
template <class F> void toMain(F&& f) {
    if (QCoreApplication* a = QCoreApplication::instance()) QMetaObject::invokeMethod(a, std::forward<F>(f), Qt::QueuedConnection);
}
}  // namespace

PreviewService::PreviewService(Settings* settings, QObject* parent) : QObject(parent), settings_(settings), fetcher_(this) {
    pool_.setMaxThreadCount(2);
    store().setDir(cacheDir());
}

PreviewService::~PreviewService() { pool_.clear(); pool_.waitForDone(3000); }

void PreviewService::setCacheDirForTest(const QString& dir) { cacheDir_ = dir; store().setDir(cacheDir()); }

bool PreviewService::enabled() const { return settings_ && settings_->value("ui/linkPreviews").toBool(); }
bool PreviewService::genericEnabled() const { return settings_ && settings_->value("ui/linkPreviewsGeneric").toBool(); }

QStringList PreviewService::filterUrls(const QStringList& raw) const {
    QStringList out;
    const bool gen = genericEnabled();
    for (QString u : raw) {
        if (out.size() >= kMaxLinksPerMessage) break;
        while (!u.isEmpty() && QString(".,;:!?)]}>").contains(u.back())) u.chop(1);   // sentence ending punctuation
        const UrlCheck c = checkUrl(u);
        if (!c.ok || !planFor(u, gen).ok) continue;
        const QString norm = c.url.toString(QUrl::FullyEncoded);
        if (!out.contains(norm) && !hidden_.contains(norm)) out << norm;
    }
    return out;
}

QStringList PreviewService::extract(const QString& text) const {
    if (!enabled() || !text.contains("http", Qt::CaseInsensitive)) return {};
    QString t = text;
    static const QRegularExpression fence("```.*?```", QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression inl("`[^`\\n]*`");
    t.remove(fence);
    t.remove(inl);
    static const QRegularExpression urlRe(R"(https?://[^\s<>"'\x{201C}\x{201D}]+)", QRegularExpression::CaseInsensitiveOption);
    QStringList raw;
    auto it = urlRe.globalMatch(t);
    while (it.hasNext() && raw.size() < 12) raw << it.next().captured(0);
    return filterUrls(raw);
}

QStringList PreviewService::extractHtml(const QString& html) const {
    if (!enabled() || !html.contains("href=\"http", Qt::CaseInsensitive)) return {};
    static const QRegularExpression a(R"re(<a href="(https?://[^"]+)")re", QRegularExpression::CaseInsensitiveOption);
    QStringList raw;
    auto it = a.globalMatch(html);
    while (it.hasNext() && raw.size() < 12) raw << linkpreview::detail::decodeEntities(it.next().captured(1));
    return filterUrls(raw);
}

// ------------------------------------------------------------------ reading (QML bindings; NO network)
QVariantMap PreviewService::preview(const QString& url) const {
    QVariantMap m;
    m["state"] = "none";
    if (!enabled() || hidden_.contains(url)) return m;
    auto it = mem_.constFind(url);
    if (it == mem_.cend()) {
        if (planFor(url, genericEnabled()).ok) m["state"] = "idle";   // not requested yet (requested when visible)
        return m;
    }
    switch (it->st) {
        case Entry::St::Failed: return m;
        case Entry::St::Idle: m["state"] = "idle"; return m;
        case Entry::St::Loading: m["state"] = "loading"; return m;
        default: break;
    }
    const Preview& p = it->p;
    m["state"] = it->st == Entry::St::Fallback ? "fallback" : "ready";
    m["platform"] = p.platform; m["kind"] = p.kind; m["site"] = p.site;
    m["title"] = p.title; m["subtitle"] = p.subtitle; m["description"] = p.description;
    m["price"] = p.price; m["badge"] = p.badge; m["url"] = p.url;
    m["image"] = it->imageId.isEmpty() ? QString() : QStringLiteral("image://linkpreview/") + it->imageId;
    m["imageW"] = it->imageW; m["imageH"] = it->imageH;
    m["imagePending"] = it->imageId.isEmpty() && !p.imageUrl.isEmpty() && !it->imageFailed;
    return m;
}

// ------------------------------------------------------------------ istek
void PreviewService::request(const QStringList& urls, int priority, bool persist) {
    if (!enabled() || urls.isEmpty()) return;
    priority = std::clamp(priority, int(Visible), int(Background));
    const qint64 now = nowMs();
    bool changed = false;
    for (const QString& url : urls) {
        if (hidden_.contains(url)) continue;
        auto it = mem_.find(url);
        if (it != mem_.end()) {
            Entry& e = *it;
            touch(e);
            e.gen = gen_;
            if (e.st == Entry::St::Idle) {   // dropped from the queue earlier / context changed: request again
                e.st = Entry::St::Loading;
                e.pri = priority;
                e.persist = e.persist || persist;
                if (e.persist) probeDisk(url, priority); else enqueueMeta(url, priority);
                changed = true;
                continue;
            }
            if (e.st == Entry::St::Loading) {   // the same URL is already waiting/running: only raise priority
                ++stats_.deduped;
                if (priority < e.pri) { e.pri = priority; enqueueMeta(url, priority); }
                continue;
            }
            ++stats_.memHits;
            if (now - e.atMs > e.ttlMs && !e.stale) {   // expired: show the old one, refresh in the background
                if (e.st == Entry::St::Failed) { e.st = Entry::St::Loading; changed = true; enqueueMeta(url, priority); }
                else { e.stale = true; enqueueMeta(url, Background); }
            }
            if (!e.imageFailed && !e.p.imageUrl.isEmpty() && e.imageId.isEmpty()) enqueueImage(url, priority);
            continue;
        }
        if (!planFor(url, genericEnabled()).ok) continue;
        // pending work limit: new invisible work is not taken while full (requested again when visible)
        if (priority != Visible && probing_ + metaQ_.size() >= kMaxQueued) { ++stats_.dropped; continue; }
        Entry e;
        e.st = Entry::St::Loading;
        e.persist = persist;
        e.gen = gen_;
        e.pri = priority;
        touch(e);
        it = mem_.insert(url, e);
        account(*it);
        if (persist) probeDisk(url, priority); else enqueueMeta(url, priority);
        changed = true;
    }
    trim();
    pump();
    if (changed) bump();
}

void PreviewService::setContext(const QString& key) {
    if (key == ctx_) return;
    ctx_ = key;
    ++gen_;
    // unstarted work of the previous context is dropped; its entries return to "idle" (requested again if visible again)
    for (const Job& j : metaQ_) {
        auto it = mem_.find(j.url);
        if (it != mem_.end() && it->st == Entry::St::Loading && !it->stale) it->st = Entry::St::Idle;
        else if (it != mem_.end()) it->stale = false;
    }
    for (const Job& j : imgQ_) {
        auto it = mem_.find(j.url);
        if (it != mem_.end()) it->imagePending = false;
    }
    stats_.dropped += int(metaQ_.size() + imgQ_.size());
    metaQ_.clear();
    imgQ_.clear();
    bump();
}

void PreviewService::enqueueMeta(const QString& url, int pri) {
    for (Job& j : metaQ_) if (j.url == url) { j.pri = qMin(j.pri, pri); j.gen = gen_; j.order = ++order_; return; }
    metaQ_.push_back({url, pri, gen_, ++order_});
    if (metaQ_.size() > kMaxQueued) {   // drop the lowest priority, oldest work
        int worst = 0;
        for (int i = 1; i < metaQ_.size(); ++i)
            if (metaQ_[i].pri > metaQ_[worst].pri || (metaQ_[i].pri == metaQ_[worst].pri && metaQ_[i].order < metaQ_[worst].order)) worst = i;
        auto it = mem_.find(metaQ_[worst].url);
        if (it != mem_.end()) { if (it->stale) it->stale = false; else if (it->st == Entry::St::Loading) it->st = Entry::St::Idle; }
        metaQ_.removeAt(worst);
        ++stats_.dropped;
    }
}

void PreviewService::enqueueImage(const QString& url, int pri) {
    auto it = mem_.find(url);
    if (it == mem_.end()) return;
    if (it->imagePending) {
        for (Job& j : imgQ_) if (j.url == url) { j.pri = qMin(j.pri, pri); j.order = ++order_; }
        return;
    }
    it->imagePending = true;
    imgQ_.push_back({url, pri, gen_, ++order_});
    if (imgQ_.size() > kMaxQueued) {
        int worst = 0;
        for (int i = 1; i < imgQ_.size(); ++i)
            if (imgQ_[i].pri > imgQ_[worst].pri || (imgQ_[i].pri == imgQ_[worst].pri && imgQ_[i].order < imgQ_[worst].order)) worst = i;
        auto w = mem_.find(imgQ_[worst].url);
        if (w != mem_.end()) w->imagePending = false;
        imgQ_.removeAt(worst);
        ++stats_.dropped;
    }
}

bool PreviewService::hostBlocked(const QString& host) const {
    auto it = hostBlockedUntil_.constFind(host);
    return it != hostBlockedUntil_.cend() && nowMs() < *it;
}

void PreviewService::pump() {
    auto pickBest = [](QVector<Job>& q, auto&& eligible) -> int {
        int best = -1;
        for (int i = 0; i < q.size(); ++i) {
            if (!eligible(q[i])) continue;
            // priority, then the most recently requested (visible now) first
            if (best < 0 || q[i].pri < q[best].pri || (q[i].pri == q[best].pri && q[i].order > q[best].order)) best = i;
        }
        return best;
    };
    while (activeMeta_ < kMaxMeta && !metaQ_.isEmpty()) {
        const bool gen = genericEnabled();
        const int pick = pickBest(metaQ_, [&](const Job& j) {
            const Plan p = planFor(j.url, gen);
            return !p.ok || hostBlocked(p.fetchUrl.host()) || perHost_.value(p.fetchUrl.host()) < kPerHost;
        });
        if (pick < 0) break;
        const QString url = metaQ_.takeAt(pick).url;
        startMeta(url);
    }
    while (activeImg_ < kMaxImg && !imgQ_.isEmpty()) {
        const int pick = pickBest(imgQ_, [](const Job&) { return true; });
        const QString url = imgQ_.takeAt(pick).url;
        startImage(url);
    }
}

qint64 PreviewService::ttlFor(const Plan& plan, Entry::St st) const {
    if (st == Entry::St::Failed || st == Entry::St::Fallback) return kFailTtlMs;
    if (plan.kind == "app" || plan.kind == "listing" || plan.platform == "steam") return kDynTtlMs;   // fiyat/indirim/ilan
    return kOkTtlMs;
}

void PreviewService::startMeta(const QString& url) {
    auto it = mem_.find(url);
    if (it == mem_.end()) return;   // meanwhile fell out of the LRU
    const Plan plan = planFor(url, genericEnabled());
    if (!plan.ok) { applyParsed(url, plan, false, {}, 0, true); return; }
    const QString host = plan.fetchUrl.host();
    if (hostBlocked(host)) { applyParsed(url, plan, false, {}, 0, true); return; }   // backoff: no request, fallback card
    ++activeMeta_;
    perHost_[host]++;
    ++stats_.metaRequests;
    FetchOptions o;
    o.timeoutMs = 7000;
    if (plan.mode == Mode::OpenGraph) { o.maxBytes = 512 * 1024; o.allowedTypes = {"text/html", "application/xhtml"}; o.accept = "text/html,application/xhtml+xml;q=0.9"; }
    else { o.maxBytes = 768 * 1024; o.allowedTypes = {"application/json", "text/json", "text/javascript"}; o.accept = "application/json"; }
    QPointer<PreviewService> self(this);
    fetcher_.fetch(plan.fetchUrl, o, [self, url, plan, host](const FetchResult& r) {
        if (!self) return;
        --self->activeMeta_;
        if (--self->perHost_[host] <= 0) self->perHost_.remove(host);
        if (r.status == 429) self->hostBlockedUntil_[host] = nowMs() + 10 * 60 * 1000;
        else if (r.status == 403) self->hostBlockedUntil_[host] = nowMs() + 15 * 60 * 1000;
        if (!r.ok) { self->applyParsed(url, plan, false, {}, r.status, r.noStore); self->pump(); return; }
        // HTML/JSON parsing is not on the main thread
        const QByteArray body = r.body;
        const QString ctype = r.contentType;
        const int status = r.status;
        const bool noStore = r.noStore;
        self->pool_.start([self, url, plan, body, ctype, status, noStore] {
            Preview p;
            const bool ok = parsePreview(plan, body, ctype, p);
            toMain([self, url, plan, ok, p, status, noStore] { if (self) { self->applyParsed(url, plan, ok, p, status, noStore); self->pump(); } });
        });
        self->pump();
    });
}

void PreviewService::applyParsed(const QString& url, const Plan& plan, bool parsed, const Preview& p, int, bool noStore) {
    auto it = mem_.find(url);
    if (it == mem_.end()) return;   // cleared / fell out of the LRU: late result discarded
    Entry& e = *it;
    const bool hadData = e.st == Entry::St::Ready || e.st == Entry::St::Fallback;
    const QString oldImageUrl = e.p.imageUrl;
    if (parsed) { e.p = p; e.st = Entry::St::Ready; }
    else if (hadData && e.stale) { /* refresh failed: old data stays */ }
    else if (plan.ok && !plan.generic) { e.p = fallbackPreview(plan); e.st = Entry::St::Fallback; }   // only certain information from the URL
    else e.st = Entry::St::Failed;
    e.stale = false;
    e.atMs = nowMs();
    e.ttlMs = ttlFor(plan, e.st);
    if (noStore) e.persist = false;
    if (e.p.imageUrl != oldImageUrl) { e.imageId.clear(); e.imageW = e.imageH = 0; e.imageFailed = false; }
    account(e);
    if (e.persist && (e.st == Entry::St::Ready || e.st == Entry::St::Fallback)) writeMeta(url, e);
    if (e.st != Entry::St::Failed && !e.p.imageUrl.isEmpty() && e.imageId.isEmpty() && !e.imageFailed) enqueueImage(url, e.pri);
    trim();
    bump();
}

// ------------------------------------------------------------------ L2 disk
QString PreviewService::cacheDir() const {
    if (!cacheDir_.isEmpty()) return cacheDir_;
    // development/test profile (TELSIZ_PROFILE_DIR): the cache is per profile too (instead of the shared qttest folder of test mode)
    static const QString profile = qEnvironmentVariable("TELSIZ_PROFILE_DIR");
    if (!profile.isEmpty()) return profile + "/cache/linkpreviews";
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/linkpreviews";
}
QString PreviewService::metaPath(const QString& url) const {
    return cacheDir() + "/meta/" + QString::fromLatin1(QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex()) + ".json";
}
QString PreviewService::imageIdFor(const QString& imageUrl) const {
    return QString::fromLatin1(QCryptographicHash::hash(imageUrl.toUtf8(), QCryptographicHash::Sha1).toHex());
}
QString PreviewService::imageFileFor(const QString& dir, const QString& id) {
    if (!validId(id, false)) return {};
    return dir + "/" + id + ".jpg";
}

void PreviewService::probeDisk(const QString& url, int pri) {
    const QString path = metaPath(url);
    QPointer<PreviewService> self(this);
    ++probing_;
    pool_.start([self, url, pri, path] {
        QJsonObject o;
        QFile f(path);
        if (f.size() > 0 && f.size() < 64 * 1024 && f.open(QIODevice::ReadOnly)) {
            const QJsonDocument d = QJsonDocument::fromJson(f.readAll());
            if (d.isObject() && d.object().value("v").toInt() == 1 && d.object().value("url").toString() == url) o = d.object();
        }
        toMain([self, url, pri, o] {
            if (!self) return;
            --self->probing_;
            auto it = self->mem_.find(url);
            if (it == self->mem_.end()) return;
            Entry& e = *it;
            // if the chat changed meanwhile (and the URL was not requested again) no network work starts; disk data is still used
            const bool current = e.gen == self->gen_;
            if (o.isEmpty()) {   // broken/missing: from the network
                if (current) { self->enqueueMeta(url, e.pri < pri ? e.pri : pri); self->pump(); }
                else { e.st = Entry::St::Idle; self->bump(); }
                return;
            }
            const qint64 saved = qint64(o.value("savedAt").toDouble());
            const qint64 ttl = qint64(o.value("ttl").toDouble());
            const qint64 age = nowMs() - saved;
            if (age < 0 || age > kStaleMaxMs) {
                if (current) { self->enqueueMeta(url, pri); self->pump(); } else { e.st = Entry::St::Idle; self->bump(); }
                return;
            }
            Preview p;
            p.platform = o.value("platform").toString(); p.kind = o.value("kind").toString(); p.site = o.value("site").toString();
            p.title = o.value("title").toString(); p.subtitle = o.value("subtitle").toString(); p.description = o.value("description").toString();
            p.price = o.value("price").toString(); p.badge = o.value("badge").toString(); p.url = o.value("link").toString();
            p.imageUrl = o.value("imageUrl").toString(); p.fallback = o.value("fallback").toBool();
            e.p = p;
            e.st = p.fallback ? Entry::St::Fallback : Entry::St::Ready;
            e.atMs = saved;
            e.ttlMs = ttl > 0 ? ttl : kOkTtlMs;
            e.imageW = o.value("imageW").toInt();
            e.imageH = o.value("imageH").toInt();
            ++self->stats_.diskHits;
            self->account(e);
            if (current && age > e.ttlMs) { e.stale = true; self->enqueueMeta(url, Background); }   // stale but shown; refresh in the background
            if (current && !p.imageUrl.isEmpty()) self->enqueueImage(url, e.pri);
            self->trim();
            self->bump();
            self->pump();
        });
    });
}

void PreviewService::writeMeta(const QString& url, const Entry& e) {
    QJsonObject o{{"v", 1}, {"url", url}, {"platform", e.p.platform}, {"kind", e.p.kind}, {"site", e.p.site},
                  {"title", e.p.title}, {"subtitle", e.p.subtitle}, {"description", e.p.description}, {"price", e.p.price},
                  {"badge", e.p.badge}, {"link", e.p.url}, {"imageUrl", e.p.imageUrl}, {"fallback", e.st == Entry::St::Fallback},
                  {"imageW", e.imageW}, {"imageH", e.imageH}, {"savedAt", double(e.atMs)}, {"ttl", double(e.ttlMs)}};
    const QByteArray data = QJsonDocument(o).toJson(QJsonDocument::Compact);
    const QString path = metaPath(url);
    const quint64 cg = g_cacheGen.load();
    pool_.start([data, path, cg] {
        if (cg != g_cacheGen.load()) return;
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile f(path);   // atomic: no half file left
        if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size()) f.commit();
    });
    sweepDisk();
}

void PreviewService::startImage(const QString& url) {
    auto it = mem_.find(url);
    if (it == mem_.end() || it->p.imageUrl.isEmpty()) return;
    ++activeImg_;
    const QString imageUrl = it->p.imageUrl;
    const bool persist = it->persist;
    const QString id = imageIdFor(imageUrl);
    const QString file = imageFileFor(cacheDir(), id);
    QPointer<PreviewService> self(this);
    auto done = [self, url](const QString& gotId, int w, int h) {
        if (!self) return;
        --self->activeImg_;
        auto it = self->mem_.find(url);
        if (it != self->mem_.end()) {
            it->imagePending = false;
            if (gotId.isEmpty()) it->imageFailed = true;
            else {
                const bool dimsChanged = it->imageW != w || it->imageH != h;
                it->imageId = gotId; it->imageW = w; it->imageH = h;
                if (dimsChanged && it->persist) self->writeMeta(url, *it);
            }
            self->bump();
        }
        self->pump();
    };
    // disk first (in the pool): no network if a fresh thumbnail exists
    pool_.start([self, imageUrl, persist, id, file, done] {
        if (persist) {
            const QFileInfo fi(file);
            if (fi.exists() && nowMs() - fi.lastModified().toMSecsSinceEpoch() < kThumbTtlMs) {
                QImageReader rd(file);
                rd.setAllocationLimit(32);
                const QImage img = rd.read();
                if (!img.isNull() && img.width() <= kImgOutW) {
                    store().put(id, img);
                    toMain([self, id, w = img.width(), h = img.height(), done] { if (self) ++self->stats_.diskHits; done(id, w, h); });
                    return;
                }
            }
        }
        toMain([self, imageUrl, persist, id, file, done] {
            if (!self) return;
            ++self->stats_.imageRequests;
            FetchOptions o;
            o.timeoutMs = 7000;
            o.maxBytes = 2 * 1024 * 1024;
            o.allowedTypes = {"image/"};
            o.accept = "image/png,image/jpeg,image/webp,image/gif;q=0.9";
            self->fetcher_.fetch(QUrl(imageUrl), o, [self, persist, id, file, done](const FetchResult& r) {
                if (!self) return;
                if (!r.ok || r.truncated) { done(QString(), 0, 0); return; }   // an unusable image is not used; the card stays without a picture
                const bool keep = persist && !r.noStore;
                const quint64 cg = g_cacheGen.load();
                self->pool_.start([self, data = r.body, keep, id, file, done, cg] {
                    const QImage img = decodeSafe(data);
                    QString gotId;
                    if (!img.isNull()) {
                        gotId = keep ? id : QStringLiteral("m") + id;    // DM / no-store: memory only
                        if (keep && cg == g_cacheGen.load()) saveJpeg(img, file);
                        store().put(gotId, img);
                    }
                    toMain([done, gotId, w = img.width(), h = img.height()] { done(gotId, w, h); });
                });
            });
        });
    });
}

QImage PreviewService::imageFor(const QString& id) {
    if (!validId(id, true)) return {};
    QImage img = store().get(id);
    if (!img.isNull() || id.startsWith('m')) return img;
    const QString file = imageFileFor(store().dirPath(), id);
    if (file.isEmpty()) return {};
    QImageReader rd(file);
    rd.setAllocationLimit(32);
    img = rd.read();
    if (img.isNull() || img.width() > kImgOutW) return {};
    store().put(id, img);
    return img;
}

void PreviewService::sweepDisk() {
    if (swept_) return;
    swept_ = true;   // once per session (after the first write): expired ones + budget
    const QString dir = cacheDir();
    QPointer<PreviewService> self(this);
    pool_.start([self, dir] {
        const qint64 now = nowMs();
        QFileInfoList all = QDir(dir).entryInfoList({"*.jpg"}, QDir::Files) + QDir(dir + "/meta").entryInfoList({"*.json"}, QDir::Files);
        QFileInfoList keep;
        qint64 total = 0;
        for (const QFileInfo& f : all) {
            if (now - f.lastModified().toMSecsSinceEpoch() > kStaleMaxMs) { QFile::remove(f.absoluteFilePath()); continue; }
            total += f.size();
            keep << f;
        }
        std::sort(keep.begin(), keep.end(), [](const QFileInfo& a, const QFileInfo& b) { return a.lastModified() < b.lastModified(); });
        for (int i = 0; i < keep.size() && total > kDiskBudget * 3 / 4; ++i) { total -= keep[i].size(); QFile::remove(keep[i].absoluteFilePath()); }
        toMain([self, total] { if (self) { self->diskBytes_ = total; emit self->diskUsageChanged(); } });
    });
}

void PreviewService::refreshDiskUsage() {
    const QString dir = cacheDir();
    QPointer<PreviewService> self(this);
    pool_.start([self, dir] {
        qint64 total = 0;
        QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) { it.next(); total += it.fileInfo().size(); }
        toMain([self, total] { if (self) { self->diskBytes_ = total; emit self->diskUsageChanged(); } });
    });
}

void PreviewService::clearCache() {
    ++g_cacheGen;
    ++gen_;
    metaQ_.clear();
    imgQ_.clear();
    mem_.clear();
    memBytes_ = 0;
    store().clear();
    swept_ = false;
    const QString dir = cacheDir();
    QPointer<PreviewService> self(this);
    pool_.start([self, dir] {
        if (dir.endsWith("linkpreviews") || dir.contains("cache")) {   // only our own cache directory
            QDir(dir + "/meta").removeRecursively();
            for (const QFileInfo& f : QDir(dir).entryInfoList({"*.jpg"}, QDir::Files)) QFile::remove(f.absoluteFilePath());
        }
        toMain([self] { if (self) { self->diskBytes_ = 0; emit self->diskUsageChanged(); emit self->cacheCleared(); self->bump(); } });
    });
    bump();
}

void PreviewService::hide(const QString& url) {
    hidden_.insert(url);
    bump();
}

// ------------------------------------------------------------------ L1 bellek
void PreviewService::account(Entry& e) {
    const qint64 b = 160 + 2 * (e.p.platform.size() + e.p.kind.size() + e.p.site.size() + e.p.title.size() + e.p.subtitle.size() +
                                e.p.description.size() + e.p.price.size() + e.p.badge.size() + e.p.imageUrl.size() + e.p.url.size() + e.imageId.size());
    memBytes_ += b - e.bytes;
    e.bytes = b;
}

void PreviewService::trim() {
    if (memBytes_ <= kMemBudget) return;
    QVector<QPair<quint64, QString>> order;
    for (auto it = mem_.cbegin(); it != mem_.cend(); ++it)
        if (it->st != Entry::St::Loading && !it->imagePending) order.append({it->seq, it.key()});
    std::sort(order.begin(), order.end());
    for (int i = 0; i < order.size() && memBytes_ > kMemBudget * 3 / 4; ++i) {
        auto it = mem_.find(order[i].second);
        memBytes_ -= it->bytes;
        mem_.erase(it);
    }
}

// Consecutive updates merge into one notice (each card binding recomputes at most once per event loop turn)
void PreviewService::bump() {
    if (bumpQueued_) return;
    bumpQueued_ = true;
    QMetaObject::invokeMethod(this, [this] { bumpQueued_ = false; ++revision_; emit updated(); }, Qt::QueuedConnection);
}

}  // namespace linkpreview
