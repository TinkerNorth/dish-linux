// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Zero-copy Qt 6 QRhi video renderer QQuickItem for Protocol 6 screen
// streaming:
//   - Aspect-fit letterboxing onto DishTokens::pictureGround (#000000)
//   - Precompiled .qsb BT.709 limited-range NV12 shader (P010-ready)
//   - Zero-copy Linux DMA-BUF import on OpenGL RHI (eglCreateImageKHR +
//     glEGLImageTargetTexture2DOES) and Vulkan RHI (VK_EXT_external_memory_dma_buf)
//   - Automatic clean fallback to QRhiTexture R8+RG8 (R16+RG16 for P010) upload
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

  public:
    explicit ScreenVideoItem(QQuickItem* parent = nullptr);
    ~ScreenVideoItem() override = default;

    bool hasFrame() const noexcept { return hasFrame_; }
    int videoWidth() const noexcept { return videoWidth_; }
    int videoHeight() const noexcept { return videoHeight_; }
    QString rendererPath() const { return rendererPath_; }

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

  protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* updatePaintNodeData) override;

  private:
    void setFrameMetadata(int width, int height, const QString& path);

    bool hasFrame_ = false;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    QString rendererPath_;
    std::uint64_t lastGeneration_ = 0ULL;
};

} // namespace dish::qml
