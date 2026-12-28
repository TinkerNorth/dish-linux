// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Live interface text scaling, D-80 layout constants, and monotonic rail collapse.

#include "ScopedThemeState.h"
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
#include <QString>
#include <QVariant>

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
    const dish::test::ScopedThemeState restoreTheme;
    setActiveAppearance(Appearance::Dark, false);

    ThemeBridge bridge;
    CHECK(bridge.surfaceFloating() == QColor::fromRgba(DishTokens::kDark.surfaceFloating));
    CHECK(bridge.micChipLive() == QColor::fromRgba(DishTokens::kDarkComponents.micChipLive));
    CHECK(bridge.shadowFloatingColor() ==
          QColor::fromRgba(DishTokens::kDarkShadows.floating.color));
    CHECK(bridge.shadowFloatingY() == 6);
    CHECK(bridge.shadowFloatingBlur() == 16);
    CHECK(bridge.shadowOverlayColor() == QColor::fromRgba(DishTokens::kDarkShadows.overlay.color));
    CHECK(bridge.shadowOverlayY() == 12);
    CHECK(bridge.shadowOverlayBlur() == 32);

    setActiveAppearance(Appearance::Light, false);
    CHECK(bridge.surfaceFloating() == QColor::fromRgba(DishTokens::kLight.surfaceFloating));
    CHECK(bridge.micChipLive() == QColor::fromRgba(DishTokens::kLightComponents.micChipLive));
    CHECK(bridge.shadowFloatingColor() ==
          QColor::fromRgba(DishTokens::kLightShadows.floating.color));
    CHECK(bridge.shadowOverlayColor() == QColor::fromRgba(DishTokens::kLightShadows.overlay.color));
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

TEST_CASE("TokensBridge declares dynamic sansFamily/monoFamily NOTIFY fontFamilyChanged",
          "[chrome][tokens][portal]") {
    const QMetaObject& mo = TokensBridge::staticMetaObject;
    for (const char* name : {"sansFamily", "monoFamily"}) {
        const int idx = mo.indexOfProperty(name);
        REQUIRE(idx >= 0);
        const QMetaProperty prop = mo.property(idx);
        CHECK_FALSE(prop.isConstant());
        REQUIRE(prop.hasNotifySignal());
        CHECK(prop.notifySignal().name() == QByteArrayLiteral("fontFamilyChanged"));
    }
    CHECK(mo.indexOfProperty("portalSubscribed") >= 0);
    CHECK(ThemeBridge::staticMetaObject.indexOfProperty("portalSubscribed") >= 0);
}

TEST_CASE("TokensBridge applies pushed Settings portal values live without blocking Read",
          "[chrome][tokens][portal]") {
    TokensBridge tokens;
    tokens.setUiScaleOverride(0.0);

    int motionChanges = 0;
    int scaleChanges = 0;
    QObject::connect(&tokens, &TokensBridge::reducedMotionChanged, [&] { ++motionChanges; });
    QObject::connect(&tokens, &TokensBridge::scaleChanged, [&] { ++scaleChanges; });

    // 1. org.freedesktop.appearance reduced-motion wins over GNOME/KDE keys.
    tokens.applyPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                              QStringLiteral("reduced-motion"), QVariant(1u));
    CHECK(tokens.reducedMotion());

    tokens.applyPortalSetting(QStringLiteral("org.gnome.desktop.interface"),
                              QStringLiteral("enable-animations"), QVariant(true));
    CHECK(tokens.reducedMotion());

    tokens.applyPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                              QStringLiteral("reduced-motion"), QVariant(0u));
    CHECK_FALSE(tokens.reducedMotion());

    // 2. KDE portal font updates textScale live, and GNOME text-scaling-factor takes precedence.
    tokens.applyPortalSetting(QStringLiteral("org.kde.kdeglobals.General"), QStringLiteral("font"),
                              QVariant(QStringLiteral("Noto Sans,12.5,-1,5,400,0,0")));
    CHECK(tokens.textScale() == Approx(1.25));
    CHECK(scaleChanges >= 1);

    tokens.applyPortalSetting(QStringLiteral("org.gnome.desktop.interface"),
                              QStringLiteral("text-scaling-factor"), QVariant(1.5));
    CHECK(tokens.textScale() == Approx(1.5));
    CHECK(motionChanges >= 1);
}

TEST_CASE("ThemeBridge applies pushed Settings portal values live without blocking Read",
          "[chrome][theme][portal]") {
    using namespace dish::ui;
    const dish::test::ScopedThemeState restoreTheme;
    setActiveHighContrast(false);

    ThemeBridge bridge;
    int paletteSignals = 0;
    int appearanceSignals = 0;
    QObject::connect(&bridge, &ThemeBridge::paletteChanged, [&] { ++paletteSignals; });
    QObject::connect(&bridge, &ThemeBridge::systemAppearanceChanged, [&] { ++appearanceSignals; });

    bridge.applyPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                              QStringLiteral("color-scheme"), QVariant(1u));
    REQUIRE(bridge.lastSystemAppearance().has_value());
    CHECK(*bridge.lastSystemAppearance() == Appearance::Dark);
    CHECK(appearanceSignals == 1);

    bridge.applyPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                              QStringLiteral("color-scheme"), QVariant(2u));
    REQUIRE(bridge.lastSystemAppearance().has_value());
    CHECK(*bridge.lastSystemAppearance() == Appearance::Light);
    CHECK(appearanceSignals == 2);

    bridge.applyPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                              QStringLiteral("contrast"), QVariant(0u));
    bridge.applyPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                              QStringLiteral("contrast"), QVariant(1u));
    CHECK(bridge.highContrast());
    CHECK(paletteSignals >= 1);
}

TEST_CASE("ThemeBridge exposes D-91 pictureGround (#000000) across all palettes",
          "[chrome][theme][d91]") {
    using namespace dish::ui;
    const dish::test::ScopedThemeState restoreTheme;
    ThemeBridge bridge;

    const auto checkPalette = [&](const ThemePalette& pal) {
        setActivePalette(pal);
        CHECK(bridge.pictureGround() == QColor::fromRgba(0xFF000000u));
        CHECK(bridge.pictureGround().name() == QStringLiteral("#000000"));
    };

    checkPalette(darkPalette());
    checkPalette(lightPalette());
    checkPalette(darkHighContrastPalette());
    checkPalette(lightHighContrastPalette());
}

TEST_CASE("TokensBridge computes D-91 desktop playCardHeight across 1.00x..2.25x",
          "[chrome][tokens][d91]") {
    TokensBridge tokens;
    constexpr std::array<std::pair<double, int>, 6> kExpected{{
        {1.0, 206},
        {1.25, 230},
        {1.5, 252},
        {1.75, 276},
        {2.0, 296},
        {2.25, 320},
    }};
    for (const auto& [scale, expectedHeight] : kExpected) {
        tokens.setUiScaleOverride(scale);
        INFO("scale=" << scale);
        CHECK(tokens.playCardHeight() == expectedHeight);
        CHECK(tokens.appTileHeight() >= 76);
    }
}

TEST_CASE("TokensBridge and ThemeBridge expose D-103/D-104 art scrim and library layout tokens",
          "[chrome][tokens][theme][d103][d104]") {
    using namespace dish::ui;
    const dish::test::ScopedThemeState restoreTheme;
    TokensBridge tokens;
    CHECK(tokens.desktopInspectorWidth() == 340);
    CHECK(tokens.posterCardMinWidth() == 156);
    CHECK(tokens.artScrim() == QColor::fromRgba(DishTokens::kDarkComponents.artScrim));
    CHECK(tokens.artOnScrim() == QColor::fromRgba(DishTokens::kDarkComponents.artOnScrim));

    ThemeBridge theme;
    setActiveAppearance(Appearance::Dark, false);
    CHECK(theme.artScrim() == QColor::fromRgba(DishTokens::kDarkComponents.artScrim));
    CHECK(theme.artOnScrim() == QColor::fromRgba(DishTokens::kDarkComponents.artOnScrim));

    setActiveAppearance(Appearance::Light, false);
    CHECK(theme.artScrim() == QColor::fromRgba(DishTokens::kLightComponents.artScrim));
    CHECK(theme.artOnScrim() == QColor::fromRgba(DishTokens::kLightComponents.artOnScrim));

    // Tokens.windowVisible pauses decorative animations when hidden/minimized.
    CHECK(tokens.windowVisible());
    tokens.setWindowVisible(false);
    CHECK_FALSE(tokens.windowVisible());
    tokens.setWindowVisible(true);
    CHECK(tokens.windowVisible());

    // C++ Tokens.monoTabularFont avoids Qt 6.12 qmlcachegen font.features JS literal.
    const QFont tabFont = tokens.monoTabularFont();
    CHECK(tabFont.pixelSize() == tokens.textMonoDetail());

    // Wave 0 Telemetry HUD & 8-stop FNV-1a fallback palette tokens.
    CHECK(theme.telemetryHudScrim() ==
          QColor::fromRgba(DishTokens::kLightComponents.telemetryHudScrim));
    CHECK(theme.telemetryHudText() ==
          QColor::fromRgba(DishTokens::kLightComponents.telemetryHudText));
    for (int i = 0; i < 8; ++i) {
        CHECK(theme.fallbackStopStart(i).isValid());
        CHECK(theme.fallbackStopEnd(i).isValid());
    }
}
