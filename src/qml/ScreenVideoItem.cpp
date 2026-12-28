// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ScreenVideoItem.h"

#include "UI/DishTokens.h"
#include "core/screen/HdrColorMath.h"
#include "source/screen/VideoFrameSurface.h"
#include "source/screen/WaylandVideoHints.h"

#include <QColor>
#include <QColorSpace>
#include <QCursor>
#include <QImage>
#include <QMetaObject>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QPixmap>
#include <QPointer>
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
#ifdef DISH_HAS_QRHI
#include <rhi/qrhi.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace dish::qml {

namespace {

using dish::source::screen::DmaBufLease;
using dish::source::screen::DmaBufPlane;
using dish::source::screen::DmaBufSurface;
using dish::source::screen::VideoColorRange;
using dish::source::screen::VideoFrame;
using dish::source::screen::VideoFrameExchange;
using dish::source::screen::VideoPixelFormat;

std::atomic<VideoFrameExchange*> gSharedExchange{nullptr};
// GUI-thread-only registry of live ScreenVideoItem instances for direct C++
// repaint coalescing without per-frame QML JS hops.
std::vector<ScreenVideoItem*>& activeVideoItems() {
    static std::vector<ScreenVideoItem*> items;
    return items;
}

QString rendererPathToString(ScreenVideoItem::RendererPath path) {
    switch (path) {
    case ScreenVideoItem::RendererPath::None:
        return {};
    case ScreenVideoItem::RendererPath::DmaBufEgl:
        return QStringLiteral("dmabuf-egl");
    case ScreenVideoItem::RendererPath::GlUpload:
        return QStringLiteral("gl-upload");
    case ScreenVideoItem::RendererPath::RhiUpload:
        return QStringLiteral("rhi-upload");
    }
    return {};
}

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

void detectWindowSwapChain(QQuickWindow* window, dish::screen::SwapChainColorSpace& swapChain,
                           bool& displayHdrActive) noexcept {
    swapChain = dish::screen::SwapChainColorSpace::Sdr;
    displayHdrActive = false;
    if (window == nullptr) { return; }
    // Gamescope frog_color_managed_surface or Qt < 6.10 wp_color_manager_v1
    // may tag an 8-bit/10-bit Wayland surface directly as ST.2084 PQ without
    // QSurfaceFormat reporting Bt2100Pq. Honor that active surface tag so
    // selectDisplayRenderMode outputs PassThroughPq instead of tone-mapping
    // into SDR (which Gamescope would then double-HDR10).
    if (dish::source::screen::isSurfaceTaggedPq(window)) {
        swapChain = dish::screen::SwapChainColorSpace::Hdr10PqBt2020;
        displayHdrActive = true;
        return;
    }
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

#ifdef DISH_HAS_QRHI
// Persistent QSGTexture wrapper over an owned QRhiTexture so Vulkan/non-GL RHI
// uploads update GPU memory in-place via QRhiResourceUpdateBatch::uploadTexture
// (supporting R8/RG8 for NV12 and R16/RG16 for 10-bit P010 HDR10) instead of
// destroying and recreating textures on every frame.
class PersistentRhiTexture final : public QSGTexture {
  public:
    explicit PersistentRhiTexture(QRhiTexture* tex) : tex_(tex) {
        setFiltering(QSGTexture::Linear);
        setHorizontalWrapMode(QSGTexture::ClampToEdge);
        setVerticalWrapMode(QSGTexture::ClampToEdge);
    }

    ~PersistentRhiTexture() override { delete tex_; }

    qint64 comparisonKey() const override { return reinterpret_cast<qint64>(tex_); }
    QRhiTexture* rhiTexture() const override { return tex_; }
    QSize textureSize() const override { return tex_ != nullptr ? tex_->pixelSize() : QSize(); }
    bool hasAlphaChannel() const override { return false; }
    bool hasMipmaps() const override { return false; }

    QRhiTexture::Format format() const noexcept {
        return tex_ != nullptr ? tex_->format() : QRhiTexture::UnknownFormat;
    }

  private:
    QRhiTexture* tex_ = nullptr;
};
#endif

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
    // active renderer path tag (plain enum, zero QString allocs per frame).
    ScreenVideoItem::RendererPath syncFrame(QQuickWindow* window, VideoFrameExchange* exchange,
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
        const std::uint32_t texW =
            (frame.dmaBuf.has_value() && frame.dmaBuf->codedWidth >= frame.width &&
             frame.dmaBuf->codedWidth > 0U)
                ? frame.dmaBuf->codedWidth
                : frame.width;
        const std::uint32_t texH =
            (frame.dmaBuf.has_value() && frame.dmaBuf->codedHeight >= frame.height &&
             frame.dmaBuf->codedHeight > 0U)
                ? frame.dmaBuf->codedHeight
                : frame.height;
        const std::uint32_t visW = frame.effectiveVisibleWidth();
        const std::uint32_t visH = frame.effectiveVisibleHeight();
        if (texW > 0U && texH > 0U && visW > 0U && visH > 0U) {
            uvBounds_[0] = static_cast<float>(frame.cropX) / static_cast<float>(texW);
            uvBounds_[1] = static_cast<float>(frame.cropY) / static_cast<float>(texH);
            uvBounds_[2] = static_cast<float>(visW) / static_cast<float>(texW);
            uvBounds_[3] = static_cast<float>(visH) / static_cast<float>(texH);
        } else {
            uvBounds_ = {0.0F, 0.0F, 1.0F, 1.0F};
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
                rendererPath_ = ScreenVideoItem::RendererPath::DmaBufEgl;
            } else if (exchange != nullptr) {
                // GLX or driver-rejected DRM modifier: tell ScreenVideoDecoder
                // immediately to switch to av_hwframe_transfer_data() + CPU.
                exchange->setDmaBufAllowed(false);
            }
        }

        if (!ok) {
            ok = uploadCpuPlanes(window, frame, api);
            if (ok) {
                prevDmaBufLease_.reset();
                activeDmaBufLease_.reset();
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

#ifdef DISH_HAS_QRHI
    void commitPendingRhiUpload(int binding, QRhiResourceUpdateBatch* batch) {
        if (batch == nullptr) { return; }
        if (binding == 1 && rhiYDirty_ && usingRhiTextures_ && texY_ != nullptr) {
            rhiYDirty_ = false;
            if (QRhiTexture* rhiTex = texY_->rhiTexture(); rhiTex != nullptr) {
                QRhiTextureSubresourceUploadDescription subres(rhiYStaging_);
                subres.setDataStride(rhiYStride_);
                batch->uploadTexture(
                    rhiTex, QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, subres)));
            }
        } else if (binding == 2 && rhiUVDirty_ && usingRhiTextures_ && texUV_ != nullptr) {
            rhiUVDirty_ = false;
            if (QRhiTexture* rhiTex = texUV_->rhiTexture(); rhiTex != nullptr) {
                QRhiTextureSubresourceUploadDescription subres(rhiUVStaging_);
                subres.setDataStride(rhiUVStride_);
                batch->uploadTexture(
                    rhiTex, QRhiTextureUploadDescription(QRhiTextureUploadEntry(0, 0, subres)));
            }
        }
    }
#endif

  private:
    struct EglCachedImage {
        std::uint64_t poolEpoch = 0ULL;
        std::uint64_t surfaceId = 0ULL;
        std::uint32_t drmFormat = 0U;
        std::uint32_t offset = 0U;
        std::uint32_t stride = 0U;
        std::uint64_t modifier = dish::source::screen::kDrmFormatModInvalid;
        int width = 0;
        int height = 0;
        EglImageKhr image = nullptr;
        EglDisplay display = nullptr;
    };

    static constexpr std::size_t kEglImageCacheSlots = 32U;

    void flushEglImageCaches() noexcept {
        for (auto& c : eglYCache_) {
            if (c.image != nullptr && c.display != nullptr && eglProcs_.destroyImage != nullptr) {
                eglProcs_.destroyImage(c.display, c.image);
            }
            c = EglCachedImage{};
        }
        for (auto& c : eglUVCache_) {
            if (c.image != nullptr && c.display != nullptr && eglProcs_.destroyImage != nullptr) {
                eglProcs_.destroyImage(c.display, c.image);
            }
            c = EglCachedImage{};
        }
        eglYEvictCursor_ = 0U;
        eglUVEvictCursor_ = 0U;
        cachedPoolEpoch_ = 0ULL;
    }

    bool importDmaBufEgl(QQuickWindow* window, const VideoFrame& frame,
                         const DmaBufSurface& dma) noexcept {
        QOpenGLContext* glCtx = QOpenGLContext::currentContext();
        if (glCtx == nullptr || !eglProcs_.ensureResolved(glCtx)) { return false; }
        EglDisplay dpy = eglProcs_.getCurrentDisplay();
        if (dpy == nullptr || dma.planeCount < 2U) { return false; }

        // Immediately release cached EGLImageKHR handles whenever the decoder
        // pool epoch advances so old GEM BOs are never pinned across reconnects
        // or resolution changes.
        if (cachedPoolEpoch_ != 0ULL && dma.poolEpoch != cachedPoolEpoch_) {
            flushEglImageCaches();
        }
        if (dma.poolEpoch != 0ULL) { cachedPoolEpoch_ = dma.poolEpoch; }

        QOpenGLFunctions* gl = glCtx->functions();
        const int yW = static_cast<int>(dma.codedWidth > 0U ? dma.codedWidth : frame.width);
        const int yH = static_cast<int>(dma.codedHeight > 0U ? dma.codedHeight : frame.height);
        const int uvW = (yW + 1) / 2;
        const int uvH = (yH + 1) / 2;

        const bool cacheable = dma.surfaceId != 0ULL && dma.poolEpoch != 0ULL;

        auto bindPlane =
            [&](EglPlaneBinding& binding, std::array<EglCachedImage, kEglImageCacheSlots>& cache,
                std::size_t& evictCursor, const DmaBufPlane& plane, int w, int h) -> bool {
            if (plane.fd < 0) { return false; }

            // Reuse cached EGLImageKHR only when the underlying hardware buffer
            // identity (poolEpoch, surfaceId) AND geometry/modifier all match.
            EglImageKhr img = nullptr;
            bool cacheHit = false;
            if (cacheable) {
                for (const EglCachedImage& entry : cache) {
                    if (entry.image != nullptr && entry.display == dpy &&
                        entry.poolEpoch == dma.poolEpoch && entry.surfaceId == dma.surfaceId &&
                        entry.drmFormat == plane.drmFormat && entry.offset == plane.offset &&
                        entry.stride == plane.stride && entry.modifier == plane.modifier &&
                        entry.width == w && entry.height == h) {
                        img = entry.image;
                        cacheHit = true;
                        break;
                    }
                }
            }

            if (!cacheHit) {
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

                img =
                    eglProcs_.createImage(dpy, nullptr, kEglLinuxDmaBufExt, nullptr, attrs.data());
                if (img == nullptr) { return false; }

                if (cacheable) {
                    std::size_t targetSlot = kEglImageCacheSlots;
                    for (std::size_t s = 0U; s < kEglImageCacheSlots; ++s) {
                        if (cache[s].image == nullptr) {
                            targetSlot = s;
                            break;
                        }
                    }
                    if (targetSlot == kEglImageCacheSlots) {
                        targetSlot = evictCursor;
                        evictCursor = (evictCursor + 1U) % kEglImageCacheSlots;
                    }
                    EglCachedImage& entry = cache[targetSlot];
                    if (entry.image != nullptr && entry.display != nullptr &&
                        eglProcs_.destroyImage != nullptr) {
                        eglProcs_.destroyImage(entry.display, entry.image);
                    }
                    entry = EglCachedImage{dma.poolEpoch,
                                           dma.surfaceId,
                                           plane.drmFormat,
                                           plane.offset,
                                           plane.stride,
                                           plane.modifier,
                                           w,
                                           h,
                                           img,
                                           dpy};
                }
            }

            if (binding.texId == 0U) { gl->glGenTextures(1, &binding.texId); }
            gl->glBindTexture(kGlTexture2D, binding.texId);
            gl->glTexParameteri(kGlTexture2D, kGlTextureMinFilter, kGlLinear);
            gl->glTexParameteri(kGlTexture2D, kGlTextureMagFilter, kGlLinear);
            gl->glTexParameteri(kGlTexture2D, kGlTextureWrapS, kGlClampToEdge);
            gl->glTexParameteri(kGlTexture2D, kGlTextureWrapT, kGlClampToEdge);
            eglProcs_.imageTargetTexture2D(kGlTexture2D, img);
            gl->glBindTexture(kGlTexture2D, 0U);

            if (!cacheable) {
                binding.releaseImage(eglProcs_);
                binding.image = img;
                binding.display = dpy;
            }
            return true;
        };

        const bool needRewrapY =
            texY_ == nullptr || !usingEglTextures_ || eglY_.width != yW || eglY_.height != yH;
        const bool needRewrapUV =
            texUV_ == nullptr || !usingEglTextures_ || eglUV_.width != uvW || eglUV_.height != uvH;

        if (!bindPlane(eglY_, eglYCache_, eglYEvictCursor_, dma.planes[0], yW, yH) ||
            !bindPlane(eglUV_, eglUVCache_, eglUVEvictCursor_, dma.planes[1], uvW, uvH)) {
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
        usingRhiTextures_ = false;
        // Keep the current and previous VA-API/V4L2 AVFrame leases alive so
        // FFmpeg's surface pool cannot overwrite a frame still in GPU flight.
        prevDmaBufLease_ = std::move(activeDmaBufLease_);
        activeDmaBufLease_ = dma.lease;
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
        usingRhiTextures_ = false;
        if (usingGlCpuTextures_) { rendererPath_ = ScreenVideoItem::RendererPath::GlUpload; }
        return usingGlCpuTextures_;
    }

#ifdef DISH_HAS_QRHI
    bool uploadCpuPlanesRhi(QQuickWindow* window, const VideoFrame& frame, int yW, int yH, int uvW,
                            int uvH) {
        QRhi* rhi = window != nullptr ? window->rhi() : nullptr;
        if (rhi == nullptr) { return false; }

        const bool want16Bit = frame.format == VideoPixelFormat::P010 &&
                               rhi->isTextureFormatSupported(QRhiTexture::R16) &&
                               rhi->isTextureFormatSupported(QRhiTexture::RG16);
        const bool useRg8 = !want16Bit && rhi->isTextureFormatSupported(QRhiTexture::RG8);
        const QRhiTexture::Format yFmt = want16Bit ? QRhiTexture::R16 : QRhiTexture::R8;
        const QRhiTexture::Format uvFmt =
            want16Bit ? QRhiTexture::RG16 : (useRg8 ? QRhiTexture::RG8 : QRhiTexture::RGBA8);
        if (!rhi->isTextureFormatSupported(yFmt) || !rhi->isTextureFormatSupported(uvFmt)) {
            return false;
        }
        if (frame.format == VideoPixelFormat::P010 && !want16Bit) {
            yuvRange_ = yuvRangeUniform(VideoPixelFormat::Nv12, frame.range);
        }

        auto ensureTex = [&](std::unique_ptr<QSGTexture>& slot, QRhiTexture::Format fmt, int w,
                             int h) -> bool {
            const auto* existing =
                usingRhiTextures_ ? static_cast<const PersistentRhiTexture*>(slot.get()) : nullptr;
            if (existing != nullptr && existing->rhiTexture() != nullptr &&
                existing->format() == fmt && existing->textureSize() == QSize(w, h)) {
                return true;
            }
            QRhiTexture* raw = rhi->newTexture(fmt, QSize(w, h), 1, QRhiTexture::Flags{});
            if (raw == nullptr || !raw->create()) {
                delete raw;
                slot.reset();
                return false;
            }
            slot = std::make_unique<PersistentRhiTexture>(raw);
            return true;
        };

        if (!ensureTex(texY_, yFmt, yW, yH) || !ensureTex(texUV_, uvFmt, uvW, uvH)) {
            usingRhiTextures_ = false;
            return false;
        }

        const auto yRowBytes = static_cast<std::size_t>(yW) * (want16Bit ? 2U : 1U);
        const auto yTotal = yRowBytes * static_cast<std::size_t>(yH);
        if (static_cast<std::size_t>(rhiYStaging_.size()) != yTotal) {
            rhiYStaging_.resize(static_cast<qsizetype>(yTotal));
        }
        auto* yDstBase = reinterpret_cast<std::uint8_t*>(rhiYStaging_.data());
        if (frame.format == VideoPixelFormat::P010 && !want16Bit) {
            for (int row = 0; row < yH; ++row) {
                const auto* src = reinterpret_cast<const std::uint16_t*>(
                    frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride));
                std::uint8_t* dst = yDstBase + (static_cast<std::size_t>(row) * yRowBytes);
                for (int col = 0; col < yW; ++col) {
                    dst[col] = static_cast<std::uint8_t>(
                        (static_cast<std::uint32_t>(src[col]) >> 8U) & 0xFFU);
                }
            }
        } else {
            for (int row = 0; row < yH; ++row) {
                std::memcpy(yDstBase + (static_cast<std::size_t>(row) * yRowBytes),
                            frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride),
                            yRowBytes);
            }
        }
        rhiYStride_ = static_cast<quint32>(yRowBytes);

        const std::size_t uvPixelBytes = want16Bit ? 4U : (useRg8 ? 2U : 4U);
        const std::size_t uvRowBytes = static_cast<std::size_t>(uvW) * uvPixelBytes;
        const std::size_t uvTotal = uvRowBytes * static_cast<std::size_t>(uvH);
        if (static_cast<std::size_t>(rhiUVStaging_.size()) != uvTotal) {
            rhiUVStaging_.resize(static_cast<qsizetype>(uvTotal));
        }
        auto* uvDstBase = reinterpret_cast<std::uint8_t*>(rhiUVStaging_.data());
        if (want16Bit || (frame.format == VideoPixelFormat::Nv12 && useRg8)) {
            for (int row = 0; row < uvH; ++row) {
                std::memcpy(uvDstBase + (static_cast<std::size_t>(row) * uvRowBytes),
                            frame.uvPlane.data() + (static_cast<std::size_t>(row) * frame.uvStride),
                            uvRowBytes);
            }
        } else if (useRg8) {
            for (int row = 0; row < uvH; ++row) {
                const auto* src = reinterpret_cast<const std::uint16_t*>(
                    frame.uvPlane.data() + (static_cast<std::size_t>(row) * frame.uvStride));
                std::uint8_t* dst = uvDstBase + (static_cast<std::size_t>(row) * uvRowBytes);
                for (int col = 0; col < uvW * 2; ++col) {
                    dst[col] = static_cast<std::uint8_t>(
                        (static_cast<std::uint32_t>(src[col]) >> 8U) & 0xFFU);
                }
            }
        } else {
            for (int row = 0; row < uvH; ++row) {
                std::uint8_t* dst = uvDstBase + (static_cast<std::size_t>(row) * uvRowBytes);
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
                        dst[(col * 4) + 0] = static_cast<std::uint8_t>(
                            (static_cast<std::uint32_t>(src[(col * 2) + 0]) >> 8U) & 0xFFU);
                        dst[(col * 4) + 1] = static_cast<std::uint8_t>(
                            (static_cast<std::uint32_t>(src[(col * 2) + 1]) >> 8U) & 0xFFU);
                        dst[(col * 4) + 2] = 0U;
                        dst[(col * 4) + 3] = 255U;
                    }
                }
            }
        }
        rhiUVStride_ = static_cast<quint32>(uvRowBytes);

        usingEglTextures_ = false;
        usingGlCpuTextures_ = false;
        usingRhiTextures_ = true;
        rhiYDirty_ = true;
        rhiUVDirty_ = true;
        rendererPath_ = ScreenVideoItem::RendererPath::RhiUpload;
        return true;
    }
#endif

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

#ifdef DISH_HAS_QRHI
        if (uploadCpuPlanesRhi(window, frame, yW, yH, uvW, uvH)) { return true; }
#endif

        // Public Qt 6 fallback for Vulkan / Software / offscreen RHI (zero
        // GuiPrivate required): reuse persistent QImages resized only when
        // dimensions change, and release prior QSGTextures first so cached
        // image buffers stay uniquely referenced (zero CoW reallocation).
        if (frame.format == VideoPixelFormat::P010) {
            yuvRange_ = yuvRangeUniform(VideoPixelFormat::Nv12, frame.range);
        }
        texY_.reset();
        texUV_.reset();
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
        usingRhiTextures_ = false;
        texY_.reset(window->createTextureFromImage(cachedYImg_, QQuickWindow::TextureIsOpaque));
        texUV_.reset(window->createTextureFromImage(cachedUVImg_, QQuickWindow::TextureIsOpaque));
        if (texY_ != nullptr && texUV_ != nullptr) {
            rendererPath_ = ScreenVideoItem::RendererPath::RhiUpload;
            return true;
        }
        return false;
    }

    void releaseGpuResources() noexcept {
        texY_.reset();
        texUV_.reset();
        flushEglImageCaches();
        eglY_.releaseImage(eglProcs_);
        eglUV_.releaseImage(eglProcs_);
        if (QOpenGLContext* glCtx = QOpenGLContext::currentContext(); glCtx != nullptr) {
            QOpenGLFunctions* gl = glCtx->functions();
            eglY_.deleteTexture(gl);
            eglUV_.deleteTexture(gl);
            glCpuY_.deleteTexture(gl);
            glCpuUV_.deleteTexture(gl);
        }
        activeDmaBufLease_.reset();
        prevDmaBufLease_.reset();
        usingEglTextures_ = false;
        usingGlCpuTextures_ = false;
        usingRhiTextures_ = false;
        rhiYDirty_ = false;
        rhiUVDirty_ = false;
    }

    std::uint64_t generation_ = 0ULL;
    ScreenVideoItem::RendererPath rendererPath_ = ScreenVideoItem::RendererPath::RhiUpload;
    float renderMode_ = 0.0F;
    std::array<float, 4> yuvRange_{16.0F / 255.0F, 255.0F / 219.0F, 128.0F / 255.0F,
                                   255.0F / 224.0F};
    std::array<float, 4> uvBounds_{0.0F, 0.0F, 1.0F, 1.0F};

    std::unique_ptr<QSGTexture> texY_;
    std::unique_ptr<QSGTexture> texUV_;
    QImage cachedYImg_;
    QImage cachedUVImg_;
    bool usingEglTextures_ = false;
    bool usingGlCpuTextures_ = false;
    bool usingRhiTextures_ = false;
    bool rhiYDirty_ = false;
    bool rhiUVDirty_ = false;
#ifdef DISH_HAS_QRHI
    QByteArray rhiYStaging_;
    QByteArray rhiUVStaging_;
    quint32 rhiYStride_ = 0U;
    quint32 rhiUVStride_ = 0U;
#endif

    EglDmaBufProcs eglProcs_;
    EglPlaneBinding eglY_;
    EglPlaneBinding eglUV_;
    std::array<EglCachedImage, kEglImageCacheSlots> eglYCache_{};
    std::array<EglCachedImage, kEglImageCacheSlots> eglUVCache_{};
    std::size_t eglYEvictCursor_ = 0U;
    std::size_t eglUVEvictCursor_ = 0U;
    std::uint64_t cachedPoolEpoch_ = 0ULL;
    DmaBufLease activeDmaBufLease_;
    DmaBufLease prevDmaBufLease_;

    PersistentGlPlane glCpuY_;
    PersistentGlPlane glCpuUV_;
    std::vector<std::uint8_t> scratchY_;
    std::vector<std::uint8_t> scratchUV_;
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

    void updateSampledImage(RenderState& state, int binding, QSGTexture** texture,
                            QSGMaterial* newMaterial, QSGMaterial* /*oldMaterial*/) override {
        auto* mat = static_cast<Nv12VideoMaterial*>(newMaterial);
#ifdef DISH_HAS_QRHI
        mat->commitPendingRhiUpload(binding, state.resourceUpdateBatch());
#else
        Q_UNUSED(state);
#endif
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
    activeVideoItems().push_back(this);
}

ScreenVideoItem::~ScreenVideoItem() {
    auto& items = activeVideoItems();
    items.erase(std::remove(items.begin(), items.end(), this), items.end());
}

void ScreenVideoItem::setSharedExchange(VideoFrameExchange* exchange) noexcept {
    gSharedExchange.store(exchange, std::memory_order_release);
}

VideoFrameExchange* ScreenVideoItem::sharedExchange() noexcept {
    return gSharedExchange.load(std::memory_order_acquire);
}

void ScreenVideoItem::notifyFrameAvailable() {
    syncRemoteCursor();
    if (!updatePending_.exchange(true, std::memory_order_acq_rel)) { update(); }
}

void ScreenVideoItem::syncRemoteCursor() {
    VideoFrameExchange* exchange = sharedExchange();
    if (exchange == nullptr) { return; }
    const std::uint32_t ver = exchange->cursorMailbox().version();
    if (ver == lastCursorMailboxVersion_) { return; }
    dish::screen::CursorShapeSnapshot snap{};
    if (!exchange->cursorMailbox().read(snap)) { return; }
    lastCursorMailboxVersion_ = ver;

    if (!snap.active) {
        if (hasRemoteCursor_) {
            hasRemoteCursor_ = false;
            unsetCursor();
            Q_EMIT hasRemoteCursorChanged();
        }
        return;
    }

    if (!snap.visible) {
        setCursor(QCursor(Qt::BlankCursor));
    } else if (!snap.isCustomRgba) {
        Qt::CursorShape shape = Qt::ArrowCursor;
        switch (snap.standardShapeId) {
        case dish::screen::kCursorStandardIBeam:
            shape = Qt::IBeamCursor;
            break;
        case dish::screen::kCursorStandardHand:
            shape = Qt::PointingHandCursor;
            break;
        case dish::screen::kCursorStandardWait:
            shape = Qt::WaitCursor;
            break;
        case dish::screen::kCursorStandardCrosshair:
            shape = Qt::CrossCursor;
            break;
        case dish::screen::kCursorStandardResizeNS:
            shape = Qt::SizeVerCursor;
            break;
        case dish::screen::kCursorStandardResizeEW:
            shape = Qt::SizeHorCursor;
            break;
        case dish::screen::kCursorStandardResizeNESW:
            shape = Qt::SizeBDiagCursor;
            break;
        case dish::screen::kCursorStandardResizeNWSE:
            shape = Qt::SizeFDiagCursor;
            break;
        case dish::screen::kCursorStandardMove:
            shape = Qt::SizeAllCursor;
            break;
        case dish::screen::kCursorStandardNotAllowed:
            shape = Qt::ForbiddenCursor;
            break;
        case dish::screen::kCursorStandardArrow:
        default:
            shape = Qt::ArrowCursor;
            break;
        }
        setCursor(QCursor(shape));
    } else if (snap.width > 0U && snap.height > 0U &&
               snap.rgbaBytes >= static_cast<std::uint32_t>(snap.width) *
                                     static_cast<std::uint32_t>(snap.height) * 4U &&
               snap.shapeGen != lastCustomCursorGen_) {
        const QImage img(snap.rgba.data(), static_cast<int>(snap.width),
                         static_cast<int>(snap.height), static_cast<qsizetype>(snap.width) * 4,
                         QImage::Format_RGBA8888);
        setCursor(QCursor(QPixmap::fromImage(img), static_cast<int>(snap.hotspotX),
                          static_cast<int>(snap.hotspotY)));
        lastCustomCursorGen_ = snap.shapeGen;
    }

    if (!hasRemoteCursor_) {
        hasRemoteCursor_ = true;
        Q_EMIT hasRemoteCursorChanged();
    }
    ++remoteCursorRevision_;
    Q_EMIT remoteCursorRevisionChanged();
}

void ScreenVideoItem::applyRemoteCursorTo(QObject* itemObj) const {
    auto* target = qobject_cast<QQuickItem*>(itemObj);
    if (target == nullptr) { return; }
    if (hasRemoteCursor_) {
        target->setCursor(cursor());
    } else {
        target->unsetCursor();
    }
}

void ScreenVideoItem::clearRemoteCursor(QObject* itemObj) {
    unsetCursor();
    if (auto* target = qobject_cast<QQuickItem*>(itemObj); target != nullptr) {
        target->unsetCursor();
    }
    if (hasRemoteCursor_) {
        hasRemoteCursor_ = false;
        Q_EMIT hasRemoteCursorChanged();
    }
}

void ScreenVideoItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) { updateVideoRect(); }
}

void ScreenVideoItem::updateVideoRect() {
    const QRectF bounds(0.0, 0.0, width(), height());
    const QRectF next = (videoWidth_ > 0 && videoHeight_ > 0)
                            ? aspectFitRect(bounds, videoWidth_, videoHeight_)
                            : bounds;
    if (videoRect_ != next) {
        videoRect_ = next;
        Q_EMIT videoRectChanged();
    }
}

void ScreenVideoItem::notifyActiveItems() {
    for (ScreenVideoItem* item : activeVideoItems()) {
        if (item != nullptr) { item->notifyFrameAvailable(); }
    }
}

void ScreenVideoItem::setFrameMetadata(int width, int height, RendererPath path, bool hdrActive) {
    const bool nowHasFrame = width > 0 && height > 0;
    if (hasFrame_ != nowHasFrame) {
        hasFrame_ = nowHasFrame;
        Q_EMIT hasFrameChanged();
    }
    if (videoWidth_ != width || videoHeight_ != height) {
        videoWidth_ = width;
        videoHeight_ = height;
        Q_EMIT frameSizeChanged();
        updateVideoRect();
    }
    const QString pathText = rendererPathToString(path);
    if (rendererPath_ != pathText) {
        rendererPath_ = pathText;
        Q_EMIT rendererPathChanged();
    }
    if (hdrActive_ != hdrActive) {
        hdrActive_ = hdrActive;
        Q_EMIT hdrActiveChanged();
    }
}

QSGNode* ScreenVideoItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
    updatePending_.store(false, std::memory_order_release);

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
        if (lastPostedHasFrame_ || lastPostedWidth_ != 0 || lastPostedHeight_ != 0 ||
            lastPostedPath_ != RendererPath::None || lastPostedHdrActive_) {
            lastPostedHasFrame_ = false;
            lastPostedWidth_ = 0;
            lastPostedHeight_ = 0;
            lastPostedHdrActive_ = false;
            lastPostedPath_ = RendererPath::None;
            QPointer<ScreenVideoItem> self(this);
            QMetaObject::invokeMethod(
                this,
                [self] {
                    if (self != nullptr) {
                        self->setFrameMetadata(0, 0, RendererPath::None, false);
                    }
                },
                Qt::QueuedConnection);
        }
        return root;
    }

    const RendererPath path = root->material->syncFrame(window(), exchange, *frame);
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
    const int fw = static_cast<int>(frame->effectiveVisibleWidth());
    const int fh = static_cast<int>(frame->effectiveVisibleHeight());
    const QRectF fitted = aspectFitRect(bounds, fw, fh);
    QSGGeometry::updateTexturedRectGeometry(root->videoNode->geometry(), fitted,
                                            QRectF(0.0, 0.0, 1.0, 1.0));
    root->videoNode->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);

    const bool hdrNow = frame->isHdr10();

    // Only post to the GUI thread when metadata actually transitions, keeping
    // the 60-240 Hz render hot path free of queued QMetaCallEvent allocations
    // and Qt event-queue mutex locks.
    if (!lastPostedHasFrame_ || fw != lastPostedWidth_ || fh != lastPostedHeight_ ||
        path != lastPostedPath_ || hdrNow != lastPostedHdrActive_) {
        lastPostedHasFrame_ = true;
        lastPostedWidth_ = fw;
        lastPostedHeight_ = fh;
        lastPostedPath_ = path;
        lastPostedHdrActive_ = hdrNow;
        QPointer<ScreenVideoItem> self(this);
        QMetaObject::invokeMethod(
            this,
            [self, fw, fh, path, hdrNow] {
                if (self != nullptr) { self->setFrameMetadata(fw, fh, path, hdrNow); }
            },
            Qt::QueuedConnection);
    }

    return root;
}

} // namespace dish::qml
