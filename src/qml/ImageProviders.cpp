// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ImageProviders.h"

#include <QColor>
#include <QFile>
#include <QMetaObject>
#include <QPainter>
#include <QQuickImageResponse>
#include <QQuickTextureFactory>
#include <QRectF>
#include <QRegularExpression>
#include <QRunnable>
#include <QSvgRenderer>
#include <QThreadPool>

#include <atomic>
#include <utility>

namespace dish::qml {

namespace {

// Non-blocking QQuickAsyncImageProvider response backed by mutex-protected
// AppArtCache (RAM QCache + disk cache). Decodes scaled images off the GUI and
// SceneGraph threads via QThreadPool and handles revisioned URLs
// (`image://dishart/<connId>/<appId>/<variant>?v=<rev>`).
class AsyncAppArtResponse final : public QQuickImageResponse {
  public:
    AsyncAppArtResponse(std::shared_ptr<dish::source::screen::AppArtCache> cache,
                        const QString& requestId, const QSize& requestedSize)
        : state_(
              std::make_shared<ResponseState>(this, std::move(cache), requestId, requestedSize)) {
        // Defer launching the thread-pool task onto this response's event loop
        // so finished() can NEVER fire before requestImageResponse() returns.
        QMetaObject::invokeMethod(
            this,
            [state = state_]() {
                if (state->cancelled.load(std::memory_order_acquire)) {
                    state->deliverFinished();
                    return;
                }
                auto* job = new LoadTask(state);
                job->setAutoDelete(true);
                QThreadPool::globalInstance()->start(job);
            },
            Qt::QueuedConnection);
    }

    ~AsyncAppArtResponse() override {
        state_->cancelled.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->owner = nullptr;
    }

    QQuickTextureFactory* textureFactory() const override {
        QImage img;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            img = state_->image;
        }
        return img.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(img);
    }

    void cancel() override { state_->cancelled.store(true, std::memory_order_release); }

  private:
    struct ResponseState final : std::enable_shared_from_this<ResponseState> {
        ResponseState(AsyncAppArtResponse* o, std::shared_ptr<dish::source::screen::AppArtCache> c,
                      QString id, QSize sz)
            : owner(o), cache(std::move(c)), requestId(std::move(id)), requestedSize(sz) {}

        void deliverFinished() {
            std::lock_guard<std::mutex> lock(mutex);
            if (owner == nullptr) { return; }
            auto self = shared_from_this();
            QMetaObject::invokeMethod(
                owner,
                [self = std::move(self)]() {
                    AsyncAppArtResponse* liveOwner = nullptr;
                    {
                        std::lock_guard<std::mutex> innerLock(self->mutex);
                        liveOwner = self->owner;
                    }
                    if (liveOwner != nullptr) { Q_EMIT liveOwner->finished(); }
                },
                Qt::QueuedConnection);
        }

        mutable std::mutex mutex;
        AsyncAppArtResponse* owner = nullptr;
        std::shared_ptr<dish::source::screen::AppArtCache> cache;
        QString requestId;
        QSize requestedSize;
        QImage image;
        std::atomic<bool> cancelled{false};
    };

    class LoadTask final : public QRunnable {
      public:
        explicit LoadTask(std::shared_ptr<ResponseState> state) : state_(std::move(state)) {}

        void run() override {
            if (!state_->cancelled.load(std::memory_order_acquire) && state_->cache != nullptr) {
                const auto parsed =
                    dish::source::screen::AppArtCache::parseRequestId(state_->requestId);
                if (parsed.valid) {
                    QImage decoded = state_->cache->loadImage(
                        parsed.connectionId, parsed.appId, parsed.variant, state_->requestedSize);
                    if (!state_->cancelled.load(std::memory_order_acquire)) {
                        std::lock_guard<std::mutex> lock(state_->mutex);
                        state_->image = std::move(decoded);
                    }
                }
            }
            state_->deliverFinished();
        }

      private:
        std::shared_ptr<ResponseState> state_;
    };

    std::shared_ptr<ResponseState> state_;
};

} // namespace

BrandGlyphImageProvider::BrandGlyphImageProvider()
    : QQuickImageProvider(QQuickImageProvider::Image) {}

QImage BrandGlyphImageProvider::requestImage(const QString& id, QSize* size,
                                             const QSize& requestedSize) {
    const qsizetype slash = id.indexOf(QLatin1Char('/'));
    const QString asset = slash >= 0 ? id.left(slash) : id;
    const QString hex = slash >= 0 ? id.mid(slash + 1) : QString();
    static const QRegularExpression kSafeAsset(QStringLiteral("^[a-z0-9-]+$"));
    if (!kSafeAsset.match(asset).hasMatch()) { return {}; }

    const QString cacheKey = QStringLiteral("%1/%2/%3x%4")
                                 .arg(asset, hex)
                                 .arg(requestedSize.width())
                                 .arg(requestedSize.height());
    QByteArray svgBytes;
    {
        std::lock_guard<std::mutex> lock(cacheMtx_);
        if (const auto imgIt = renderedCache_.constFind(cacheKey);
            imgIt != renderedCache_.constEnd()) {
            if (size != nullptr) { *size = imgIt->size(); }
            return *imgIt;
        }
        if (const auto svgIt = svgCache_.constFind(asset); svgIt != svgCache_.constEnd()) {
            svgBytes = *svgIt;
        }
    }

    if (svgBytes.isEmpty()) {
        QFile file(QStringLiteral(":/brand/") + asset + QStringLiteral(".svg"));
        if (!file.open(QIODevice::ReadOnly)) { return {}; }
        svgBytes = file.readAll();
        if (svgBytes.isEmpty()) { return {}; }
        std::lock_guard<std::mutex> lock(cacheMtx_);
        svgCache_.insert(asset, svgBytes);
    }

    QSvgRenderer renderer(svgBytes);
    if (!renderer.isValid()) { return {}; }

    QSize target = requestedSize.isValid() && !requestedSize.isEmpty() ? requestedSize
                                                                       : renderer.defaultSize();
    if (target.isEmpty()) { target = QSize(32, 32); }
    if (size != nullptr) { *size = target; }

    QImage img(target, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    renderer.render(&painter, QRectF(QPointF(0.0, 0.0), QSizeF(target)));
    if (!hex.isEmpty()) {
        const QColor tint(QStringLiteral("#") + hex);
        if (tint.isValid()) {
            painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            painter.fillRect(img.rect(), tint);
        }
    }
    painter.end();

    {
        std::lock_guard<std::mutex> lock(cacheMtx_);
        constexpr qsizetype kMaxRenderedEntries = 256;
        if (renderedCache_.size() >= kMaxRenderedEntries) { renderedCache_.clear(); }
        renderedCache_.insert(cacheKey, img);
    }
    return img;
}

AppArtImageProvider::AppArtImageProvider(std::shared_ptr<dish::source::screen::AppArtCache> cache)
    : cache_(std::move(cache)) {}

QQuickImageResponse* AppArtImageProvider::requestImageResponse(const QString& id,
                                                               const QSize& requestedSize) {
    return new AsyncAppArtResponse(cache_, id, requestedSize);
}

} // namespace dish::qml
