// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/GStreamerHwDecoder.h"

#include "core/thread/MpscQueue.h"

#include <dlfcn.h>
#include <fcntl.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <optional>

namespace dish::source::screen {

namespace {

// GStreamer 1.0 C ABI constants (ABI-stable across all GStreamer 1.x releases).
constexpr int kGstStateNull = 1;
constexpr int kGstStateReady = 2;
constexpr int kGstStatePlaying = 4;
constexpr int kGstStateChangeFailure = 0;
constexpr int kGstFlowOk = 0;
constexpr int kGstAppStreamTypeStream = 0;
constexpr int kGstFormatTime = 3;
constexpr int kGstMapRead = 1;
constexpr unsigned int kGstMessageError = 1U << 1U;
constexpr std::uint64_t kGstClockTimeNone = ~std::uint64_t{0ULL};
constexpr unsigned int kAppsinkMaxBuffers = 1U;

struct GstMiniObjectLayout {
    std::size_t type = 0U;
    int refcount = 0;
    int lockstate = 0;
    unsigned int flags = 0U;
    void* copy = nullptr;
    void* dispose = nullptr;
    void* free = nullptr;
    unsigned int privUint = 0U;
    void* privPointer = nullptr;
};

struct GstBufferLayout {
    GstMiniObjectLayout miniObject{};
    void* pool = nullptr;
    std::uint64_t pts = kGstClockTimeNone;
    std::uint64_t dts = kGstClockTimeNone;
    std::uint64_t duration = kGstClockTimeNone;
    std::uint64_t offset = kGstClockTimeNone;
    std::uint64_t offsetEnd = kGstClockTimeNone;
};

struct GstMapInfoLayout {
    void* memory = nullptr;
    int flags = 0;
    std::uint8_t* data = nullptr;
    std::size_t size = 0U;
    std::size_t maxsize = 0U;
    std::array<void*, 4> userData{};
    std::array<void*, 4> reserved{};
};

// Prefix of GstVideoMeta ABI (stable across GStreamer 1.x).
struct GstVideoMetaLayout {
    void* metaFlags = nullptr;
    const void* metaInfo = nullptr;
    void* buffer = nullptr;
    int flags = 0;
    int format = 0;
    int id = 0;
    unsigned int width = 0U;
    unsigned int height = 0U;
    unsigned int nPlanes = 0U;
    std::array<std::size_t, 4> offset{};
    std::array<int, 4> stride{};
};

// Prefix of GstVideoCropMeta ABI (stable across GStreamer 1.x):
// struct GstVideoCropMeta { GstMeta meta; guint x, y, width, height; };
struct GstVideoCropMetaLayout {
    std::uint32_t metaFlags = 0U;
    const void* metaInfo = nullptr;
    unsigned int x = 0U;
    unsigned int y = 0U;
    unsigned int width = 0U;
    unsigned int height = 0U;
};

struct GstApi {
    using InitCheckFn = int (*)(int*, char***, void**);
    using FactoryFindFn = void* (*)(const char*);
    using FactoryMakeFn = void* (*)(const char*, const char*);
    using PipelineNewFn = void* (*)(const char*);
    using BinAddFn = int (*)(void*, void*);
    using ElementLinkFn = int (*)(void*, void*);
    using ElementSetStateFn = int (*)(void*, int);
    using ElementGetBusFn = void* (*)(void*);
    using BusPopFilteredFn = void* (*)(void*, unsigned int);
    using ObjectUnrefFn = void (*)(void*);
    using MiniObjectRefFn = void* (*)(void*);
    using MiniObjectUnrefFn = void (*)(void*);
    using CapsFromStringFn = void* (*)(const char*);
    using CapsGetStructureFn = const void* (*)(const void*, unsigned int);
    using StructureGetIntFn = int (*)(const void*, const char*, int*);
    using StructureGetStringFn = const char* (*)(const void*, const char*);
    using BufferNewAllocateFn = void* (*)(void*, std::size_t, void*);
    using BufferFillFn = std::size_t (*)(void*, std::size_t, const void*, std::size_t);
    using BufferMapFn = int (*)(void*, GstMapInfoLayout*, int);
    using BufferUnmapFn = void (*)(void*, GstMapInfoLayout*);
    using BufferNMemoryFn = unsigned int (*)(void*);
    using BufferPeekMemoryFn = void* (*)(void*, unsigned int);
    using SampleGetCapsFn = void* (*)(void*);
    using SampleGetBufferFn = void* (*)(void*);

    using AppSrcSetCapsFn = void (*)(void*, const void*);
    using AppSrcSetStreamTypeFn = void (*)(void*, int);
    using AppSrcPushBufferFn = int (*)(void*, void*);
    using AppSrcEndOfStreamFn = int (*)(void*);
    using AppSinkSetCapsFn = void (*)(void*, const void*);
    using AppSinkSetMaxBuffersFn = void (*)(void*, unsigned int);
    using AppSinkSetDropFn = void (*)(void*, int);
    using AppSinkTryPullSampleFn = void* (*)(void*, std::uint64_t);

    using BufferGetVideoMetaFn = void* (*)(void*);
    using VideoMetaMapFn = int (*)(void*, unsigned int, GstMapInfoLayout*, void**, int*, int);
    using VideoMetaUnmapFn = int (*)(void*, unsigned int, GstMapInfoLayout*);
    using BufferGetMetaFn = void* (*)(void*, std::size_t);
    using VideoCropMetaApiGetTypeFn = std::size_t (*)();

    using IsDmaBufMemoryFn = int (*)(void*);
    using DmaBufMemoryGetFdFn = int (*)(void*);

    using ObjectSetFn = void (*)(void*, const char*, ...);

    InitCheckFn initCheck = nullptr;
    FactoryFindFn factoryFind = nullptr;
    FactoryMakeFn factoryMake = nullptr;
    PipelineNewFn pipelineNew = nullptr;
    BinAddFn binAdd = nullptr;
    ElementLinkFn elementLink = nullptr;
    ElementSetStateFn elementSetState = nullptr;
    ElementGetBusFn elementGetBus = nullptr;
    BusPopFilteredFn busPopFiltered = nullptr;
    ObjectUnrefFn objectUnref = nullptr;
    MiniObjectRefFn miniObjectRef = nullptr;
    MiniObjectUnrefFn miniObjectUnref = nullptr;
    CapsFromStringFn capsFromString = nullptr;
    CapsGetStructureFn capsGetStructure = nullptr;
    StructureGetIntFn structureGetInt = nullptr;
    StructureGetStringFn structureGetString = nullptr;
    BufferNewAllocateFn bufferNewAllocate = nullptr;
    BufferFillFn bufferFill = nullptr;
    BufferMapFn bufferMap = nullptr;
    BufferUnmapFn bufferUnmap = nullptr;
    BufferNMemoryFn bufferNMemory = nullptr;
    BufferPeekMemoryFn bufferPeekMemory = nullptr;
    SampleGetCapsFn sampleGetCaps = nullptr;
    SampleGetBufferFn sampleGetBuffer = nullptr;

    AppSrcSetCapsFn appSrcSetCaps = nullptr;
    AppSrcSetStreamTypeFn appSrcSetStreamType = nullptr;
    AppSrcPushBufferFn appSrcPushBuffer = nullptr;
    AppSrcEndOfStreamFn appSrcEndOfStream = nullptr;
    AppSinkSetCapsFn appSinkSetCaps = nullptr;
    AppSinkSetMaxBuffersFn appSinkSetMaxBuffers = nullptr;
    AppSinkSetDropFn appSinkSetDrop = nullptr;
    AppSinkTryPullSampleFn appSinkTryPullSample = nullptr;

    BufferGetVideoMetaFn bufferGetVideoMeta = nullptr;
    VideoMetaMapFn videoMetaMap = nullptr;
    VideoMetaUnmapFn videoMetaUnmap = nullptr;
    BufferGetMetaFn bufferGetMeta = nullptr;
    VideoCropMetaApiGetTypeFn videoCropMetaApiGetType = nullptr;

    IsDmaBufMemoryFn isDmaBufMemory = nullptr;
    DmaBufMemoryGetFdFn dmaBufMemoryGetFd = nullptr;

    ObjectSetFn objectSet = nullptr;

    bool loaded = false;
    bool hasDmaBuf = false;
};

template <typename Fn> bool loadSym(void* handle, const char* name, Fn& out) noexcept {
    void* sym = ::dlsym(handle, name);
    if (sym == nullptr) { return false; }
    out = reinterpret_cast<Fn>(reinterpret_cast<std::uintptr_t>(sym));
    return true;
}

const GstApi& gstApi() noexcept {
    static std::once_flag once;
    static GstApi api;
    std::call_once(once, []() noexcept {
        constexpr int kFlags = RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE;
        void* libGst = ::dlopen("libgstreamer-1.0.so.0", kFlags);
        if (libGst == nullptr) { return; }
        void* libApp = ::dlopen("libgstapp-1.0.so.0", kFlags);
        if (libApp == nullptr) { return; }
        void* libVideo = ::dlopen("libgstvideo-1.0.so.0", kFlags);
        if (libVideo == nullptr) { return; }
        void* libGObj = ::dlopen("libgobject-2.0.so.0", kFlags);
        if (libGObj == nullptr) { return; }

        const bool ok = loadSym(libGst, "gst_init_check", api.initCheck) &&
                        loadSym(libGst, "gst_element_factory_find", api.factoryFind) &&
                        loadSym(libGst, "gst_element_factory_make", api.factoryMake) &&
                        loadSym(libGst, "gst_pipeline_new", api.pipelineNew) &&
                        loadSym(libGst, "gst_bin_add", api.binAdd) &&
                        loadSym(libGst, "gst_element_link", api.elementLink) &&
                        loadSym(libGst, "gst_element_set_state", api.elementSetState) &&
                        loadSym(libGst, "gst_element_get_bus", api.elementGetBus) &&
                        loadSym(libGst, "gst_bus_pop_filtered", api.busPopFiltered) &&
                        loadSym(libGst, "gst_object_unref", api.objectUnref) &&
                        loadSym(libGst, "gst_mini_object_unref", api.miniObjectUnref) &&
                        loadSym(libGst, "gst_caps_from_string", api.capsFromString) &&
                        loadSym(libGst, "gst_caps_get_structure", api.capsGetStructure) &&
                        loadSym(libGst, "gst_structure_get_int", api.structureGetInt) &&
                        loadSym(libGst, "gst_structure_get_string", api.structureGetString) &&
                        loadSym(libGst, "gst_buffer_new_allocate", api.bufferNewAllocate) &&
                        loadSym(libGst, "gst_buffer_fill", api.bufferFill) &&
                        loadSym(libGst, "gst_buffer_map", api.bufferMap) &&
                        loadSym(libGst, "gst_buffer_unmap", api.bufferUnmap) &&
                        loadSym(libGst, "gst_sample_get_caps", api.sampleGetCaps) &&
                        loadSym(libGst, "gst_sample_get_buffer", api.sampleGetBuffer) &&
                        loadSym(libApp, "gst_app_src_set_caps", api.appSrcSetCaps) &&
                        loadSym(libApp, "gst_app_src_set_stream_type", api.appSrcSetStreamType) &&
                        loadSym(libApp, "gst_app_src_push_buffer", api.appSrcPushBuffer) &&
                        loadSym(libApp, "gst_app_src_end_of_stream", api.appSrcEndOfStream) &&
                        loadSym(libApp, "gst_app_sink_set_caps", api.appSinkSetCaps) &&
                        loadSym(libApp, "gst_app_sink_set_max_buffers", api.appSinkSetMaxBuffers) &&
                        loadSym(libApp, "gst_app_sink_set_drop", api.appSinkSetDrop) &&
                        loadSym(libApp, "gst_app_sink_try_pull_sample", api.appSinkTryPullSample) &&
                        loadSym(libVideo, "gst_buffer_get_video_meta", api.bufferGetVideoMeta) &&
                        loadSym(libVideo, "gst_video_meta_map", api.videoMetaMap) &&
                        loadSym(libVideo, "gst_video_meta_unmap", api.videoMetaUnmap) &&
                        loadSym(libGObj, "g_object_set", api.objectSet);
        if (!ok) { return; }

        // Optional GstVideoCropMeta lookup for non-16-aligned hardware surfaces.
        static_cast<void>(loadSym(libGst, "gst_buffer_get_meta", api.bufferGetMeta));
        static_cast<void>(
            loadSym(libVideo, "gst_video_crop_meta_api_get_type", api.videoCropMetaApiGetType));

        // Optional zero-copy DMA-BUF allocator symbols (libgstallocators-1.0).
        void* libAlloc = ::dlopen("libgstallocators-1.0.so.0", kFlags);
        if (libAlloc != nullptr) {
            api.hasDmaBuf = loadSym(libGst, "gst_mini_object_ref", api.miniObjectRef) &&
                            loadSym(libGst, "gst_buffer_n_memory", api.bufferNMemory) &&
                            loadSym(libGst, "gst_buffer_peek_memory", api.bufferPeekMemory) &&
                            loadSym(libAlloc, "gst_is_dmabuf_memory", api.isDmaBufMemory) &&
                            loadSym(libAlloc, "gst_dmabuf_memory_get_fd", api.dmaBufMemoryGetFd);
        }

        if (api.initCheck(nullptr, nullptr, nullptr) == 0) { return; }
        api.loaded = true;
    });
    return api;
}

bool factoryExists(const GstApi& api, const char* name) noexcept {
    void* factory = api.factoryFind(name);
    if (factory == nullptr) { return false; }
    api.objectUnref(factory);
    return true;
}

const char* parserNameFor(GstCodecKind codec) noexcept {
    switch (codec) {
    case GstCodecKind::Av1:
        return "av1parse";
    case GstCodecKind::Hevc:
        return "h265parse";
    case GstCodecKind::H264:
        return "h264parse";
    }
    return "h264parse";
}

const char* inputCapsFor(GstCodecKind codec, bool strictMain10Probe) noexcept {
    switch (codec) {
    case GstCodecKind::Av1:
        return "video/x-av1,stream-format=obu-stream,alignment=tu";
    case GstCodecKind::Hevc:
        // Only pin profile=main-10 during explicit 10-bit capability probing;
        // live decode sessions leave profile unpinned so h265parse switches
        // seamlessly between 10-bit Main10 (HDR10) and 8-bit Main (SDR).
        return strictMain10Probe
                   ? "video/x-h265,stream-format=byte-stream,alignment=au,profile=main-10"
                   : "video/x-h265,stream-format=byte-stream,alignment=au";
    case GstCodecKind::H264:
        return "video/x-h264,stream-format=byte-stream,alignment=au";
    }
    return "video/x-h264,stream-format=byte-stream,alignment=au";
}

struct BuiltPipeline {
    void* pipeline = nullptr;
    void* appsrc = nullptr;
    void* appsink = nullptr;
    void* bus = nullptr;
    bool zeroCopyDmaBuf = false;
};

void destroyPipeline(const GstApi& api, BuiltPipeline& built) noexcept {
    if (built.pipeline != nullptr) {
        api.elementSetState(built.pipeline, kGstStateNull);
        api.objectUnref(built.pipeline);
        built.pipeline = nullptr;
    }
    if (built.bus != nullptr) {
        api.objectUnref(built.bus);
        built.bus = nullptr;
    }
    built.appsrc = nullptr;
    built.appsink = nullptr;
    built.zeroCopyDmaBuf = false;
}

bool buildPipeline(const GstApi& api, GstCodecKind codec, GstHwBackendKind kind, bool preferP010,
                   bool zeroCopyDmaBuf, BuiltPipeline& out, bool strictP010Probe = false) noexcept {
    out = BuiltPipeline{};
    const char* parserName = parserNameFor(codec);
    const char* decoderName = gstHwFactoryName(codec, kind);
    const bool needsConvert = !zeroCopyDmaBuf;
    if (!factoryExists(api, "appsrc") || !factoryExists(api, parserName) ||
        !factoryExists(api, decoderName) || !factoryExists(api, "appsink") ||
        (needsConvert && !factoryExists(api, "videoconvert"))) {
        return false;
    }

    out.pipeline = api.pipelineNew("dish-gst-hw-dec");
    if (out.pipeline == nullptr) { return false; }

    auto makeAndAdd = [&](const char* factory, const char* elemName) noexcept -> void* {
        void* elem = api.factoryMake(factory, elemName);
        if (elem == nullptr) { return nullptr; }
        if (api.binAdd(out.pipeline, elem) == 0) {
            api.objectUnref(elem);
            return nullptr;
        }
        return elem;
    };

    void* appsrc = makeAndAdd("appsrc", "src");
    void* parser = makeAndAdd(parserName, "parse");
    void* hwdec = makeAndAdd(decoderName, "hwdec");
    void* convert = needsConvert ? makeAndAdd("videoconvert", "conv") : nullptr;
    void* appsink = makeAndAdd("appsink", "sink");
    if (appsrc == nullptr || parser == nullptr || hwdec == nullptr || appsink == nullptr ||
        (needsConvert && convert == nullptr)) {
        destroyPipeline(api, out);
        return false;
    }

    const char* inCapsStr = inputCapsFor(codec, strictP010Probe);
    const char* outCapsStr = nullptr;
    if (zeroCopyDmaBuf) {
        if (strictP010Probe) {
            outCapsStr = "video/x-raw(memory:DMABuf),format=P010_10LE";
        } else {
            // Flexible {P010_10LE,NV12} / {NV12,P010_10LE} allows live
            // HDR10 <-> SDR transitions without pinning 8-bit Main out.
            outCapsStr = preferP010 ? "video/x-raw(memory:DMABuf),format={P010_10LE,NV12}"
                                    : "video/x-raw(memory:DMABuf),format={NV12,P010_10LE}";
        }
    } else {
        if (strictP010Probe) {
            outCapsStr = "video/x-raw,format=P010_10LE";
        } else {
            outCapsStr = preferP010 ? "video/x-raw,format={P010_10LE,NV12}"
                                    : "video/x-raw,format={NV12,P010_10LE}";
        }
    }

    void* inCaps = api.capsFromString(inCapsStr);
    void* outCaps = api.capsFromString(outCapsStr);
    if (inCaps == nullptr || outCaps == nullptr) {
        if (inCaps != nullptr) { api.miniObjectUnref(inCaps); }
        if (outCaps != nullptr) { api.miniObjectUnref(outCaps); }
        destroyPipeline(api, out);
        return false;
    }

    api.appSrcSetCaps(appsrc, inCaps);
    api.appSrcSetStreamType(appsrc, kGstAppStreamTypeStream);
    api.objectSet(appsrc, "is-live", 1, "format", kGstFormatTime, "do-timestamp", 0,
                  static_cast<const char*>(nullptr));

    api.appSinkSetCaps(appsink, outCaps);
    api.appSinkSetMaxBuffers(appsink, kAppsinkMaxBuffers);
    api.appSinkSetDrop(appsink, 1);
    api.objectSet(appsink, "sync", 0, "emit-signals", 0, static_cast<const char*>(nullptr));

    api.miniObjectUnref(inCaps);
    api.miniObjectUnref(outCaps);

    bool linked = api.elementLink(appsrc, parser) != 0 && api.elementLink(parser, hwdec) != 0;
    if (linked) {
        if (needsConvert) {
            linked = api.elementLink(hwdec, convert) != 0 && api.elementLink(convert, appsink) != 0;
        } else {
            linked = api.elementLink(hwdec, appsink) != 0;
        }
    }
    if (!linked) {
        destroyPipeline(api, out);
        return false;
    }

    out.appsrc = appsrc;
    out.appsink = appsink;
    out.bus = api.elementGetBus(out.pipeline);
    out.zeroCopyDmaBuf = zeroCopyDmaBuf;
    return true;
}

bool busHasError(const GstApi& api, void* bus) noexcept {
    if (bus == nullptr) { return false; }
    void* msg = api.busPopFiltered(bus, kGstMessageError);
    if (msg == nullptr) { return false; }
    api.miniObjectUnref(msg);
    return true;
}

// Fixed 8-slot lock-free GstSample lease pool (mirrors DmaBufFramePool):
// eliminates per-frame new/delete on the VideoDecode thread and recycles
// samples back from the Qt render thread via a bounded MPSC ring.
class GstSamplePool {
  public:
    static constexpr std::size_t kPoolSize = 8U;

    GstSamplePool(GstApi::MiniObjectRefFn refFn, GstApi::MiniObjectUnrefFn unrefFn) noexcept
        : refFn_(refFn), unrefFn_(unrefFn), epoch_(nextDmaBufPoolEpoch()) {
        for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(kPoolSize); ++i) {
            freeSlots_[freeCount_++] = i;
        }
    }

    ~GstSamplePool() noexcept {
        for (void*& s : samples_) {
            if (s != nullptr && unrefFn_ != nullptr) { unrefFn_(s); }
            s = nullptr;
        }
    }

    GstSamplePool(const GstSamplePool&) = delete;
    GstSamplePool& operator=(const GstSamplePool&) = delete;
    GstSamplePool(GstSamplePool&&) = delete;
    GstSamplePool& operator=(GstSamplePool&&) = delete;

    std::uint64_t epoch() const noexcept { return epoch_; }

    // Called exclusively on the VideoDecode thread.
    bool acquire(void* sample, DmaBufLease& outLease) noexcept {
        outLease.reset();
        if (sample == nullptr || refFn_ == nullptr || unrefFn_ == nullptr) { return false; }
        reclaimReturned();
        if (freeCount_ == 0U) { return false; }

        const std::uint32_t idx = freeSlots_[--freeCount_];
        samples_[idx] = refFn_(sample);
        if (samples_[idx] == nullptr) {
            freeSlots_[freeCount_++] = idx;
            return false;
        }
        slotRefs_[idx].store(1U, std::memory_order_release);
        liveOwners_.fetch_add(1U, std::memory_order_relaxed);
        outLease = DmaBufLease{this, idx, &retainSlot, &releaseSlot};
        return true;
    }

    void detachSession() noexcept {
        reclaimReturned();
        if (liveOwners_.fetch_sub(1U, std::memory_order_acq_rel) == 1U) { delete this; }
    }

  private:
    void reclaimReturned() noexcept {
        while (const std::optional<std::uint32_t> slot = returned_.tryPop()) {
            const std::uint32_t idx = *slot;
            if (idx < static_cast<std::uint32_t>(kPoolSize)) {
                if (samples_[idx] != nullptr && unrefFn_ != nullptr) { unrefFn_(samples_[idx]); }
                samples_[idx] = nullptr;
                if (freeCount_ < kPoolSize) { freeSlots_[freeCount_++] = idx; }
            }
        }
    }

    static void retainSlot(void* rawPool, std::uint32_t idx) noexcept {
        auto* pool = static_cast<GstSamplePool*>(rawPool);
        pool->slotRefs_[idx].fetch_add(1U, std::memory_order_relaxed);
    }

    static void releaseSlot(void* rawPool, std::uint32_t idx) noexcept {
        auto* pool = static_cast<GstSamplePool*>(rawPool);
        if (pool->slotRefs_[idx].fetch_sub(1U, std::memory_order_acq_rel) != 1U) { return; }
        static_cast<void>(pool->returned_.push([idx](std::uint32_t& dst) { dst = idx; }));
        if (pool->liveOwners_.fetch_sub(1U, std::memory_order_acq_rel) == 1U) { delete pool; }
    }

    GstApi::MiniObjectRefFn refFn_ = nullptr;
    GstApi::MiniObjectUnrefFn unrefFn_ = nullptr;
    std::uint64_t epoch_ = 0ULL;
    std::array<void*, kPoolSize> samples_{};
    std::array<std::atomic<std::uint32_t>, kPoolSize> slotRefs_{};
    std::array<std::uint32_t, kPoolSize> freeSlots_{};
    std::size_t freeCount_ = 0U;
    dish::thread::MpscQueue<std::uint32_t, 16> returned_;
    std::atomic<std::uint32_t> liveOwners_{1U};
};

bool tryExportGstDmaBuf(const GstApi& api, GstSamplePool* pool, void* sample, void* rawBuf,
                        std::uint32_t width, std::uint32_t height, bool isP010,
                        std::uint64_t drmModifier, VideoFrame& dst) noexcept {
    if (!api.hasDmaBuf || pool == nullptr || sample == nullptr || rawBuf == nullptr) {
        return false;
    }
    const unsigned int nMem = api.bufferNMemory(rawBuf);
    if (nMem == 0U) { return false; }
    void* mem0 = api.bufferPeekMemory(rawBuf, 0U);
    if (mem0 == nullptr || api.isDmaBufMemory(mem0) == 0) { return false; }

    const int fd0 = api.dmaBufMemoryGetFd(mem0);
    if (fd0 < 0) { return false; }

    const auto* vmeta = static_cast<const GstVideoMetaLayout*>(api.bufferGetVideoMeta(rawBuf));
    const std::uint32_t yRowBytes = isP010 ? (width * 2U) : width;
    const std::uint32_t alignedH = (height + 1U) & ~1U;
    std::uint32_t yOffset = 0U;
    std::uint32_t yStride = yRowBytes;
    std::uint32_t uvOffset = yRowBytes * alignedH;
    std::uint32_t uvStride = yRowBytes;
    if (vmeta != nullptr && vmeta->nPlanes >= 2U && vmeta->stride[0] > 0 && vmeta->stride[1] > 0) {
        yOffset = static_cast<std::uint32_t>(vmeta->offset[0]);
        yStride = static_cast<std::uint32_t>(vmeta->stride[0]);
        uvOffset = static_cast<std::uint32_t>(vmeta->offset[1]);
        uvStride = static_cast<std::uint32_t>(vmeta->stride[1]);
    }

    int fd1 = fd0;
    if (nMem >= 2U) {
        void* mem1 = api.bufferPeekMemory(rawBuf, 1U);
        if (mem1 != nullptr && api.isDmaBufMemory(mem1) != 0) {
            const int candidate = api.dmaBufMemoryGetFd(mem1);
            if (candidate >= 0) { fd1 = candidate; }
        }
    }

    const int dup0 = ::fcntl(fd0, F_DUPFD_CLOEXEC, 0);
    if (dup0 < 0) { return false; }
    const int dup1 = ::fcntl(fd1, F_DUPFD_CLOEXEC, 0);
    if (dup1 < 0) {
        ::close(dup0);
        return false;
    }

    DmaBufLease lease;
    if (!pool->acquire(sample, lease)) {
        ::close(dup0);
        ::close(dup1);
        return false;
    }

    DmaBufSurface surface;
    surface.drmFourcc = isP010 ? kDrmFormatP010 : kDrmFormatNv12;
    surface.codedWidth = width;
    surface.codedHeight = height;
    surface.planeCount = 2U;
    surface.surfaceId = dmaBufFdSurfaceId(fd0);
    surface.poolEpoch = pool->epoch();
    surface.planes[0] =
        DmaBufPlane{dup0, yOffset, yStride, drmModifier, isP010 ? kDrmFormatR16 : kDrmFormatR8};
    surface.planes[1] = DmaBufPlane{dup1, uvOffset, uvStride, drmModifier,
                                    isP010 ? kDrmFormatGr1616 : kDrmFormatGr88};
    surface.lease = std::move(lease);

    dst.width = width;
    dst.height = height;
    dst.format = isP010 ? VideoPixelFormat::P010 : VideoPixelFormat::Nv12;
    dst.dmaBuf = std::move(surface);
    return true;
}

bool copySemiPlanar(const std::uint8_t* ySrc, std::size_t ySrcStride, const std::uint8_t* uvSrc,
                    std::size_t uvSrcStride, std::uint32_t width, std::uint32_t height, bool isP010,
                    VideoFrame& dst) noexcept {
    const std::uint32_t uvW = (width + 1U) / 2U;
    const std::uint32_t uvH = (height + 1U) / 2U;
    const std::uint32_t yRowBytes = isP010 ? (width * 2U) : width;
    const std::uint32_t uvRowBytes = isP010 ? (uvW * 4U) : (uvW * 2U);
    if (ySrc == nullptr || uvSrc == nullptr || ySrcStride < yRowBytes || uvSrcStride < uvRowBytes) {
        return false;
    }

    dst.dmaBuf.reset();
    dst.width = width;
    dst.height = height;
    dst.format = isP010 ? VideoPixelFormat::P010 : VideoPixelFormat::Nv12;
    dst.yStride = yRowBytes;
    dst.uvStride = uvRowBytes;
    dst.yPlane.resize(static_cast<std::size_t>(dst.yStride) * static_cast<std::size_t>(height));
    dst.uvPlane.resize(static_cast<std::size_t>(dst.uvStride) * static_cast<std::size_t>(uvH));

    for (std::uint32_t row = 0U; row < height; ++row) {
        std::memcpy(dst.yPlane.data() +
                        (static_cast<std::size_t>(row) * static_cast<std::size_t>(dst.yStride)),
                    ySrc + (static_cast<std::size_t>(row) * ySrcStride), yRowBytes);
    }
    for (std::uint32_t row = 0U; row < uvH; ++row) {
        std::memcpy(dst.uvPlane.data() +
                        (static_cast<std::size_t>(row) * static_cast<std::size_t>(dst.uvStride)),
                    uvSrc + (static_cast<std::size_t>(row) * uvSrcStride), uvRowBytes);
    }
    return true;
}

bool colorimetryIsHdr10(const char* colorimetry) noexcept {
    if (colorimetry == nullptr) { return false; }
    return std::strstr(colorimetry, "bt2100-pq") != nullptr ||
           std::strstr(colorimetry, "smpte2084") != nullptr ||
           std::strstr(colorimetry, "bt2020") != nullptr;
}

} // namespace

std::uint64_t parseGstDmaBufModifier(const char* drmFormat) noexcept {
    if (drmFormat == nullptr) { return kDrmFormatModInvalid; }
    const char* colon = std::strchr(drmFormat, ':');
    if (colon == nullptr || colon[1] == '\0') { return kDrmFormatModInvalid; }
    const char* p = colon + 1;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; }
    if (*p == '\0') { return kDrmFormatModInvalid; }
    std::uint64_t value = 0ULL;
    std::size_t digits = 0U;
    while (*p != '\0') {
        const char c = *p++;
        std::uint64_t nibble = 0ULL;
        if (c >= '0' && c <= '9') {
            nibble = static_cast<std::uint64_t>(static_cast<unsigned char>(c)) -
                     static_cast<std::uint64_t>('0');
        } else if (c >= 'a' && c <= 'f') {
            nibble =
                std::uint64_t{10U} + (static_cast<std::uint64_t>(static_cast<unsigned char>(c)) -
                                      static_cast<std::uint64_t>('a'));
        } else if (c >= 'A' && c <= 'F') {
            nibble =
                std::uint64_t{10U} + (static_cast<std::uint64_t>(static_cast<unsigned char>(c)) -
                                      static_cast<std::uint64_t>('A'));
        } else {
            return kDrmFormatModInvalid;
        }
        if (digits >= 16U) { return kDrmFormatModInvalid; }
        value = (value << 4U) | nibble;
        ++digits;
    }
    return value;
}

bool probeGStreamerHwDecoder(GstCodecKind codec, GstHwBackendKind kind) noexcept {
    const GstApi& api = gstApi();
    if (!api.loaded) { return false; }

    BuiltPipeline built;
    const bool tryDma =
        api.hasDmaBuf && (kind == GstHwBackendKind::Va || kind == GstHwBackendKind::Vaapi ||
                          kind == GstHwBackendKind::V4l2);
    if (tryDma &&
        buildPipeline(api, codec, kind, /*preferP010=*/false, /*zeroCopyDmaBuf=*/true, built)) {
        const int rc = api.elementSetState(built.pipeline, kGstStateReady);
        const bool ok = (rc != kGstStateChangeFailure) && !busHasError(api, built.bus);
        destroyPipeline(api, built);
        if (ok) { return true; }
    }

    if (!buildPipeline(api, codec, kind, /*preferP010=*/false, /*zeroCopyDmaBuf=*/false, built)) {
        return false;
    }
    const int rc = api.elementSetState(built.pipeline, kGstStateReady);
    const bool ok = (rc != kGstStateChangeFailure) && !busHasError(api, built.bus);
    destroyPipeline(api, built);
    return ok;
}

bool probeGStreamerHwDecoder(bool isHevc, GstHwBackendKind kind) noexcept {
    return probeGStreamerHwDecoder(isHevc ? GstCodecKind::Hevc : GstCodecKind::H264, kind);
}

bool probeGStreamerHwHdr10(GstHwBackendKind kind, GstCodecKind codec) noexcept {
    const GstApi& api = gstApi();
    if (!api.loaded) { return false; }

    BuiltPipeline built;
    if (api.hasDmaBuf && buildPipeline(api, codec, kind, /*preferP010=*/true,
                                       /*zeroCopyDmaBuf=*/true, built, /*strictP010Probe=*/true)) {
        const int rc = api.elementSetState(built.pipeline, kGstStateReady);
        const bool ok = (rc != kGstStateChangeFailure) && !busHasError(api, built.bus);
        destroyPipeline(api, built);
        if (ok) { return true; }
    }

    if (!buildPipeline(api, codec, kind, /*preferP010=*/true, /*zeroCopyDmaBuf=*/false, built,
                       /*strictP010Probe=*/true)) {
        return false;
    }
    const int rc = api.elementSetState(built.pipeline, kGstStateReady);
    const bool ok = (rc != kGstStateChangeFailure) && !busHasError(api, built.bus);
    destroyPipeline(api, built);
    return ok;
}

bool GStreamerHwSession::open(GstCodecKind codec, GstHwBackendKind kind, bool preferP010,
                              bool allowDmaBuf, std::uint32_t nominalFps) noexcept {
    close();
    setNominalFps(nominalFps);
    ptsRing_.fill(PtsFrameEntry{});
    ptsRingCursor_ = 0U;
    const GstApi& api = gstApi();
    if (!api.loaded) { return false; }

    auto tryStart = [&](bool wantP010, bool wantDmaBuf, BuiltPipeline& out) noexcept -> bool {
        if (!buildPipeline(api, codec, kind, wantP010, wantDmaBuf, out)) { return false; }
        if (api.elementSetState(out.pipeline, kGstStatePlaying) == kGstStateChangeFailure ||
            busHasError(api, out.bus)) {
            destroyPipeline(api, out);
            return false;
        }
        return true;
    };

    BuiltPipeline built;
    const bool tryDma = allowDmaBuf && api.hasDmaBuf &&
                        (kind == GstHwBackendKind::Va || kind == GstHwBackendKind::Vaapi ||
                         kind == GstHwBackendKind::V4l2);
    bool started = false;
    if (tryDma) {
        started = tryStart(preferP010, true, built) || (preferP010 && tryStart(false, true, built));
    }
    if (!started) {
        started =
            tryStart(preferP010, false, built) || (preferP010 && tryStart(false, false, built));
    }
    if (!started) { return false; }

    pipeline_ = built.pipeline;
    appsrc_ = built.appsrc;
    appsink_ = built.appsink;
    bus_ = built.bus;
    dmaBufPipeline_ = built.zeroCopyDmaBuf;
    if (dmaBufPipeline_) {
        samplePool_ = new (std::nothrow) GstSamplePool(api.miniObjectRef, api.miniObjectUnref);
    }
    return true;
}

void GStreamerHwSession::close() noexcept {
    if (samplePool_ != nullptr) {
        static_cast<GstSamplePool*>(samplePool_)->detachSession();
        samplePool_ = nullptr;
    }
    if (pipeline_ == nullptr && bus_ == nullptr) { return; }
    const GstApi& api = gstApi();
    if (api.loaded) {
        if (appsrc_ != nullptr) { api.appSrcEndOfStream(appsrc_); }
        BuiltPipeline built{pipeline_, appsrc_, appsink_, bus_, dmaBufPipeline_};
        destroyPipeline(api, built);
    }
    pipeline_ = nullptr;
    appsrc_ = nullptr;
    appsink_ = nullptr;
    bus_ = nullptr;
    dmaBufPipeline_ = false;
}

bool GStreamerHwSession::pushAccessUnit(const std::uint8_t* data, std::size_t size,
                                        std::uint32_t frameId, std::uint64_t ptsUs) noexcept {
    if (pipeline_ == nullptr || appsrc_ == nullptr || data == nullptr || size == 0U) {
        return false;
    }
    const GstApi& api = gstApi();
    if (!api.loaded || busHasError(api, bus_)) { return false; }

    void* rawBuf = api.bufferNewAllocate(nullptr, size, nullptr);
    if (rawBuf == nullptr) { return false; }
    if (api.bufferFill(rawBuf, 0U, data, size) != size) {
        api.miniObjectUnref(rawBuf);
        return false;
    }

    auto* buf = static_cast<GstBufferLayout*>(rawBuf);
    const std::uint64_t ptsNs = gstBufferPtsNs(ptsUs, frameId, nominalFps_);
    buf->pts = ptsNs;
    buf->dts = kGstClockTimeNone;
    buf->duration = gstFrameDurationNs(nominalFps_);
    ptsRing_[ptsRingCursor_] = PtsFrameEntry{ptsNs, frameId, true};
    ptsRingCursor_ = (ptsRingCursor_ + 1U) % kPtsRingSize;

    return api.appSrcPushBuffer(appsrc_, rawBuf) == kGstFlowOk;
}

GstPullStatus GStreamerHwSession::pullFrame(VideoFrame& dst, std::uint32_t& outFrameId,
                                            std::uint64_t timeoutNs) noexcept {
    if (pipeline_ == nullptr || appsink_ == nullptr) { return GstPullStatus::Error; }
    const GstApi& api = gstApi();
    if (!api.loaded) { return GstPullStatus::Error; }

    void* sample = api.appSinkTryPullSample(appsink_, timeoutNs);
    if (sample == nullptr) {
        return busHasError(api, bus_) ? GstPullStatus::Error : GstPullStatus::Empty;
    }

    const void* caps = api.sampleGetCaps(sample);
    void* rawBuf = api.sampleGetBuffer(sample);
    if (caps == nullptr || rawBuf == nullptr) {
        api.miniObjectUnref(sample);
        return GstPullStatus::Error;
    }

    const void* structure = api.capsGetStructure(caps, 0U);
    int width = 0;
    int height = 0;
    if (structure == nullptr || api.structureGetInt(structure, "width", &width) == 0 ||
        api.structureGetInt(structure, "height", &height) == 0 || width <= 0 || height <= 0) {
        api.miniObjectUnref(sample);
        return GstPullStatus::Error;
    }

    const char* colorimetry = api.structureGetString(structure, "colorimetry");
    dst.range = (colorimetry != nullptr && colorimetry[0] == '1' && colorimetry[1] == ':')
                    ? VideoColorRange::Full
                    : VideoColorRange::Limited;
    const char* formatStr = api.structureGetString(structure, "format");
    const char* drmFormatStr = api.structureGetString(structure, "drm-format");
    const bool isP010 = (formatStr != nullptr && std::strcmp(formatStr, "P010_10LE") == 0) ||
                        (drmFormatStr != nullptr && std::strncmp(drmFormatStr, "P010", 4U) == 0);
    const std::uint64_t drmModifier = parseGstDmaBufModifier(drmFormatStr);
    dst.colorSpace = colorimetryIsHdr10(colorimetry) ? dish::screen::VideoColorSpace::Bt2020PqHdr10
                                                     : dish::screen::VideoColorSpace::Bt709Sdr;

    const auto* buf = static_cast<const GstBufferLayout*>(rawBuf);
    if (buf->pts != kGstClockTimeNone) {
        bool matched = false;
        for (const PtsFrameEntry& entry : ptsRing_) {
            if (entry.valid && entry.ptsNs == buf->pts) {
                outFrameId = entry.frameId;
                matched = true;
                break;
            }
        }
        if (!matched) {
            const std::uint64_t dur = gstFrameDurationNs(nominalFps_);
            outFrameId = static_cast<std::uint32_t>(dur > 0ULL ? (buf->pts / dur) : 0ULL);
        }
    }

    const auto uw = static_cast<std::uint32_t>(width);
    const auto uh = static_cast<std::uint32_t>(height);
    dst.cropX = 0U;
    dst.cropY = 0U;
    dst.visibleWidth = uw;
    dst.visibleHeight = uh;
    if (api.bufferGetMeta != nullptr && api.videoCropMetaApiGetType != nullptr) {
        const std::size_t cropApiType = api.videoCropMetaApiGetType();
        if (cropApiType != 0U) {
            const auto* crop =
                static_cast<const GstVideoCropMetaLayout*>(api.bufferGetMeta(rawBuf, cropApiType));
            if (crop != nullptr && crop->width > 0U && crop->height > 0U &&
                static_cast<std::uint64_t>(crop->x) + static_cast<std::uint64_t>(crop->width) <=
                    static_cast<std::uint64_t>(uw) &&
                static_cast<std::uint64_t>(crop->y) + static_cast<std::uint64_t>(crop->height) <=
                    static_cast<std::uint64_t>(uh)) {
                dst.cropX = crop->x;
                dst.cropY = crop->y;
                dst.visibleWidth = crop->width;
                dst.visibleHeight = crop->height;
            }
        }
    }

    // Zero-copy DMA-BUF fast path: export directly without CPU readback.
    if (dmaBufPipeline_ && tryExportGstDmaBuf(api, static_cast<GstSamplePool*>(samplePool_), sample,
                                              rawBuf, uw, uh, isP010, drmModifier, dst)) {
        api.miniObjectUnref(sample);
        return GstPullStatus::Frame;
    }

    bool copied = false;
    void* meta = api.bufferGetVideoMeta(rawBuf);
    if (meta != nullptr) {
        GstMapInfoLayout mapY{};
        GstMapInfoLayout mapUv{};
        void* yPtr = nullptr;
        void* uvPtr = nullptr;
        int yStride = 0;
        int uvStride = 0;
        if (api.videoMetaMap(meta, 0U, &mapY, &yPtr, &yStride, kGstMapRead) != 0) {
            if (api.videoMetaMap(meta, 1U, &mapUv, &uvPtr, &uvStride, kGstMapRead) != 0) {
                if (yStride > 0 && uvStride > 0) {
                    copied = copySemiPlanar(
                        static_cast<const std::uint8_t*>(yPtr), static_cast<std::size_t>(yStride),
                        static_cast<const std::uint8_t*>(uvPtr), static_cast<std::size_t>(uvStride),
                        uw, uh, isP010, dst);
                }
                api.videoMetaUnmap(meta, 1U, &mapUv);
            }
            api.videoMetaUnmap(meta, 0U, &mapY);
        }
    } else {
        GstMapInfoLayout mapFull{};
        if (api.bufferMap(rawBuf, &mapFull, kGstMapRead) != 0) {
            const std::uint32_t rowBytes = isP010 ? (uw * 2U) : uw;
            const std::uint32_t srcStride = (rowBytes + 3U) & ~3U;
            const std::uint32_t alignedH = (uh + 1U) & ~1U;
            const std::size_t uvOffset =
                static_cast<std::size_t>(srcStride) * static_cast<std::size_t>(alignedH);
            const auto uvRows = static_cast<std::size_t>((uh + 1U) / 2U);
            const std::size_t needed = uvOffset + (static_cast<std::size_t>(srcStride) * uvRows);
            if (mapFull.data != nullptr && mapFull.size >= needed) {
                copied = copySemiPlanar(mapFull.data, static_cast<std::size_t>(srcStride),
                                        mapFull.data + uvOffset,
                                        static_cast<std::size_t>(srcStride), uw, uh, isP010, dst);
            }
            api.bufferUnmap(rawBuf, &mapFull);
        }
    }

    api.miniObjectUnref(sample);
    return copied ? GstPullStatus::Frame : GstPullStatus::Error;
}

} // namespace dish::source::screen
