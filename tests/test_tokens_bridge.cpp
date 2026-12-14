// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Live interface text scaling, D-80 layout constants, and monotonic rail collapse.

#include "UI/DishTokens.h"
#include "UI/Theme.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QMetaMethod>
#include <QMetaObject>
#include <QMetaProperty>
#include <QObject>

#include <algorithm>
#include <array>

using Catch::Approx;
using dish::chrome::ThemeBridge;
using dish::chrome::TokensBridge;

TEST_CASE("TokensBridge declares all 13 text* properties with NOTIFY scaleChanged",
          "[chrome][tokens][d80]") {
    const QMetaObject& mo = TokensBridge::staticMetaObject;
    constexpr std::array<const char*, 13> kTextProps = {
        "textDisplay", "textHero",       "textStatus",  "textTitle",   "textHeading",
        "textBase",    "textDetail",     "textSummary", "textCaption", "textEyebrow",
        "textMono",    "textMonoDetail", "textNumeric",
    };

    for (const char* name : kTextProps) {
        const int idx = mo.indexOfProperty(name);
        INFO("property: " << name);
        REQUIRE(idx >= 0);
        const QMetaProperty prop = mo.property(idx);
        CHECK_FALSE(prop.isConstant());
        REQUIRE(prop.hasNotifySignal());
        CHECK(prop.notifySignal().name() == QByteArrayLiteral("scaleChanged"));
    }
}

TEST_CASE("TokensBridge scales all 13 text* roles live across 1.0x..2.25x and emits scaleChanged",
          "[chrome][tokens][d80]") {
    TokensBridge tokens;
    tokens.setUiScaleOverride(1.0);

    int emissions = 0;
    QObject::connect(&tokens, &TokensBridge::scaleChanged, [&emissions] { ++emissions; });

    // Re-applying the active scale is a no-op.
    tokens.setUiScaleOverride(1.0);
    CHECK(emissions == 0);

    constexpr std::array<double, 6> kScales = {1.25, 1.5, 1.75, 2.0, 2.25, 1.0};
    int expectedEmissions = 0;
    for (double scale : kScales) {
        tokens.setUiScaleOverride(scale);
        ++expectedEmissions;
        INFO("scale: " << scale);
        CHECK(emissions == expectedEmissions);
        CHECK(tokens.textScale() == Approx(scale));

        const auto expected = [scale](int basePx) { return dish::ui::scaleTextPx(basePx, scale); };
        CHECK(tokens.textDisplay() == expected(DishTokens::Text::display.size));
        CHECK(tokens.textHero() == expected(DishTokens::Text::numeric.size));
        CHECK(tokens.textStatus() == expected(DishTokens::Text::heading.size));
        CHECK(tokens.textTitle() == expected(DishTokens::Text::title.size));
        CHECK(tokens.textHeading() == expected(DishTokens::Text::heading.size));
        CHECK(tokens.textBase() == expected(DishTokens::Text::body.size));
        CHECK(tokens.textDetail() == expected(DishTokens::Text::detail.size));
        CHECK(tokens.textSummary() == expected(DishTokens::Text::detail.size));
        CHECK(tokens.textCaption() == expected(DishTokens::Text::caption.size));
        CHECK(tokens.textEyebrow() == expected(DishTokens::Text::eyebrow.size));
        CHECK(tokens.textMono() == expected(DishTokens::Text::mono.size));
        CHECK(tokens.textMonoDetail() == expected(DishTokens::Text::monoDetail.size));
        CHECK(tokens.textNumeric() == expected(DishTokens::Text::numeric.size));

        // Hard 12 px legibility floor across every role (D-75).
        CHECK(tokens.textDetail() >= 12);
        CHECK(tokens.textCaption() >= 12);
        CHECK(tokens.textEyebrow() >= 12);
        CHECK(tokens.textMono() >= 12);
        CHECK(tokens.textMonoDetail() >= 12);
    }

    // Spot-check 2.25x rendered sizes explicitly.
    tokens.setUiScaleOverride(2.25);
    CHECK(tokens.textDisplay() == 63);
    CHECK(tokens.textTitle() == 45);
    CHECK(tokens.textHeading() == 36);
    CHECK(tokens.textBase() == 32);
    CHECK(tokens.textDetail() == 27);
}

TEST_CASE("TokensBridge exposes all 16 DishTokens::Layout constants", "[chrome][tokens][d80]") {
    TokensBridge tokens;
    CHECK(tokens.windowMedium() == 600);
    CHECK(tokens.windowExpanded() == 840);
    CHECK(tokens.windowLarge() == 1200);
    CHECK(tokens.windowXlarge() == 1600);
    CHECK(tokens.windowHeightCompact() == 480);
    CHECK(tokens.windowHeightMedium() == 900);
    CHECK(tokens.cardMinWidth() == 328);
    CHECK(tokens.contentMaxReading() == 680);
    CHECK(tokens.contentMaxGrid() == 1440);
    CHECK(tokens.sheetMaxWidth() == 560);
    CHECK(tokens.minWindowWidth() == 640);
    CHECK(tokens.minWindowHeight() == 560);
    CHECK(tokens.windowDefaultWidth() == 1040);
    CHECK(tokens.windowDefaultHeight() == 660);
    CHECK(tokens.desktopCardWidth() == 340);
    CHECK(tokens.setupColumn() == 600);
    CHECK(tokens.floatingBarMaxWidth() == 520);
    CHECK(tokens.radiusFloating() == 24);
}

TEST_CASE("ThemeBridge exposes D-82 floating surface, mic live chip, and shadow tokens",
          "[chrome][theme][d82]") {
    using namespace dish::ui;
    const ThemePalette prev = paletteFor(activeAppearance(), activeHighContrast());
    setActivePalette(darkPalette());

    ThemeBridge bridge;
    CHECK(bridge.surfaceFloating() == QColor::fromRgba(DishTokens::kDark.surfaceFloating));
    CHECK(bridge.micChipLive() == QColor::fromRgba(DishTokens::kDarkComponents.micChipLive));
    CHECK(bridge.shadowFloatingColor() ==
          QColor::fromRgba(DishTokens::kDarkShadows.floating.color));
    CHECK(bridge.shadowFloatingY() == 6);
    CHECK(bridge.shadowFloatingBlur() == 16);
    CHECK(bridge.shadowOverlayColor() ==
          QColor::fromRgba(DishTokens::kDarkShadows.overlay.color));
    CHECK(bridge.shadowOverlayY() == 12);
    CHECK(bridge.shadowOverlayBlur() == 32);

    setActivePalette(lightPalette());
    CHECK(bridge.surfaceFloating() == QColor::fromRgba(DishTokens::kLight.surfaceFloating));
    CHECK(bridge.micChipLive() == QColor::fromRgba(DishTokens::kLightComponents.micChipLive));
    CHECK(bridge.shadowFloatingColor() ==
          QColor::fromRgba(DishTokens::kLightShadows.floating.color));
    CHECK(bridge.shadowOverlayColor() ==
          QColor::fromRgba(DishTokens::kLightShadows.overlay.color));

    setActivePalette(prev);
}

TEST_CASE("TokensBridge monotonic rail collapse never drops from 2 columns to 1 when widening",
          "[chrome][tokens][d80]") {
    TokensBridge tokens;
    tokens.setUiScaleOverride(1.0);

    CHECK(tokens.shouldCollapseRail(640));
    CHECK(tokens.shouldCollapseRail(940));
    CHECK(tokens.shouldCollapseRail(992));
    CHECK_FALSE(tokens.shouldCollapseRail(993));
    CHECK_FALSE(tokens.shouldCollapseRail(1040));

    // Monotonicity law across the full desktop range: available card columns never decrease as
    // window width grows, including right across the rail expand threshold.
    const auto columnsAt = [&](int windowWidth) {
        const bool collapsed = tokens.shouldCollapseRail(windowWidth);
        const int railW = collapsed ? tokens.railCompact() : tokens.railExpanded();
        const int canvasW = windowWidth - railW - 1 - 2 * tokens.pagePadding() - 16;
        const int stride = tokens.cardWidth() + tokens.cardGap();
        return std::max(1, (canvasW + tokens.cardGap()) / stride);
    };

    for (double scale : {1.0, 1.25, 1.5, 1.75, 2.0, 2.25}) {
        tokens.setUiScaleOverride(scale);
        int prevCols = 1;
        for (int w = tokens.minWindowWidth(); w <= 2200; ++w) {
            const int cols = columnsAt(w);
            INFO("scale=" << scale << " width=" << w << " prev=" << prevCols << " cols=" << cols);
            REQUIRE(cols >= prevCols);
            prevCols = cols;
        }
    }
}
