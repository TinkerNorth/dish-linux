// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ScreenVideoItem.h"

#include "UI/DishTokens.h"
#include "core/screen/HdrColorMath.h"
#include "source/screen/VideoFrameSurface.h"

#include <QColor>
#include <QColorSpace>
#include <QImage>
#include <QMetaObject>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QQuickWindow>
#include <QRectF>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGRendererInterface>
#include <QSGSimpleRectNode>
#include <QSGTexture>
#include <QSurfaceFormat>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace dish::qml {

namespace {

using dish::source::screen::DmaBufPlane;
using dish::source::screen::DmaBufSurface;
using dish::source::screen::VideoColorRange;
using dish::source::screen::VideoFrame;
using dish::source::screen::VideoFrameExchange;
using dish::source::screen::VideoPixelFormat;

std::atomic<VideoFrameExchange*> gSharedExchange{nullptr};

// Exact std140 layout matching resources/shaders/screen_nv12.{vert,frag}.
struct alignas(16) Nv12UniformBlock {
    std::array<float, 16> matrix{};
    float opacity = 1.0F;
    float renderMode = 0.0F;
    float pad1 = 0.0F;
    float pad2 = 0.0F;
    std::array<float, 4> yuvRange{};
    std::array<float, 4> uvBounds{};
};
static_assert(sizeof(Nv12UniformBlock) == 112U);

enum class RendererPathKind : std::uint8_t {
    DmaBufEgl,
    GlUpload,
    RhiUpload,
};

QString rendererPathString(RendererPathKind kind) {
    switch (kind) {
    case RendererPathKind::DmaBufEgl:
        return QStringLiteral("dmabuf-egl");
    case RendererPathKind::GlUpload:
        return QStringLiteral("gl-upload");
    case RendererPathKind::RhiUpload:
        return QStringLiteral("rhi-upload");
    }
    return QStringLiteral("rhi-upload");
}

void detectWindowSwapChain(QQuickWindow* window, dish::screen::SwapChainColorSpace& swapChain,
                           bool& displayHdrActive) noexcept {
    swapChain = dish::screen::SwapChainColorSpace::Sdr;
    displayHdrActive = false;
    if (window == nullptr) { return; }
    const QSurfaceFormat fmt = window->format();
    const QColorSpace& cs = fmt.colorSpace();
    if (!cs.isValid()) { return; }
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (cs.transferFunction() == QColorSpace::TransferFunction::St2084 &&
        cs.primaries() == QColorSpace::Primaries::Bt2020) {
        swapChain = dish::screen::SwapChainColorSpace::Hdr10PqBt2020;
        displayHdrActive = true;
        return;
    }
#endif
    if (cs.transferFunction() == QColorSpace::TransferFunction::Linear &&
        fmt.redBufferSize() >= 16) {
        swapChain = dish::screen::SwapChainColorSpace::ScRgbLinear;
        displayHdrActive = true;
    }
}

std::array<float, 4> yuvRangeUniform(VideoPixelFormat fmt, VideoColorRange range) noexcept {
    if (fmt == VideoPixelFormat::P010) {
        if (range == VideoColorRange::Full) { return {0.0F, 1.0F, 32768.0F / 65535.0F, 1.0F}; }
        // 10-bit BT.709 limited range stored in upper 10 bits of uint16.
        return {4096.0F / 65535.0F, 65535.0F / 56064.0F, 32768.0F / 65535.0F, 65535.0F / 57344.0F};
    }
    if (range == VideoColorRange::Full) { return {0.0F, 1.0F, 128.0F / 255.0F, 1.0F}; }
    // 8-bit BT.709 limited range (Y: 16..235, UV: 16..240).
    return {16.0F / 255.0F, 255.0F / 219.0F, 128.0F / 255.0F, 255.0F / 224.0F};
}

QRectF aspectFitRect(const QRectF& bounds, int videoW, int videoH) noexcept {
    if (videoW <= 0 || videoH <= 0 || bounds.width() <= 0.0 || bounds.height() <= 0.0) {
        return bounds;
    }
    const double targetAspect = static_cast<double>(videoW) / static_cast<double>(videoH);
    const double boxAspect = bounds.width() / bounds.height();
    if (boxAspect > targetAspect) {
        const double w = bounds.height() * targetAspect;
        const double x = bounds.x() + ((bounds.width() - w) * 0.5);
        return {x, bounds.y(), w, bounds.height()};
    }
    const double h = bounds.width() / targetAspect;
    const double y = bounds.y() + ((bounds.height() - h) * 0.5);
    return {bounds.x(), y, bounds.width(), h};
}

// ---------------------------------------------------------------------------
// Zero-copy OpenGL / EGL DMA-BUF import and persistent GL texture upload
// (100% public Qt 6 ABI — zero Qt6::GuiPrivate, zero link-time EGL dep).
// ---------------------------------------------------------------------------
using EglDisplay = void*;
using EglContext = void*;
using EglImageKhr = void*;
using EglEnum = unsigned int;
using EglInt = std::int32_t;
using GlEnum = unsigned int;
using GlInt = int;
using GlUint = unsigned int;

constexpr EglEnum kEglLinuxDmaBufExt = 0x3270U;
constexpr EglInt kEglWidth = 0x3057;
constexpr EglInt kEglHeight = 0x3056;
constexpr EglInt kEglLinuxDrmFourccExt = 0x3271;
constexpr EglInt kEglDmaBufPlane0FdExt = 0x3272;
constexpr EglInt kEglDmaBufPlane0OffsetExt = 0x3273;
constexpr EglInt kEglDmaBufPlane0PitchExt = 0x3274;
constexpr EglInt kEglDmaBufPlane0ModLoExt = 0x3443;
constexpr EglInt kEglDmaBufPlane0ModHiExt = 0x3444;
constexpr EglInt kEglNone = 0x3038;

constexpr GlEnum kGlTexture2D = 0x0DE1U;
constexpr GlEnum kGlTextureMinFilter = 0x2801U;
constexpr GlEnum kGlTextureMagFilter = 0x2800U;
constexpr GlEnum kGlTextureWrapS = 0x2802U;
constexpr GlEnum kGlTextureWrapT = 0x2803U;
constexpr GlInt kGlLinear = 0x2601;
constexpr GlInt kGlClampToEdge = 0x812F;
constexpr GlEnum kGlUnpackAlignment = 0x0CF5U;
constexpr GlEnum kGlRed = 0x1903U;
constexpr GlEnum kGlRg = 0x8227U;
constexpr GlInt kGlR8 = 0x8229;
constexpr GlInt kGlRg8 = 0x822B;
constexpr GlInt kGlR16 = 0x822A;
constexpr GlInt kGlRg16 = 0x822C;
constexpr GlEnum kGlUnsignedByte = 0x1401U;
constexpr GlEnum kGlUnsignedShort = 0x1403U;

struct EglDmaBufProcs {
    using GetCurrentDisplayFn = EglDisplay (*)();
    using CreateImageKhrFn = EglImageKhr (*)(EglDisplay, EglContext, EglEnum, void*, const EglInt*);
    using DestroyImageKhrFn = unsigned int (*)(EglDisplay, EglImageKhr);
    using ImageTargetTexture2DFn = void (*)(GlEnum, EglImageKhr);

    GetCurrentDisplayFn getCurrentDisplay = nullptr;
    CreateImageKhrFn createImage = nullptr;
    DestroyImageKhrFn destroyImage = nullptr;
    ImageTargetTexture2DFn imageTargetTexture2D = nullptr;
    bool resolved = false;

    bool ensureResolved(QOpenGLContext* ctx) noexcept {
        if (resolved) {
            return getCurrentDisplay != nullptr && createImage != nullptr &&
                   destroyImage != nullptr && imageTargetTexture2D != nullptr;
        }
        resolved = true;
        if (ctx == nullptr) { return false; }
        auto load = [ctx](const char* name) { return ctx->getProcAddress(name); };
        const auto pDisplay = load("eglGetCurrentDisplay");
        const auto pCreate = load("eglCreateImageKHR");
        const auto pDestroy = load("eglDestroyImageKHR");
        const auto pTarget = load("glEGLImageTargetTexture2DOES");
        if (pDisplay != nullptr) { std::memcpy(&getCurrentDisplay, &pDisplay, sizeof(pDisplay)); }
        if (pCreate != nullptr) { std::memcpy(&createImage, &pCreate, sizeof(pCreate)); }
        if (pDestroy != nullptr) { std::memcpy(&destroyImage, &pDestroy, sizeof(pDestroy)); }
        if (pTarget != nullptr) { std::memcpy(&imageTargetTexture2D, &pTarget, sizeof(pTarget)); }
        return getCurrentDisplay != nullptr && createImage != nullptr && destroyImage != nullptr &&
               imageTargetTexture2D != nullptr;
    }
};

struct EglPlaneBinding {
    GlUint texId = 0U;
    int width = 0;
    int height = 0;
    EglImageKhr image = nullptr;
    EglDisplay display = nullptr;

    void releaseImage(const EglDmaBufProcs& procs) noexcept {
        if (image != nullptr && display != nullptr && procs.destroyImage != nullptr) {
            procs.destroyImage(display, image);
            image = nullptr;
        }
    }

    void deleteTexture(QOpenGLFunctions* gl) noexcept {
        if (texId != 0U && gl != nullptr) { gl->glDeleteTextures(1, &texId); }
        texId = 0U;
        width = 0;
        height = 0;
    }
};

struct PersistentGlPlane {
    GlUint texId = 0U;
    int width = 0;
    int height = 0;
    GlInt internalFormat = 0;

    void deleteTexture(QOpenGLFunctions* gl) noexcept {
        if (texId != 0U && gl != nullptr) { gl->glDeleteTextures(1, &texId); }
        texId = 0U;
        width = 0;
        height = 0;
        internalFormat = 0;
    }
};

// Owns GPU textures for Y and UV planes across frames inside the SceneGraph
// material (render-thread owned!).
class Nv12VideoMaterial final : public QSGMaterial {
  public:
    Nv12VideoMaterial() { setFlag(QSGMaterial::Blending, false); }
    ~Nv12VideoMaterial() override { releaseGpuResources(); }

    QSGMaterialType* type() const override {
        static QSGMaterialType sType;
        return &sType;
    }

    QSGMaterialShader* createShader(QSGRendererInterface::RenderMode) const override;

    int compare(const QSGMaterial* other) const override {
        const auto* rhs = static_cast<const Nv12VideoMaterial*>(other);
        if (generation_ < rhs->generation_) { return -1; }
        if (generation_ > rhs->generation_) { return 1; }
        return 0;
    }

    // Updates GPU textures on the render thread from `frame`. Returns the
    // active renderer path enum (zero heap allocations on steady-state frames).
    RendererPathKind syncFrame(QQuickWindow* window, VideoFrameExchange* exchange,
                               const VideoFrame& frame) {
        if (window == nullptr || !frame.valid()) { return rendererPath_; }

        dish::screen::SwapChainColorSpace swapChain = dish::screen::SwapChainColorSpace::Sdr;
        bool displayHdrActive = false;
        detectWindowSwapChain(window, swapChain, displayHdrActive);
        const dish::screen::DisplayRenderMode mode =
            dish::screen::selectDisplayRenderMode(frame.colorSpace, swapChain, displayHdrActive);
        renderMode_ = static_cast<float>(static_cast<std::uint8_t>(mode));

        if (generation_ == frame.generation && texY_ != nullptr && texUV_ != nullptr) {
            return rendererPath_;
        }

        yuvRange_ = yuvRangeUniform(frame.format, frame.range);
        uvBounds_ = {0.0F, 0.0F, 1.0F, 1.0F};
        if (frame.dmaBuf.has_value() && frame.dmaBuf->codedWidth >= frame.width &&
            frame.dmaBuf->codedHeight >= frame.height && frame.dmaBuf->codedWidth > 0U &&
            frame.dmaBuf->codedHeight > 0U) {
            uvBounds_[2] =
                static_cast<float>(frame.width) / static_cast<float>(frame.dmaBuf->codedWidth);
            uvBounds_[3] =
                static_cast<float>(frame.height) / static_cast<float>(frame.dmaBuf->codedHeight);
        }

        const auto api = window->rendererInterface()->graphicsApi();
        bool ok = false;

        if (api != QSGRendererInterface::OpenGL) {
            // Non-OpenGL RHI (Vulkan, software, offscreen): disable DMA-BUF
            // export until VK_EXT_image_drm_format_modifier + command-buffer
            // layout transitions and frame-in-flight retirement are wired.
            if (exchange != nullptr) { exchange->setDmaBufAllowed(false); }
        } else if (frame.dmaBuf.has_value()) {
            ok = importDmaBufEgl(window, frame, *frame.dmaBuf);
            if (ok) {
                rendererPath_ = RendererPathKind::DmaBufEgl;
            } else if (exchange != nullptr) {
                // GLX or driver-rejected DRM modifier: tell ScreenVideoDecoder
                // immediately to switch to av_hwframe_transfer_data() + CPU.
                exchange->setDmaBufAllowed(false);
            }
        }

        if (!ok) {
            ok = uploadCpuPlanes(window, frame, api);
            if (ok) {
                prevDmaBufOwner_.reset();
                activeDmaBufOwner_.reset();
            }
        }

        if (ok) { generation_ = frame.generation; }
        return rendererPath_;
    }

    QSGTexture* textureY() const noexcept { return texY_.get(); }
    QSGTexture* textureUV() const noexcept { return texUV_.get(); }
    float renderMode() const noexcept { return renderMode_; }
    std::array<float, 4> yuvRange() const noexcept { return yuvRange_; }
    std::array<float, 4> uvBounds() const noexcept { return uvBounds_; }

  private:
    bool importDmaBufEgl(QQuickWindow* window, const VideoFrame& frame,
                         const DmaBufSurface& dma) noexcept {
        QOpenGLContext* glCtx = QOpenGLContext::currentContext();
        if (glCtx == nullptr || !eglProcs_.ensureResolved(glCtx)) { return false; }
        EglDisplay dpy = eglProcs_.getCurrentDisplay();
        if (dpy == nullptr || dma.planeCount < 2U) { return false; }

        QOpenGLFunctions* gl = glCtx->functions();
        const int yW = static_cast<int>(dma.codedWidth > 0U ? dma.codedWidth : frame.width);
        const int yH = static_cast<int>(dma.codedHeight > 0U ? dma.codedHeight : frame.height);
        const int uvW = (yW + 1) / 2;
        const int uvH = (yH + 1) / 2;

        auto bindPlane = [&](EglPlaneBinding& binding, const DmaBufPlane& plane, int w,
                             int h) -> bool {
            if (plane.fd < 0) { return false; }
            std::array<EglInt, 17> attrs{};
            std::size_t idx = 0U;
            attrs[idx++] = kEglWidth;
            attrs[idx++] = w;
            attrs[idx++] = kEglHeight;
            attrs[idx++] = h;
            attrs[idx++] = kEglLinuxDrmFourccExt;
            attrs[idx++] = static_cast<EglInt>(plane.drmFormat);
            attrs[idx++] = kEglDmaBufPlane0FdExt;
            attrs[idx++] = plane.fd;
            attrs[idx++] = kEglDmaBufPlane0OffsetExt;
            attrs[idx++] = static_cast<EglInt>(plane.offset);
            attrs[idx++] = kEglDmaBufPlane0PitchExt;
            attrs[idx++] = static_cast<EglInt>(plane.stride);
            if (plane.modifier != dish::source::screen::kDrmFormatModInvalid) {
                attrs[idx++] = kEglDmaBufPlane0ModLoExt;
                attrs[idx++] = static_cast<EglInt>(plane.modifier & 0xFFFFFFFFULL);
                attrs[idx++] = kEglDmaBufPlane0ModHiExt;
                attrs[idx++] = static_cast<EglInt>((plane.modifier >> 32U) & 0xFFFFFFFFULL);
            }
            attrs[idx++] = kEglNone;

            EglImageKhr img =
                eglProcs_.createImage(dpy, nullptr, kEglLinuxDmaBufExt, nullptr, attrs.data());
            if (img == nullptr) { return false; }

            if (binding.texId == 0U) { gl->glGenTextures(1, &binding.texId); }
            gl->glBindTexture(kGlTexture2D, binding.texId);
            gl->glTexParameteri(kGlTexture2D, kGlTextureMinFilter, kGlLinear);
            gl->glTexParameteri(kGlTexture2D, kGlTextureMagFilter, kGlLinear);
            gl->glTexParameteri(kGlTexture2D, kGlTextureWrapS, kGlClampToEdge);
            gl->glTexParameteri(kGlTexture2D, kGlTextureWrapT, kGlClampToEdge);
            eglProcs_.imageTargetTexture2D(kGlTexture2D, img);
            gl->glBindTexture(kGlTexture2D, 0U);

            binding.releaseImage(eglProcs_);
            binding.image = img;
            binding.display = dpy;
            return true;
        };

        const bool needRewrapY =
            texY_ == nullptr || !usingEglTextures_ || eglY_.width != yW || eglY_.height != yH;
        const bool needRewrapUV =
            texUV_ == nullptr || !usingEglTextures_ || eglUV_.width != uvW || eglUV_.height != uvH;

        if (!bindPlane(eglY_, dma.planes[0], yW, yH) ||
            !bindPlane(eglUV_, dma.planes[1], uvW, uvH)) {
            return false;
        }

        if (needRewrapY) {
            texY_.reset(QNativeInterface::QSGOpenGLTexture::fromNative(
                eglY_.texId, window, QSize(yW, yH), QQuickWindow::TextureIsOpaque));
            eglY_.width = yW;
            eglY_.height = yH;
        }
        if (needRewrapUV) {
            texUV_.reset(QNativeInterface::QSGOpenGLTexture::fromNative(
                eglUV_.texId, window, QSize(uvW, uvH), QQuickWindow::TextureIsOpaque));
            eglUV_.width = uvW;
            eglUV_.height = uvH;
        }
        usingEglTextures_ = true;
        usingGlCpuTextures_ = false;
        // Keep the current and previous VA-API/V4L2 AVFrame references alive so
        // FFmpeg's surface pool cannot overwrite a frame still in GPU flight.
        prevDmaBufOwner_ = std::move(activeDmaBufOwner_);
        activeDmaBufOwner_ = dma.owner;
        return texY_ != nullptr && texUV_ != nullptr;
    }

    bool uploadCpuPlanesOpenGl(QQuickWindow* window, const VideoFrame& frame, int yW, int yH,
                               int uvW, int uvH) {
        QOpenGLContext* glCtx = QOpenGLContext::currentContext();
        if (glCtx == nullptr) { return false; }
        QOpenGLFunctions* gl = glCtx->functions();
        if (gl == nullptr) { return false; }

        const bool want16Bit = frame.format == VideoPixelFormat::P010 && !glCtx->isOpenGLES();
        const std::uint8_t* yPtr = frame.yPlane.data();
        const std::uint8_t* uvPtr = frame.uvPlane.data();
        const bool packedY =
            frame.yStride == static_cast<std::uint32_t>(yW) * (want16Bit ? 2U : 1U);
        const bool packedUV =
            frame.uvStride == static_cast<std::uint32_t>(uvW) * (want16Bit ? 4U : 2U);

        if (frame.format == VideoPixelFormat::P010 && !want16Bit) {
            // Downshift 10-bit P010 to 8-bit on OpenGL ES without norm16.
            yuvRange_ = yuvRangeUniform(VideoPixelFormat::Nv12, frame.range);
            scratchY_.resize(static_cast<std::size_t>(yW) * static_cast<std::size_t>(yH));
            scratchUV_.resize(static_cast<std::size_t>(uvW) * static_cast<std::size_t>(uvH) * 2U);
            for (int row = 0; row < yH; ++row) {
                const auto* src = reinterpret_cast<const std::uint16_t*>(
                    frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride));
                std::uint8_t* dst = scratchY_.data() +
                                    (static_cast<std::size_t>(row) * static_cast<std::size_t>(yW));
                for (int col = 0; col < yW; ++col) {
                    dst[col] = static_cast<std::uint8_t>(src[col] >> 8U);
                }
            }
            for (int row = 0; row < uvH; ++row) {
                const auto* src = reinterpret_cast<const std::uint16_t*>(
                    frame.uvPlane.data() + (static_cast<std::size_t>(row) * frame.uvStride));
                std::uint8_t* dst = scratchUV_.data() + (static_cast<std::size_t>(row) *
                                                         static_cast<std::size_t>(uvW) * 2U);
                for (int col = 0; col < uvW * 2; ++col) {
                    dst[col] = static_cast<std::uint8_t>(src[col] >> 8U);
                }
            }
            yPtr = scratchY_.data();
            uvPtr = scratchUV_.data();
        } else if (!packedY || !packedUV) {
            const std::size_t yRowBytes = static_cast<std::size_t>(yW) * (want16Bit ? 2U : 1U);
            const std::size_t uvRowBytes = static_cast<std::size_t>(uvW) * (want16Bit ? 4U : 2U);
            scratchY_.resize(yRowBytes * static_cast<std::size_t>(yH));
            scratchUV_.resize(uvRowBytes * static_cast<std::size_t>(uvH));
            for (int row = 0; row < yH; ++row) {
                std::memcpy(scratchY_.data() + (static_cast<std::size_t>(row) * yRowBytes),
                            frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride),
                            yRowBytes);
            }
            for (int row = 0; row < uvH; ++row) {
                std::memcpy(scratchUV_.data() + (static_cast<std::size_t>(row) * uvRowBytes),
                            frame.uvPlane.data() + (static_cast<std::size_t>(row) * frame.uvStride),
                            uvRowBytes);
            }
            yPtr = scratchY_.data();
            uvPtr = scratchUV_.data();
        }

        const GlInt yInternal = want16Bit ? kGlR16 : kGlR8;
        const GlInt uvInternal = want16Bit ? kGlRg16 : kGlRg8;
        const GlEnum pixType = want16Bit ? kGlUnsignedShort : kGlUnsignedByte;

        GlInt prevAlignment = 4;
        gl->glGetIntegerv(kGlUnpackAlignment, &prevAlignment);
        gl->glPixelStorei(kGlUnpackAlignment, 1);

        auto uploadPlane = [&](PersistentGlPlane& plane, std::unique_ptr<QSGTexture>& wrapper,
                               int w, int h, GlInt internalFmt, GlEnum fmt,
                               const void* pixels) -> bool {
            const bool needAlloc = plane.texId == 0U || plane.width != w || plane.height != h ||
                                   plane.internalFormat != internalFmt;
            if (plane.texId == 0U) { gl->glGenTextures(1, &plane.texId); }
            gl->glBindTexture(kGlTexture2D, plane.texId);
            if (needAlloc) {
                gl->glTexParameteri(kGlTexture2D, kGlTextureMinFilter, kGlLinear);
                gl->glTexParameteri(kGlTexture2D, kGlTextureMagFilter, kGlLinear);
                gl->glTexParameteri(kGlTexture2D, kGlTextureWrapS, kGlClampToEdge);
                gl->glTexParameteri(kGlTexture2D, kGlTextureWrapT, kGlClampToEdge);
                gl->glTexImage2D(kGlTexture2D, 0, internalFmt, w, h, 0, fmt, pixType, pixels);
                plane.width = w;
                plane.height = h;
                plane.internalFormat = internalFmt;
            } else {
                gl->glTexSubImage2D(kGlTexture2D, 0, 0, 0, w, h, fmt, pixType, pixels);
            }
            gl->glBindTexture(kGlTexture2D, 0U);
            if (needAlloc || wrapper == nullptr || !usingGlCpuTextures_) {
                wrapper.reset(QNativeInterface::QSGOpenGLTexture::fromNative(
                    plane.texId, window, QSize(w, h), QQuickWindow::TextureIsOpaque));
            }
            return wrapper != nullptr;
        };

        const bool yOk = uploadPlane(glCpuY_, texY_, yW, yH, yInternal, kGlRed, yPtr);
        const bool uvOk = uploadPlane(glCpuUV_, texUV_, uvW, uvH, uvInternal, kGlRg, uvPtr);
        gl->glPixelStorei(kGlUnpackAlignment, prevAlignment);

        usingEglTextures_ = false;
        usingGlCpuTextures_ = yOk && uvOk;
        if (usingGlCpuTextures_) { rendererPath_ = RendererPathKind::GlUpload; }
        return usingGlCpuTextures_;
    }

    bool uploadCpuPlanes(QQuickWindow* window, const VideoFrame& frame,
                         QSGRendererInterface::GraphicsApi api) {
        if (frame.yPlane.empty() || frame.uvPlane.empty()) { return false; }
        const int yW = static_cast<int>(frame.width);
        const int yH = static_cast<int>(frame.height);
        const int uvW = (yW + 1) / 2;
        const int uvH = (yH + 1) / 2;

        if (api == QSGRendererInterface::OpenGL &&
            uploadCpuPlanesOpenGl(window, frame, yW, yH, uvW, uvH)) {
            return true;
        }

        // Public Qt 6 fallback for Vulkan / Software / offscreen RHI (zero
        // GuiPrivate required): persistent Grayscale8 Y + RGBA8888 (U in R,
        // V in G) staging images reused across frames to eliminate per-frame
        // multi-MB CPU heap churn.
        if (frame.format == VideoPixelFormat::P010) {
            yuvRange_ = yuvRangeUniform(VideoPixelFormat::Nv12, frame.range);
        }
        if (cachedYImg_.width() != yW || cachedYImg_.height() != yH ||
            cachedYImg_.format() != QImage::Format_Grayscale8) {
            cachedYImg_ = QImage(yW, yH, QImage::Format_Grayscale8);
        }
        if (frame.format == VideoPixelFormat::Nv12) {
            for (int row = 0; row < yH; ++row) {
                std::memcpy(cachedYImg_.scanLine(row),
                            frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride),
                            static_cast<std::size_t>(yW));
            }
        } else {
            for (int row = 0; row < yH; ++row) {
                const auto* src = reinterpret_cast<const std::uint16_t*>(
                    frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride));
                std::uint8_t* dst = cachedYImg_.scanLine(row);
                for (int col = 0; col < yW; ++col) {
                    dst[col] = static_cast<std::uint8_t>(src[col] >> 8U);
                }
            }
        }

        if (cachedUVImg_.width() != uvW || cachedUVImg_.height() != uvH ||
            cachedUVImg_.format() != QImage::Format_RGBA8888) {
            cachedUVImg_ = QImage(uvW, uvH, QImage::Format_RGBA8888);
        }
        for (int row = 0; row < uvH; ++row) {
            std::uint8_t* dst = cachedUVImg_.scanLine(row);
            if (frame.format == VideoPixelFormat::Nv12) {
                const std::uint8_t* src =
                    frame.uvPlane.data() + (static_cast<std::size_t>(row) * frame.uvStride);
                for (int col = 0; col < uvW; ++col) {
                    dst[(col * 4) + 0] = src[(col * 2) + 0];
                    dst[(col * 4) + 1] = src[(col * 2) + 1];
                    dst[(col * 4) + 2] = 0U;
                    dst[(col * 4) + 3] = 255U;
                }
            } else {
                const auto* src = reinterpret_cast<const std::uint16_t*>(
                    frame.uvPlane.data() + (static_cast<std::size_t>(row) * frame.uvStride));
                for (int col = 0; col < uvW; ++col) {
                    dst[(col * 4) + 0] = static_cast<std::uint8_t>(src[(col * 2) + 0] >> 8U);
                    dst[(col * 4) + 1] = static_cast<std::uint8_t>(src[(col * 2) + 1] >> 8U);
                    dst[(col * 4) + 2] = 0U;
                    dst[(col * 4) + 3] = 255U;
                }
            }
        }

        usingEglTextures_ = false;
        usingGlCpuTextures_ = false;
        texY_.reset(window->createTextureFromImage(cachedYImg_, QQuickWindow::TextureIsOpaque));
        texUV_.reset(window->createTextureFromImage(cachedUVImg_, QQuickWindow::TextureIsOpaque));
        if (texY_ != nullptr && texUV_ != nullptr) {
            rendererPath_ = RendererPathKind::RhiUpload;
            return true;
        }
        return false;
    }

    void releaseGpuResources() noexcept {
        texY_.reset();
        texUV_.reset();
        eglY_.releaseImage(eglProcs_);
        eglUV_.releaseImage(eglProcs_);
        if (QOpenGLContext* glCtx = QOpenGLContext::currentContext(); glCtx != nullptr) {
            QOpenGLFunctions* gl = glCtx->functions();
            eglY_.deleteTexture(gl);
            eglUV_.deleteTexture(gl);
            glCpuY_.deleteTexture(gl);
            glCpuUV_.deleteTexture(gl);
        }
        activeDmaBufOwner_.reset();
        prevDmaBufOwner_.reset();
        usingEglTextures_ = false;
        usingGlCpuTextures_ = false;
    }

    std::uint64_t generation_ = 0ULL;
    RendererPathKind rendererPath_ = RendererPathKind::RhiUpload;
    float renderMode_ = 0.0F;
    std::array<float, 4> yuvRange_{16.0F / 255.0F, 255.0F / 219.0F, 128.0F / 255.0F,
                                   255.0F / 224.0F};
    std::array<float, 4> uvBounds_{0.0F, 0.0F, 1.0F, 1.0F};

    std::unique_ptr<QSGTexture> texY_;
    std::unique_ptr<QSGTexture> texUV_;
    bool usingEglTextures_ = false;
    bool usingGlCpuTextures_ = false;

    EglDmaBufProcs eglProcs_;
    EglPlaneBinding eglY_;
    EglPlaneBinding eglUV_;
    std::shared_ptr<void> activeDmaBufOwner_;
    std::shared_ptr<void> prevDmaBufOwner_;

    PersistentGlPlane glCpuY_;
    PersistentGlPlane glCpuUV_;
    std::vector<std::uint8_t> scratchY_;
    std::vector<std::uint8_t> scratchUV_;
    QImage cachedYImg_;
    QImage cachedUVImg_;
};

class Nv12VideoShader final : public QSGMaterialShader {
  public:
    Nv12VideoShader() {
        setShaderFileName(VertexStage, QStringLiteral(":/shaders/screen_nv12.vert.qsb"));
        setShaderFileName(FragmentStage, QStringLiteral(":/shaders/screen_nv12.frag.qsb"));
    }

    bool updateUniformData(RenderState& state, QSGMaterial* newMaterial,
                           QSGMaterial* /*oldMaterial*/) override {
        auto* mat = static_cast<Nv12VideoMaterial*>(newMaterial);
        QByteArray* buf = state.uniformData();
        if (buf == nullptr || static_cast<std::size_t>(buf->size()) < sizeof(Nv12UniformBlock)) {
            return false;
        }
        Nv12UniformBlock block{};
        const QMatrix4x4 combined = state.combinedMatrix();
        std::memcpy(block.matrix.data(), combined.constData(), sizeof(block.matrix));
        block.opacity = state.opacity();
        block.renderMode = mat->renderMode();
        block.yuvRange = mat->yuvRange();
        block.uvBounds = mat->uvBounds();
        std::memcpy(buf->data(), &block, sizeof(block));
        return true;
    }

    void updateSampledImage(RenderState&, int binding, QSGTexture** texture,
                            QSGMaterial* newMaterial, QSGMaterial* /*oldMaterial*/) override {
        auto* mat = static_cast<Nv12VideoMaterial*>(newMaterial);
        if (binding == 1) {
            *texture = mat->textureY();
        } else if (binding == 2) {
            *texture = mat->textureUV();
        }
    }
};

QSGMaterialShader* Nv12VideoMaterial::createShader(QSGRendererInterface::RenderMode) const {
    return new Nv12VideoShader();
}

struct VideoRootNode final : public QSGNode {
    QSGSimpleRectNode* bgNode = nullptr;
    QSGGeometryNode* videoNode = nullptr;
    Nv12VideoMaterial* material = nullptr;
    bool videoAttached = false;

    VideoRootNode() {
        bgNode = new QSGSimpleRectNode();
        bgNode->setColor(QColor::fromRgb(DishTokens::kDark.pictureGround));
        appendChildNode(bgNode);

        auto* geom = new QSGGeometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4);
        geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
        material = new Nv12VideoMaterial();

        videoNode = new QSGGeometryNode();
        videoNode->setGeometry(geom);
        videoNode->setFlag(QSGNode::OwnsGeometry);
        videoNode->setMaterial(material);
        videoNode->setFlag(QSGNode::OwnsMaterial);
    }

    ~VideoRootNode() override {
        if (!videoAttached) { delete videoNode; }
    }
};

} // namespace

ScreenVideoItem::ScreenVideoItem(QQuickItem* parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
}

void ScreenVideoItem::setSharedExchange(VideoFrameExchange* exchange) noexcept {
    gSharedExchange.store(exchange, std::memory_order_release);
}

VideoFrameExchange* ScreenVideoItem::sharedExchange() noexcept {
    return gSharedExchange.load(std::memory_order_acquire);
}

void ScreenVideoItem::notifyFrameAvailable() { update(); }

void ScreenVideoItem::setFrameMetadata(int width, int height, const QString& path, bool hdrActive) {
    const bool nowHasFrame = width > 0 && height > 0;
    if (hasFrame_ != nowHasFrame) {
        hasFrame_ = nowHasFrame;
        Q_EMIT hasFrameChanged();
    }
    if (videoWidth_ != width || videoHeight_ != height) {
        videoWidth_ = width;
        videoHeight_ = height;
        Q_EMIT frameSizeChanged();
    }
    if (rendererPath_ != path) {
        rendererPath_ = path;
        Q_EMIT rendererPathChanged();
    }
    if (hdrActive_ != hdrActive) {
        hdrActive_ = hdrActive;
        Q_EMIT hdrActiveChanged();
    }
}

QSGNode* ScreenVideoItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
    auto* root = static_cast<VideoRootNode*>(oldNode);
    if (root == nullptr) { root = new VideoRootNode(); }

    const QRectF bounds(0.0, 0.0, width(), height());
    root->bgNode->setRect(bounds);

    VideoFrameExchange* exchange = sharedExchange();
    if (exchange != nullptr && window() != nullptr &&
        window()->rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL) {
        exchange->setDmaBufAllowed(false);
    }

    const VideoFrame* frame = exchange != nullptr ? exchange->acquireLatest() : nullptr;

    if (frame == nullptr || !frame->valid()) {
        if (root->videoAttached) {
            root->removeChildNode(root->videoNode);
            root->videoAttached = false;
        }
        if (lastPostedHasFrame_) {
            lastPostedHasFrame_ = false;
            lastPostedWidth_ = 0;
            lastPostedHeight_ = 0;
            lastPostedHdrActive_ = false;
            lastPostedPath_ = PostedPath::None;
            QMetaObject::invokeMethod(
                this, [this] { setFrameMetadata(0, 0, QString(), false); }, Qt::QueuedConnection);
        }
        return root;
    }

    const RendererPathKind pathKind = root->material->syncFrame(window(), exchange, *frame);
    if (root->material->textureY() == nullptr || root->material->textureUV() == nullptr) {
        if (root->videoAttached) {
            root->removeChildNode(root->videoNode);
            root->videoAttached = false;
        }
        return root;
    }

    if (!root->videoAttached) {
        root->appendChildNode(root->videoNode);
        root->videoAttached = true;
    }
    const QRectF fitted =
        aspectFitRect(bounds, static_cast<int>(frame->width), static_cast<int>(frame->height));
    QSGGeometry::updateTexturedRectGeometry(root->videoNode->geometry(), fitted,
                                            QRectF(0.0, 0.0, 1.0, 1.0));
    root->videoNode->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);

    const int fw = static_cast<int>(frame->width);
    const int fh = static_cast<int>(frame->height);
    const bool hdrNow = frame->isHdr10();
    const PostedPath postedPath = [&] {
        switch (pathKind) {
        case RendererPathKind::DmaBufEgl:
            return PostedPath::DmaBufEgl;
        case RendererPathKind::GlUpload:
            return PostedPath::GlUpload;
        case RendererPathKind::RhiUpload:
            return PostedPath::RhiUpload;
        }
        return PostedPath::RhiUpload;
    }();

    // Only post to the GUI thread when metadata actually transitions, keeping
    // the 60-240 Hz render hot path free of queued QMetaCallEvent allocations
    // and Qt event-queue mutex locks.
    if (!lastPostedHasFrame_ || fw != lastPostedWidth_ || fh != lastPostedHeight_ ||
        postedPath != lastPostedPath_ || hdrNow != lastPostedHdrActive_) {
        lastPostedHasFrame_ = true;
        lastPostedWidth_ = fw;
        lastPostedHeight_ = fh;
        lastPostedPath_ = postedPath;
        lastPostedHdrActive_ = hdrNow;
        const QString path = rendererPathString(pathKind);
        QMetaObject::invokeMethod(
            this, [this, fw, fh, path, hdrNow] { setFrameMetadata(fw, fh, path, hdrNow); },
            Qt::QueuedConnection);
    }

    return root;
}

} // namespace dish::qml
