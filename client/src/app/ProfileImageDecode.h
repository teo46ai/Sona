#pragma once
// =============================================================================
//  Safe decoding of profile images (avatar/banner/server icon)
//  Images come from the network; decoding at full size is open to pixel bombs.
//  The size in the header is read first, excessive pixel counts are rejected, anything above
//  the display need is scaled down while decoding. Test: tests/test_image_decode.cpp
// =============================================================================

#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QString>

#include <algorithm>

namespace profileimg {

constexpr int kMaxDim = 2048;              // above the display need
constexpr qint64 kMaxPixels = 16'000'000;  // ≈64 MB RGBA upper limit

inline QImage decode(QImageReader& reader, int maxDim = kMaxDim, qint64 maxPixels = kMaxPixels) {
    reader.setAutoTransform(true);
    const QSize sz = reader.size();
    if (!sz.isValid() || sz.width() <= 0 || sz.height() <= 0) return {};
    if (qint64(sz.width()) * qint64(sz.height()) > maxPixels) return {};
    // With extreme aspect ratios (100000x1) Qt can produce 0 in proportional scaling: each side is at least 1.
    if (sz.width() > maxDim || sz.height() > maxDim) {
        QSize target = sz.scaled(maxDim, maxDim, Qt::KeepAspectRatio);
        reader.setScaledSize(QSize(std::max(1, target.width()), std::max(1, target.height())));
    }
    QImage img = reader.read();
    // Not every decoder supports ScaledSize (e.g. some PNG paths): if decoded in full, shrink here.
    if (!img.isNull() && (img.width() > maxDim || img.height() > maxDim)) {
        const QSize target = img.size().scaled(maxDim, maxDim, Qt::KeepAspectRatio);
        img = img.scaled(QSize(std::max(1, target.width()), std::max(1, target.height())), Qt::IgnoreAspectRatio,
                         Qt::SmoothTransformation);
    }
    return img;
}

inline QImage decode(const QByteArray& bytes, int maxDim = kMaxDim, qint64 maxPixels = kMaxPixels) {
    QBuffer buf;
    buf.setData(bytes);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf);
    return decode(reader, maxDim, maxPixels);
}

inline QImage decodeFile(const QString& path, int maxDim = kMaxDim, qint64 maxPixels = kMaxPixels) {
    QImageReader reader(path);
    return decode(reader, maxDim, maxPixels);
}

} // namespace profileimg
