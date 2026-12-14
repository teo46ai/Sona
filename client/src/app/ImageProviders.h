#pragma once
// QML image providers
//   image://icon/<name>/<color>/<thickness>       vector icons (drawn once, cached)
//   image://profile/<kind>/<hexName>/<rev>        avatar (round) / banner (rounded corners, cropped)
//   image://glow/<color>                          soft radial glow (background decoration)
//   image://fileicon/<extension>                  document icon colored by file type (zip, rar, pdf, mp4...)

#include <QHash>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QSet>
#include <QQuickImageProvider>

#include <memory>

// In-memory store of profile pictures (filled by AppController, read by the provider).
// So it does not grow without bound as users and revisions per server increase:
// total bytes and entry count are limited; the oldest entries are dropped past the limit
class ProfileImageStore {
public:
    void put(const QString& key, const QImage& img) {
        QMutexLocker lk(&m_);
        auto it = images_.find(key);
        if (it != images_.end()) {
            bytes_ -= sizeOf(*it);
            images_.erase(it);
            order_.removeAll(key);
        }
        images_.insert(key, img);
        order_.append(key);
        bytes_ += sizeOf(img);
        while ((bytes_ > kMaxBytes || order_.size() > kMaxEntries) && order_.size() > 1) {
            const QString victim = order_.takeFirst();
            auto vit = images_.find(victim);
            if (vit != images_.end()) {
                bytes_ -= sizeOf(*vit);
                images_.erase(vit);
            }
        }
    }
    bool contains(const QString& key) const {
        QMutexLocker lk(&m_);
        return images_.contains(key);
    }
    QImage get(const QString& key) const {
        QMutexLocker lk(&m_);
        auto it = images_.find(key);
        if (it == images_.end()) return {};
        // LRU: a read entry moves to the end of the order, eviction hits the least used
        order_.removeAll(key);
        order_.append(key);
        return *it;
    }
    int count() const {
        QMutexLocker lk(&m_);
        return int(images_.size());
    }
    qint64 bytes() const {
        QMutexLocker lk(&m_);
        return bytes_;
    }
    // F3: the profile revision from the server goes into a file name; only [0-9a-f]{1,16} accepted (the server makes fnvHex).
    // A value containing "..", "/", "\\", ":" etc. could escape the cache path.
    static bool validRev(const QString& rev) {
        if (rev.isEmpty() || rev.size() > 16) return false;
        for (QChar c : rev)
            if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f')))) return false;
        return true;
    }
    static QString key(int kind, const QString& lname, const QString& rev) {
        return QString::number(kind) + "|" + lname + "|" + rev;
    }

private:
    static qint64 sizeOf(const QImage& i) { return i.isNull() ? 0 : qint64(i.sizeInBytes()); }
    // If the entry limit is below the number of avatars visible at once, every re-evaluation
    // evicts/decodes again (with 1000 users with pictures a limit of 256 kept decoding from disk).
    // The memory guard is the byte limit; the entry limit is only a ceiling for many small pictures.
    static constexpr int kMaxEntries = 1024;
    static constexpr qint64 kMaxBytes = 128ll * 1024 * 1024;

    mutable QMutex m_;
    QHash<QString, QImage> images_;
    mutable QList<QString> order_;   // usage order (least used first)
    qint64 bytes_ = 0;
};

class IconProvider : public QQuickImageProvider {
public:
    IconProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;
};

class ProfileImageProvider : public QQuickImageProvider {
public:
    explicit ProfileImageProvider(std::shared_ptr<ProfileImageStore> store)
        : QQuickImageProvider(QQuickImageProvider::Image), store_(std::move(store)) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

private:
    std::shared_ptr<ProfileImageStore> store_;
};

class GlowProvider : public QQuickImageProvider {
public:
    GlowProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;
};

class FileIconProvider : public QQuickImageProvider {
public:
    FileIconProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;
    // also used in QML for colors/labels
    static QString category(const QString& ext);
};

// image://capthumb/<source id>?r=<rev>  — screen/window picker previews (built in the background)
class CaptureThumbProvider : public QQuickImageProvider {
public:
    CaptureThumbProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;
    static void put(const QString& sourceId, const QImage& img);
    static void clear();
    // Keep only the given source ids: thumbnails of closed windows/old monitors
    // must not pile up (≈350 KB per 400x225 frame).
    static void retain(const QSet<QString>& keep);
};
