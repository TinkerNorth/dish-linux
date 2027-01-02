// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QQuick image providers for bundled monochrome brand SVGs (`image://brand/`)
// and off-GUI-thread cached game artwork (`image://dishart/`).

#pragma once

#include "source/screen/AppArtCache.h"

#include <QCache>
#include <QHash>
#include <QImage>
#include <QQuickAsyncImageProvider>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

#include <memory>
#include <mutex>

class QSvgRenderer;

namespace dish::qml {

class BrandGlyphImageProvider final : public QQuickImageProvider {
  public:
    static constexpr int kMaxGlyphExtentPx = 512;
    static constexpr qsizetype kMaxImageCacheBytes = qsizetype{8} * 1024 * 1024;

    BrandGlyphImageProvider();
    ~BrandGlyphImageProvider() override;

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

  private:
    struct CachedSvg {
        std::mutex renderMtx;
        std::unique_ptr<QSvgRenderer> renderer;
    };

    std::mutex cacheMtx_;
    QHash<QString, std::shared_ptr<CachedSvg>> svgCache_;
    QCache<QString, QImage> imageCache_{kMaxImageCacheBytes};
};

class AppArtImageProvider final : public QQuickAsyncImageProvider {
  public:
    explicit AppArtImageProvider(std::shared_ptr<dish::source::screen::AppArtCache> cache);
    ~AppArtImageProvider() override = default;

    QQuickImageResponse* requestImageResponse(const QString& id,
                                              const QSize& requestedSize) override;

  private:
    std::shared_ptr<dish::source::screen::AppArtCache> cache_;
};

} // namespace dish::qml
