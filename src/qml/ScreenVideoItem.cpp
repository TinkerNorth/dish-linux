// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/ScreenVideoItem.h"

#include "UI/DishTokens.h"
#include "source/screen/VideoFrameSurface.h"

#include <QColor>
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

#ifdef DISH_HAS_QRHI
#include <rhi/qrhi.h>
#endif

#if QT_CONFIG(vulkan) && defined(DISH_HAS_VULKAN_HEADERS)
#include <QVulkanInstance>
#include <vulkan/vulkan.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>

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
    float pad0 = 0.0F;
    float pad1 = 0.0F;
    float pad2 = 0.0F;
    std::array<float, 4> yuvRange{};
    std::array<float, 4> uvBounds{};
};
static_assert(sizeof(Nv12UniformBlock) == 112U);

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
// Zero-copy OpenGL / EGL DMA-BUF import (runtime-resolved via getProcAddress,
// zero link-time EGL dependency).
// ---------------------------------------------------------------------------
using EglDisplay = void*;
using EglContext = void*;
using EglImageKhr = void*;
using EglEnum = unsigned int;
using EglInt = std::int32_t;
using GlEnum = unsigned int;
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
constexpr int kGlLinear = 0x2601;
constexpr int kGlClampToEdge = 0x812F;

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
    EglImageKhr image = nullptr;
    EglDisplay display = nullptr;

    void releaseImage(const EglDmaBufProcs& procs) noexcept {
        if (image != nullptr && display != nullptr && procs.destroyImage != nullptr) {
            procs.destroyImage(display, image);
            image = nullptr;
        }
    }
};

#if QT_CONFIG(vulkan) && defined(DISH_HAS_VULKAN_HEADERS) && defined(DISH_HAS_QRHI)
struct VulkanPlaneBinding {
    VkDevice device = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;

    void destroy(PFN_vkDestroyImage destroyImage, PFN_vkFreeMemory freeMemory) noexcept {
        if (device != VK_NULL_HANDLE) {
            if (image != VK_NULL_HANDLE && destroyImage != nullptr) {
                destroyImage(device, image, nullptr);
            }
            if (memory != VK_NULL_HANDLE && freeMemory != nullptr) {
                freeMemory(device, memory, nullptr);
            }
        }
        image = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
        device = VK_NULL_HANDLE;
    }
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
    // active renderer path token ("dmabuf-egl", "dmabuf-vulkan", "rhi-upload").
    QString syncFrame(QQuickWindow* window, const VideoFrame& frame) {
        if (window == nullptr || !frame.valid()) { return rendererPath_; }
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

        if (frame.dmaBuf.has_value() && api == QSGRendererInterface::OpenGL) {
            ok = importDmaBufEgl(window, frame, *frame.dmaBuf);
            if (ok) { rendererPath_ = QStringLiteral("dmabuf-egl"); }
        }
#if QT_CONFIG(vulkan) && defined(DISH_HAS_VULKAN_HEADERS) && defined(DISH_HAS_QRHI)
        if (!ok && frame.dmaBuf.has_value() && api == QSGRendererInterface::Vulkan) {
            ok = importDmaBufVulkan(window, frame, *frame.dmaBuf);
            if (ok) { rendererPath_ = QStringLiteral("dmabuf-vulkan"); }
        }
#endif
        if (!ok) {
            ok = uploadCpuPlanes(window, frame);
            if (ok) { rendererPath_ = QStringLiteral("rhi-upload"); }
        }

        if (ok) { generation_ = frame.generation; }
        return rendererPath_;
    }

    QSGTexture* textureY() const noexcept { return texY_.get(); }
    QSGTexture* textureUV() const noexcept { return texUV_.get(); }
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

        if (!bindPlane(eglY_, dma.planes[0], yW, yH) ||
            !bindPlane(eglUV_, dma.planes[1], uvW, uvH)) {
            return false;
        }

        texY_.reset(QNativeInterface::QSGOpenGLTexture::fromNative(
            eglY_.texId, window, QSize(yW, yH), QQuickWindow::TextureIsOpaque));
        texUV_.reset(QNativeInterface::QSGOpenGLTexture::fromNative(
            eglUV_.texId, window, QSize(uvW, uvH), QQuickWindow::TextureIsOpaque));
        return texY_ != nullptr && texUV_ != nullptr;
    }

#if QT_CONFIG(vulkan) && defined(DISH_HAS_VULKAN_HEADERS) && defined(DISH_HAS_QRHI)
    bool importDmaBufVulkan(QQuickWindow* window, const VideoFrame& frame,
                            const DmaBufSurface& dma) noexcept {
        QRhi* rhi = window->rhi();
        if (rhi == nullptr || dma.planeCount < 2U) { return false; }
        const auto* handles = static_cast<const QRhiVulkanNativeHandles*>(rhi->nativeHandles());
        if (handles == nullptr || handles->dev == VK_NULL_HANDLE ||
            handles->inst == VK_NULL_HANDLE) {
            return false;
        }
        QVulkanInstance* qvk = window->vulkanInstance();
        if (qvk == nullptr) { return false; }

        auto getDevProc = [qvk, dev = handles->dev](const char* name) {
            const auto getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
                qvk->getInstanceProcAddr("vkGetDeviceProcAddr"));
            return getDeviceProcAddr != nullptr ? getDeviceProcAddr(dev, name) : nullptr;
        };

        const auto pGetFdProps = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(
            getDevProc("vkGetMemoryFdPropertiesKHR"));
        const auto pCreateImage = reinterpret_cast<PFN_vkCreateImage>(getDevProc("vkCreateImage"));
        const auto pGetReqs = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(
            getDevProc("vkGetImageMemoryRequirements"));
        const auto pAllocMem =
            reinterpret_cast<PFN_vkAllocateMemory>(getDevProc("vkAllocateMemory"));
        const auto pBindMem =
            reinterpret_cast<PFN_vkBindImageMemory>(getDevProc("vkBindImageMemory"));
        vkDestroyImage_ = reinterpret_cast<PFN_vkDestroyImage>(getDevProc("vkDestroyImage"));
        vkFreeMemory_ = reinterpret_cast<PFN_vkFreeMemory>(getDevProc("vkFreeMemory"));
        if (pGetFdProps == nullptr || pCreateImage == nullptr || pGetReqs == nullptr ||
            pAllocMem == nullptr || pBindMem == nullptr) {
            return false;
        }

        const std::uint32_t yW = dma.codedWidth > 0U ? dma.codedWidth : frame.width;
        const std::uint32_t yH = dma.codedHeight > 0U ? dma.codedHeight : frame.height;
        const std::uint32_t uvW = (yW + 1U) / 2U;
        const std::uint32_t uvH = (yH + 1U) / 2U;
        const bool isP010 = frame.format == VideoPixelFormat::P010;

        auto bindVkPlane = [&](VulkanPlaneBinding& dst, const DmaBufPlane& plane, std::uint32_t w,
                               std::uint32_t h, VkFormat vkFmt) -> bool {
            if (plane.fd < 0) { return false; }
            const int dupFd = ::dup(plane.fd);
            if (dupFd < 0) { return false; }

            VkExternalMemoryImageCreateInfo extInfo{};
            extInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
            extInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

            VkImageCreateInfo imgInfo{};
            imgInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            imgInfo.pNext = &extInfo;
            imgInfo.imageType = VK_IMAGE_TYPE_2D;
            imgInfo.format = vkFmt;
            imgInfo.extent = {w, h, 1U};
            imgInfo.mipLevels = 1U;
            imgInfo.arrayLayers = 1U;
            imgInfo.samples = VK_SAMPLE_COUNT_1_BIT;
            imgInfo.tiling = VK_IMAGE_TILING_LINEAR;
            imgInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
            imgInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            imgInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            VkImage vkImg = VK_NULL_HANDLE;
            if (pCreateImage(handles->dev, &imgInfo, nullptr, &vkImg) != VK_SUCCESS) {
                ::close(dupFd);
                return false;
            }

            VkMemoryRequirements reqs{};
            pGetReqs(handles->dev, vkImg, &reqs);

            VkMemoryFdPropertiesKHR fdProps{};
            fdProps.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR;
            if (pGetFdProps(handles->dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dupFd,
                            &fdProps) != VK_SUCCESS) {
                if (vkDestroyImage_ != nullptr) { vkDestroyImage_(handles->dev, vkImg, nullptr); }
                ::close(dupFd);
                return false;
            }

            const std::uint32_t mask = reqs.memoryTypeBits & fdProps.memoryTypeBits;
            std::uint32_t memIndex = 0U;
            bool foundType = false;
            for (std::uint32_t bit = 0U; bit < 32U; ++bit) {
                if ((mask & (1U << bit)) != 0U) {
                    memIndex = bit;
                    foundType = true;
                    break;
                }
            }
            if (!foundType) {
                if (vkDestroyImage_ != nullptr) { vkDestroyImage_(handles->dev, vkImg, nullptr); }
                ::close(dupFd);
                return false;
            }

            VkImportMemoryFdInfoKHR importInfo{};
            importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR;
            importInfo.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
            importInfo.fd = dupFd;

            VkMemoryAllocateInfo allocInfo{};
            allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocInfo.pNext = &importInfo;
            allocInfo.allocationSize = std::max<VkDeviceSize>(reqs.size, plane.stride * h);
            allocInfo.memoryTypeIndex = memIndex;

            VkDeviceMemory vkMem = VK_NULL_HANDLE;
            if (pAllocMem(handles->dev, &allocInfo, nullptr, &vkMem) != VK_SUCCESS) {
                if (vkDestroyImage_ != nullptr) { vkDestroyImage_(handles->dev, vkImg, nullptr); }
                ::close(dupFd);
                return false;
            }
            // Successful import takes ownership of dupFd.
            if (pBindMem(handles->dev, vkImg, vkMem, plane.offset) != VK_SUCCESS) {
                if (vkDestroyImage_ != nullptr) { vkDestroyImage_(handles->dev, vkImg, nullptr); }
                if (vkFreeMemory_ != nullptr) { vkFreeMemory_(handles->dev, vkMem, nullptr); }
                return false;
            }

            dst.destroy(vkDestroyImage_, vkFreeMemory_);
            dst.device = handles->dev;
            dst.image = vkImg;
            dst.memory = vkMem;
            return true;
        };

        const VkFormat yFmt = isP010 ? VK_FORMAT_R16_UNORM : VK_FORMAT_R8_UNORM;
        const VkFormat uvFmt = isP010 ? VK_FORMAT_R16G16_UNORM : VK_FORMAT_R8G8_UNORM;
        if (!bindVkPlane(vkY_, dma.planes[0], yW, yH, yFmt) ||
            !bindVkPlane(vkUV_, dma.planes[1], uvW, uvH, uvFmt)) {
            return false;
        }

        texY_.reset(QNativeInterface::QSGVulkanTexture::fromNative(
            vkY_.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, window,
            QSize(static_cast<int>(yW), static_cast<int>(yH)), QQuickWindow::TextureIsOpaque));
        texUV_.reset(QNativeInterface::QSGVulkanTexture::fromNative(
            vkUV_.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, window,
            QSize(static_cast<int>(uvW), static_cast<int>(uvH)), QQuickWindow::TextureIsOpaque));
        return texY_ != nullptr && texUV_ != nullptr;
    }
#endif

    bool uploadCpuPlanes(QQuickWindow* window, const VideoFrame& frame) {
        if (frame.yPlane.empty() || frame.uvPlane.empty()) { return false; }
        const int yW = static_cast<int>(frame.width);
        const int yH = static_cast<int>(frame.height);
        const int uvW = (yW + 1) / 2;
        const int uvH = (yH + 1) / 2;

#ifdef DISH_HAS_QRHI
        QRhi* rhi = window->rhi();
        if (rhi != nullptr) {
            const bool isP010 = frame.format == VideoPixelFormat::P010;
            const QRhiTexture::Format yFmt = isP010 ? QRhiTexture::R16 : QRhiTexture::R8;
            const QRhiTexture::Format uvFmt = isP010 ? QRhiTexture::RG16 : QRhiTexture::RG8;
            const QSize ySize(yW, yH);
            const QSize uvSize(uvW, uvH);

            if (rhiTexY_ == nullptr || rhiTexY_->pixelSize() != ySize ||
                rhiTexY_->format() != yFmt) {
                texY_.reset();
                rhiTexY_.reset(rhi->newTexture(yFmt, ySize, 1));
                if (rhiTexY_ == nullptr || !rhiTexY_->create()) {
                    rhiTexY_.reset();
                    return false;
                }
                texY_.reset(window->createTextureFromRhiTexture(rhiTexY_.get(),
                                                                QQuickWindow::TextureIsOpaque));
            }
            if (rhiTexUV_ == nullptr || rhiTexUV_->pixelSize() != uvSize ||
                rhiTexUV_->format() != uvFmt) {
                texUV_.reset();
                rhiTexUV_.reset(rhi->newTexture(uvFmt, uvSize, 1));
                if (rhiTexUV_ == nullptr || !rhiTexUV_->create()) {
                    rhiTexUV_.reset();
                    return false;
                }
                texUV_.reset(window->createTextureFromRhiTexture(rhiTexUV_.get(),
                                                                 QQuickWindow::TextureIsOpaque));
            }

            pendingYBytes_.assign(frame.yPlane.begin(), frame.yPlane.end());
            pendingYStride_ = frame.yStride;
            pendingUvBytes_.assign(frame.uvPlane.begin(), frame.uvPlane.end());
            pendingUvStride_ = frame.uvStride;
            rhiUploadPending_ = true;
            return texY_ != nullptr && texUV_ != nullptr;
        }
#endif
        // Public Qt 6 fallback (zero GuiPrivate required): QImage Grayscale8 Y
        // + RGBA8888 (U in R, V in G) read cleanly by the exact same NV12 shader.
        QImage yImg(yW, yH, QImage::Format_Grayscale8);
        if (frame.format == VideoPixelFormat::Nv12) {
            for (int row = 0; row < yH; ++row) {
                std::memcpy(yImg.scanLine(row),
                            frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride),
                            static_cast<std::size_t>(yW));
            }
        } else {
            for (int row = 0; row < yH; ++row) {
                const auto* src = reinterpret_cast<const std::uint16_t*>(
                    frame.yPlane.data() + (static_cast<std::size_t>(row) * frame.yStride));
                std::uint8_t* dst = yImg.scanLine(row);
                for (int col = 0; col < yW; ++col) {
                    dst[col] = static_cast<std::uint8_t>(src[col] >> 8U);
                }
            }
        }

        QImage uvImg(uvW, uvH, QImage::Format_RGBA8888);
        for (int row = 0; row < uvH; ++row) {
            std::uint8_t* dst = uvImg.scanLine(row);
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

        texY_.reset(window->createTextureFromImage(yImg, QQuickWindow::TextureIsOpaque));
        texUV_.reset(window->createTextureFromImage(uvImg, QQuickWindow::TextureIsOpaque));
        return texY_ != nullptr && texUV_ != nullptr;
    }

  public:
#ifdef DISH_HAS_QRHI
    void commitPendingRhiUploads(QRhiResourceUpdateBatch* batch) noexcept {
        if (!rhiUploadPending_ || batch == nullptr || rhiTexY_ == nullptr || rhiTexUV_ == nullptr) {
            return;
        }
        rhiUploadPending_ = false;
        QRhiTextureSubresourceUploadDescription yDesc(pendingYBytes_.data(),
                                                      static_cast<quint32>(pendingYBytes_.size()));
        yDesc.setDataStride(pendingYStride_);
        batch->uploadTexture(rhiTexY_.get(), QRhiTextureUploadEntry(0, 0, yDesc));

        QRhiTextureSubresourceUploadDescription uvDesc(
            pendingUvBytes_.data(), static_cast<quint32>(pendingUvBytes_.size()));
        uvDesc.setDataStride(pendingUvStride_);
        batch->uploadTexture(rhiTexUV_.get(), QRhiTextureUploadEntry(0, 0, uvDesc));
    }
#endif

  private:
    void releaseGpuResources() noexcept {
        texY_.reset();
        texUV_.reset();
#ifdef DISH_HAS_QRHI
        rhiTexY_.reset();
        rhiTexUV_.reset();
#endif
        eglY_.releaseImage(eglProcs_);
        eglUV_.releaseImage(eglProcs_);
#if QT_CONFIG(vulkan) && defined(DISH_HAS_VULKAN_HEADERS) && defined(DISH_HAS_QRHI)
        vkY_.destroy(vkDestroyImage_, vkFreeMemory_);
        vkUV_.destroy(vkDestroyImage_, vkFreeMemory_);
#endif
    }

    std::uint64_t generation_ = 0ULL;
    QString rendererPath_ = QStringLiteral("rhi-upload");
    std::array<float, 4> yuvRange_{16.0F / 255.0F, 255.0F / 219.0F, 128.0F / 255.0F,
                                   255.0F / 224.0F};
    std::array<float, 4> uvBounds_{0.0F, 0.0F, 1.0F, 1.0F};

    std::unique_ptr<QSGTexture> texY_;
    std::unique_ptr<QSGTexture> texUV_;

    EglDmaBufProcs eglProcs_;
    EglPlaneBinding eglY_;
    EglPlaneBinding eglUV_;

#ifdef DISH_HAS_QRHI
    std::unique_ptr<QRhiTexture> rhiTexY_;
    std::unique_ptr<QRhiTexture> rhiTexUV_;
    std::vector<std::uint8_t> pendingYBytes_;
    std::uint32_t pendingYStride_ = 0U;
    std::vector<std::uint8_t> pendingUvBytes_;
    std::uint32_t pendingUvStride_ = 0U;
    bool rhiUploadPending_ = false;
#endif

#if QT_CONFIG(vulkan) && defined(DISH_HAS_VULKAN_HEADERS) && defined(DISH_HAS_QRHI)
    VulkanPlaneBinding vkY_;
    VulkanPlaneBinding vkUV_;
    PFN_vkDestroyImage vkDestroyImage_ = nullptr;
    PFN_vkFreeMemory vkFreeMemory_ = nullptr;
#endif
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
        block.yuvRange = mat->yuvRange();
        block.uvBounds = mat->uvBounds();
        std::memcpy(buf->data(), &block, sizeof(block));
        return true;
    }

    void updateSampledImage(RenderState& state, int binding, QSGTexture** texture,
                            QSGMaterial* newMaterial, QSGMaterial* /*oldMaterial*/) override {
        auto* mat = static_cast<Nv12VideoMaterial*>(newMaterial);
#ifdef DISH_HAS_QRHI
        if (binding == 1) { mat->commitPendingRhiUploads(state.resourceUpdateBatch()); }
#else
        static_cast<void>(state);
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
}

void ScreenVideoItem::setSharedExchange(VideoFrameExchange* exchange) noexcept {
    gSharedExchange.store(exchange, std::memory_order_release);
}

VideoFrameExchange* ScreenVideoItem::sharedExchange() noexcept {
    return gSharedExchange.load(std::memory_order_acquire);
}

void ScreenVideoItem::notifyFrameAvailable() { update(); }

void ScreenVideoItem::setFrameMetadata(int width, int height, const QString& path) {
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
}

QSGNode* ScreenVideoItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
    auto* root = static_cast<VideoRootNode*>(oldNode);
    if (root == nullptr) { root = new VideoRootNode(); }

    const QRectF bounds(0.0, 0.0, width(), height());
    root->bgNode->setRect(bounds);

    VideoFrameExchange* exchange = sharedExchange();
    const VideoFrame* frame = exchange != nullptr ? exchange->acquireLatest() : nullptr;

    if (frame == nullptr || !frame->valid()) {
        if (root->videoAttached) {
            root->removeChildNode(root->videoNode);
            root->videoAttached = false;
        }
        if (hasFrame_) {
            QMetaObject::invokeMethod(
                this, [this] { setFrameMetadata(0, 0, QString()); }, Qt::QueuedConnection);
        }
        return root;
    }

    const QString path = root->material->syncFrame(window(), *frame);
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

    if (frame->generation != lastGeneration_) {
        lastGeneration_ = frame->generation;
        const int fw = static_cast<int>(frame->width);
        const int fh = static_cast<int>(frame->height);
        QMetaObject::invokeMethod(
            this, [this, fw, fh, path] { setFrameMetadata(fw, fh, path); }, Qt::QueuedConnection);
    }

    return root;
}

} // namespace dish::qml
