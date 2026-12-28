// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// WaylandVideoHints feature gating (set_max_cll/set_max_fall, mastering
// luminance, fractional-scale physical pixel normalization, surfaceTaggedPq),
// VideoFrameSurface crop dimensions, and DecoderLoad zero-count safety.

#include <catch2/catch_test_macros.hpp>

#include "core/screen/DecoderLoad.h"
#include "source/screen/VideoFrameSurface.h"
#include "source/screen/WaylandVideoHints.h"

TEST_CASE("WaylandVideoHints feature-gates max_cll/max_fall and normalizes fractional DPI",
          "[wayland][video][hdr]") {
    using namespace dish::source::screen;

    Hdr10MasteringMeta meta{};
    meta.maxLuminanceNits = 1000U;
    meta.minLuminanceTenThousandths = 50U;
    meta.maxCll = 1000U;
    meta.maxFall = 400U;

    CHECK(canSendMaxCllFall(true, true, meta));
    CHECK(canSendMaxCllFall(true, false, meta));
    CHECK(canSendMaxCllFall(false, true, meta));
    CHECK_FALSE(canSendMaxCllFall(false, false, meta));

    Hdr10MasteringMeta zeroCll = meta;
    zeroCll.maxCll = 0U;
    zeroCll.maxFall = 0U;
    CHECK_FALSE(canSendMaxCllFall(true, true, zeroCll));

    // Fractional scale 1.5x on 2560x1440 yields logical 1706x960 -> 2559x1440;
    // must normalize the odd 2559 up to even 2560.
    const auto sz15 = computePhysicalScreenSize(1706, 960, 1.5);
    CHECK(sz15.width == 2560);
    CHECK(sz15.height == 1440);

    // 1.25x on 1920x1080 -> logical 1536x864 -> exact 1920x1080.
    const auto sz125 = computePhysicalScreenSize(1536, 864, 1.25);
    CHECK(sz125.width == 1920);
    CHECK(sz125.height == 1080);

    // Null window never claims PQ surface tagging.
    CHECK_FALSE(isSurfaceTaggedPq(nullptr));
}

TEST_CASE("VideoFrameSurface respects GstVideoCropMeta visible bounds", "[video][crop]") {
    dish::source::screen::VideoFrameSurface surf{};
    surf.width = 1920U;
    surf.height = 1088U;
    CHECK(surf.effectiveVisibleWidth() == 1920U);
    CHECK(surf.effectiveVisibleHeight() == 1088U);

    surf.cropX = 0U;
    surf.cropY = 0U;
    surf.visibleWidth = 1920U;
    surf.visibleHeight = 1080U;
    CHECK(surf.effectiveVisibleWidth() == 1920U);
    CHECK(surf.effectiveVisibleHeight() == 1080U);
}

TEST_CASE("DecoderLoad empty window never reads uninitialized slot 0", "[screen][decoder]") {
    dish::screen::DecoderLoad load;
    CHECK(load.decode10us(1'000'000ULL) == 0U);
    CHECK_FALSE(load.hasStopped(1'000'000ULL));

    // Feed and retire a frame while empty: judge() must see count_ == 0U && atTheDoor == 0U.
    load.given(1U, 100'000ULL);
    load.left(1U, 104'000ULL);
    load.judge(0U, 104'000ULL);
    CHECK_FALSE(load.hasStopped(5'000'000ULL));
    CHECK_FALSE(load.isBehind());
}
