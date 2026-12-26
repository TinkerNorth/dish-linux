// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/GStreamerHwDecoder.h"

#include <dlfcn.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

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
constexpr std::uint64_t kPtsUnitNs = 1'000'000ULL;
constexpr unsigned int kAppsinkMaxBuffers = 2U;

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
    using MiniObjectUnrefFn = void (*)(void*);
    using CapsFromStringFn = void* (*)(const char*);
    using CapsGetStructureFn = const void* (*)(const void*, unsigned int);
    using StructureGetIntFn = int (*)(const void*, const char*, int*);
    using StructureGetStringFn = const char* (*)(const void*, const char*);
    using BufferNewAllocateFn = void* (*)(void*, std::size_t, void*);
    using BufferFillFn = std::size_t (*)(void*, std::size_t, const void*, std::size_t);
    using BufferMapFn = int (*)(void*, GstMapInfoLayout*, int);
    using BufferUnmapFn = void (*)(void*, GstMapInfoLayout*);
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
    MiniObjectUnrefFn miniObjectUnref = nullptr;
    CapsFromStringFn capsFromString = nullptr;
    CapsGetStructureFn capsGetStructure = nullptr;
    StructureGetIntFn structureGetInt = nullptr;
    StructureGetStringFn structureGetString = nullptr;
    BufferNewAllocateFn bufferNewAllocate = nullptr;
    BufferFillFn bufferFill = nullptr;
    BufferMapFn bufferMap = nullptr;
    BufferUnmapFn bufferUnmap = nullptr;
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

    ObjectSetFn objectSet = nullptr;

    bool loaded = false;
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
        // RTLD_NODELETE: GStreamer/GLib register global GType metadata that
        // cannot be safely unloaded for the remainder of the process lifetime.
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

struct BuiltPipeline {
    void* pipeline = nullptr;
    void* appsrc = nullptr;
    void* appsink = nullptr;
    void* bus = nullptr;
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
}

bool buildPipeline(const GstApi& api, bool isHevc, GstHwBackendKind kind, bool preferP010,
                   BuiltPipeline& out) noexcept {
    out = BuiltPipeline{};
    const char* parserName = isHevc ? "h265parse" : "h264parse";
    const char* decoderName = gstHwFactoryName(isHevc, kind);
    if (!factoryExists(api, "appsrc") || !factoryExists(api, parserName) ||
        !factoryExists(api, decoderName) || !factoryExists(api, "videoconvert") ||
        !factoryExists(api, "appsink")) {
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
    void* convert = makeAndAdd("videoconvert", "conv");
    void* appsink = makeAndAdd("appsink", "sink");
    if (appsrc == nullptr || parser == nullptr || hwdec == nullptr || convert == nullptr ||
        appsink == nullptr) {
        destroyPipeline(api, out);
        return false;
    }

    const char* inCapsStr = isHevc ? (preferP010 ? "video/x-h265,stream-format=byte-stream,"
                                                   "alignment=au,profile=main-10"
                                                 : "video/x-h265,stream-format=byte-stream,"
                                                   "alignment=au")
                                   : "video/x-h264,stream-format=byte-stream,alignment=au";
    const char* outCapsStr =
        preferP010 ? "video/x-raw,format=P010_10LE" : "video/x-raw,format={NV12,P010_10LE}";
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

    const bool linked =
        api.elementLink(appsrc, parser) != 0 && api.elementLink(parser, hwdec) != 0 &&
        api.elementLink(hwdec, convert) != 0 && api.elementLink(convert, appsink) != 0;
    if (!linked) {
        destroyPipeline(api, out);
        return false;
    }

    out.appsrc = appsrc;
    out.appsink = appsink;
    out.bus = api.elementGetBus(out.pipeline);
    return true;
}

bool busHasError(const GstApi& api, void* bus) noexcept {
    if (bus == nullptr) { return false; }
    void* msg = api.busPopFiltered(bus, kGstMessageError);
    if (msg == nullptr) { return false; }
    api.miniObjectUnref(msg);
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

bool probeGStreamerHwDecoder(bool isHevc, GstHwBackendKind kind) noexcept {
    const GstApi& api = gstApi();
    if (!api.loaded) { return false; }

    BuiltPipeline built;
    if (!buildPipeline(api, isHevc, kind, /*preferP010=*/false, built)) { return false; }

    const int rc = api.elementSetState(built.pipeline, kGstStateReady);
    const bool ok = (rc != kGstStateChangeFailure) && !busHasError(api, built.bus);
    destroyPipeline(api, built);
    return ok;
}

bool probeGStreamerHwHdr10(GstHwBackendKind kind) noexcept {
    const GstApi& api = gstApi();
    if (!api.loaded) { return false; }

    BuiltPipeline built;
    if (!buildPipeline(api, /*isHevc=*/true, kind, /*preferP010=*/true, built)) { return false; }

    const int rc = api.elementSetState(built.pipeline, kGstStateReady);
    const bool ok = (rc != kGstStateChangeFailure) && !busHasError(api, built.bus);
    destroyPipeline(api, built);
    return ok;
}

bool GStreamerHwSession::open(bool isHevc, GstHwBackendKind kind, bool preferP010) noexcept {
    close();
    const GstApi& api = gstApi();
    if (!api.loaded) { return false; }

    BuiltPipeline built;
    if (!buildPipeline(api, isHevc, kind, preferP010, built)) {
        if (!preferP010 || !buildPipeline(api, isHevc, kind, /*preferP010=*/false, built)) {
            return false;
        }
    }

    if (api.elementSetState(built.pipeline, kGstStatePlaying) == kGstStateChangeFailure ||
        busHasError(api, built.bus)) {
        destroyPipeline(api, built);
        return false;
    }

    pipeline_ = built.pipeline;
    appsrc_ = built.appsrc;
    appsink_ = built.appsink;
    bus_ = built.bus;
    return true;
}

void GStreamerHwSession::close() noexcept {
    if (pipeline_ == nullptr && bus_ == nullptr) { return; }
    const GstApi& api = gstApi();
    if (api.loaded) {
        if (appsrc_ != nullptr) { api.appSrcEndOfStream(appsrc_); }
        BuiltPipeline built{pipeline_, appsrc_, appsink_, bus_};
        destroyPipeline(api, built);
    }
    pipeline_ = nullptr;
    appsrc_ = nullptr;
    appsink_ = nullptr;
    bus_ = nullptr;
}

bool GStreamerHwSession::pushAccessUnit(const std::uint8_t* data, std::size_t size,
                                        std::uint32_t frameId) noexcept {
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
    buf->pts = static_cast<std::uint64_t>(frameId) * kPtsUnitNs;
    buf->dts = kGstClockTimeNone;

    // gst_app_src_push_buffer takes full ownership of rawBuf even on error.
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
    const bool isP010 = formatStr != nullptr && std::strcmp(formatStr, "P010_10LE") == 0;
    dst.colorSpace = colorimetryIsHdr10(colorimetry) ? dish::screen::VideoColorSpace::Bt2020PqHdr10
                                                     : dish::screen::VideoColorSpace::Bt709Sdr;

    const auto* buf = static_cast<const GstBufferLayout*>(rawBuf);
    if (buf->pts != kGstClockTimeNone) {
        outFrameId = static_cast<std::uint32_t>(buf->pts / kPtsUnitNs);
    }

    const auto uw = static_cast<std::uint32_t>(width);
    const auto uh = static_cast<std::uint32_t>(height);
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
