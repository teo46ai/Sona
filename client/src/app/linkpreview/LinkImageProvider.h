#pragma once
// image://linkpreview/<id> — link preview thumbnails.
// A QML Image NEVER goes to an external address: only images the service downloaded and verified through the safe path and
// shrunk to ≤640 px (L1 memory store or JPEG in the cache directory) are served. The id is 40 hex digits (memory only: "m" prefix);
// no escaping the directory. The provider runs on a separate thread (ForceAsynchronousImageLoading): the main thread does not wait on disk/decoding.
#include "PreviewService.h"

#include <QQuickImageProvider>

class LinkImageProvider : public QQuickImageProvider {
public:
    LinkImageProvider() : QQuickImageProvider(QQuickImageProvider::Image, QQmlImageProviderBase::ForceAsynchronousImageLoading) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requested) override {
        QImage img = linkpreview::PreviewService::imageFor(id.section('?', 0, 0));
        if (!img.isNull() && requested.width() > 0 && requested.width() < img.width())
            img = img.scaledToWidth(requested.width(), Qt::SmoothTransformation);
        if (size) *size = img.size();
        return img;
    }
};
