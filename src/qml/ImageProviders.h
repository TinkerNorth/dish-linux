// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QQuick image providers for bundled monochrome brand SVGs (`image://brand/`)
// and off-GUI-thread cached game artwork (`image://dishart/`).

#pragma once

#include "source/screen/AppArtCache.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QQuickAsyncImageProvider>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

#include <memory>
#include <mutex>

namespace dish::qml {

class BrandGlyphImageProvider final : public QQuickImageProvider {
  public:
    BrandGlyphImageProvider();
    ~BrandGlyphImageProvider() override = default;

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override;

  private:
    std::mutex cacheMtx_;
    QHash<QString, QByteArray> svgCache_;
    QHash<QString, QImage> renderedCache_;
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
