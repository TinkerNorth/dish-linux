// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-copy Qt 6 QRhi video renderer QQuickItem for Protocol 6 screen
// streaming:
//   - Aspect-fit letterboxing onto DishTokens::pictureGround (#000000)
//   - Precompiled .qsb NV12 / P010 shader with BT.709 SDR and BT.2020 PQ HDR10
//     (passthrough on Wayland/HDR10 swapchains, C1 shoulder tone-map on SDR)
//   - Zero-copy Linux DMA-BUF import on OpenGL RHI (eglCreateImageKHR +
//     glEGLImageTargetTexture2DOES)
//   - Automatic clean fallback to persistent GL R8+RG8 / R16+RG16 or RHI upload
//     covering CUDA non-interop, SW decode, llvmpipe, X11, Wayland, DRM/KMS

#pragma once

#include <QQuickItem>
#include <QRectF>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <cstdint>

namespace dish::source::screen {
class VideoFrameExchange;
} // namespace dish::source::screen

namespace dish::qml {

class ScreenVideoItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY frameSizeChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY frameSizeChanged)
    Q_PROPERTY(QRectF videoRect READ videoRect NOTIFY videoRectChanged)
    Q_PROPERTY(QString rendererPath READ rendererPath NOTIFY rendererPathChanged)
    Q_PROPERTY(bool hdrActive READ hdrActive NOTIFY hdrActiveChanged)
    Q_PROPERTY(bool hasRemoteCursor READ hasRemoteCursor NOTIFY hasRemoteCursorChanged)
    Q_PROPERTY(
        int remoteCursorRevision READ remoteCursorRevision NOTIFY remoteCursorRevisionChanged)

  public:
    explicit ScreenVideoItem(QQuickItem* parent = nullptr);
    ~ScreenVideoItem() override;

    bool hasFrame() const noexcept { return hasFrame_; }
    int videoWidth() const noexcept { return videoWidth_; }
    int videoHeight() const noexcept { return videoHeight_; }
    QRectF videoRect() const noexcept { return videoRect_; }
    QString rendererPath() const { return rendererPath_; }
    bool hdrActive() const noexcept { return hdrActive_; }
    bool hasRemoteCursor() const noexcept { return hasRemoteCursor_; }
    int remoteCursorRevision() const noexcept { return remoteCursorRevision_; }

    // Applies the latest active remote hardware cursor (standard or custom
    // RGBA bitmap + hotspot) directly onto a target QQuickItem (e.g. MouseArea).
    Q_INVOKABLE void applyRemoteCursorTo(QObject* itemObj) const;
    // Clears any active remote hardware cursor on this item (and optional
    // target QQuickItem such as the Play MouseArea) when the overlay opens or
    // Game Mode takes focus.
    Q_INVOKABLE void clearRemoteCursor(QObject* itemObj = nullptr);

    // Global process-local pointer set by QmlEntryPoint from AppModel's
    // ScreenSessionManager so QML instantiates ScreenVideoItem with zero
    // domain-pointer plumbing.
    static void setSharedExchange(dish::source::screen::VideoFrameExchange* exchange) noexcept;
    static dish::source::screen::VideoFrameExchange* sharedExchange() noexcept;

    // Called from GUI thread whenever ScreenSessionManager wakes a new frame.
    Q_INVOKABLE void notifyFrameAvailable();

    // Direct C++ wakeup for all mounted ScreenVideoItem instances on the GUI
    // thread, bypassing per-frame QML JS signal dispatch.
    static void notifyActiveItems();

    // Render-thread path tag (plain enum so updatePaintNode never allocates a
    // QString on steady-state frames).
    enum class RendererPath : std::uint8_t {
        None,
        DmaBufEgl,
        GlUpload,
        RhiUpload,
    };

  Q_SIGNALS:
    void hasFrameChanged();
    void frameSizeChanged();
    void videoRectChanged();
    void rendererPathChanged();
    void hdrActiveChanged();
    void hasRemoteCursorChanged();
    void remoteCursorRevisionChanged();

  protected:
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* updatePaintNodeData) override;

  private:
    void setFrameMetadata(int width, int height, RendererPath path, bool hdrActive);
    void updateVideoRect();
    void syncRemoteCursor();

    bool hasFrame_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    QRectF videoRect_;
    QString rendererPath_;
    bool hdrActive_ = false;
    bool hasRemoteCursor_ = false;
    int remoteCursorRevision_ = 0;
    std::uint32_t lastCursorMailboxVersion_ = 0U;
    std::uint16_t lastCustomCursorGen_ = 0U;

    // Coalesces multiple frame notifications before the next SceneGraph sync.
    std::atomic<bool> updatePending_{false};

    // Render-thread-owned metadata cache: QMetaObject::invokeMethod is posted
    // strictly on transitions (0 queued events / 0 allocs on steady-state frames).
    bool lastPostedHasFrame_ = false;
    int lastPostedWidth_ = 0;
    int lastPostedHeight_ = 0;
    bool lastPostedHdrActive_ = false;
    RendererPath lastPostedPath_ = RendererPath::None;
};

} // namespace dish::qml
