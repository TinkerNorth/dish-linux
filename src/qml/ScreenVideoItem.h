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
#include <QString>
#include <QtQml/qqmlregistration.h>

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
    Q_PROPERTY(QString rendererPath READ rendererPath NOTIFY rendererPathChanged)
    Q_PROPERTY(bool hdrActive READ hdrActive NOTIFY hdrActiveChanged)

  public:
    explicit ScreenVideoItem(QQuickItem* parent = nullptr);
    ~ScreenVideoItem() override = default;

    bool hasFrame() const noexcept { return hasFrame_; }
    int videoWidth() const noexcept { return videoWidth_; }
    int videoHeight() const noexcept { return videoHeight_; }
    QString rendererPath() const { return rendererPath_; }
    bool hdrActive() const noexcept { return hdrActive_; }

    // Global process-local pointer set by QmlEntryPoint from AppModel's
    // ScreenSessionManager so QML instantiates ScreenVideoItem with zero
    // domain-pointer plumbing.
    static void setSharedExchange(dish::source::screen::VideoFrameExchange* exchange) noexcept;
    static dish::source::screen::VideoFrameExchange* sharedExchange() noexcept;

    // Called from GUI thread whenever ScreenSessionManager signals a new frame.
    Q_INVOKABLE void notifyFrameAvailable();

  Q_SIGNALS:
    void hasFrameChanged();
    void frameSizeChanged();
    void rendererPathChanged();
    void hdrActiveChanged();

  protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* updatePaintNodeData) override;

  private:
    enum class PostedPath : std::uint8_t { None, DmaBufEgl, GlUpload, RhiUpload };

    void setFrameMetadata(int width, int height, const QString& path, bool hdrActive);

    bool hasFrame_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    QString rendererPath_;
    bool hdrActive_ = false;

    // Render-thread cache so steady-state frames post zero queued GUI events.
    bool lastPostedHasFrame_ = false;
    int lastPostedWidth_ = 0;
    int lastPostedHeight_ = 0;
    bool lastPostedHdrActive_ = false;
    PostedPath lastPostedPath_ = PostedPath::None;
};

} // namespace dish::qml
