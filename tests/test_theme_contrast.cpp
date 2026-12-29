// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// WCAG 2.1 floors over the ACTUAL ThemePalette values across dark, light,
// dark high-contrast and light high-contrast (D-47), plus the Linux desktop
// accent focus-ring lift (D-26).

#include "UI/Theme.h"
#include "qml/chrome/ThemeBridge.h"

#include <catch2/catch_test_macros.hpp>

#include <QColor>

using dish::ui::darkHighContrastPalette;
using dish::ui::darkPalette;
using dish::ui::hex;
using dish::ui::liftFocusRingColor;
using dish::ui::lightHighContrastPalette;
using dish::ui::lightPalette;
using dish::ui::ThemePalette;
using dish::ui::wcagContrastRatio;

namespace {

void requireContrast(QRgb fg, QRgb bg, double floorRatio, const char* what) {
    const double ratio = wcagContrastRatio(fg, bg);
    INFO(what << ": " << hex(fg).toStdString() << " on " << hex(bg).toStdString() << " = " << ratio
              << " : 1, floor " << floorRatio);
    REQUIRE(ratio >= floorRatio);
}

void requirePaletteContrast(const ThemePalette& p, const char* palette) {
    INFO("palette: " << palette);
    requireContrast(p.onSurface, p.surface, 4.5, "onSurface on surface");
    requireContrast(p.muted, p.surface, 4.5, "muted on surface");
    requireContrast(p.mutedStrong, p.surface, 4.5, "mutedStrong on surface");
    requireContrast(p.primary, p.background, 4.5, "primary on background");
    requireContrast(p.disabledFg, p.surface, 3.0, "disabledFg on surface");
    requireContrast(p.outlineStrong, p.surface, 3.0, "outlineStrong on surface");
    requireContrast(p.glyph, p.surface, 3.0, "glyph on surface");
    requireContrast(p.success, p.surface, 3.0, "success on surface");
    requireContrast(p.warning, p.surface, 3.0, "warning on surface");
    requireContrast(p.error, p.surface, 3.0, "error on surface");
}

} // namespace

TEST_CASE("dark palette clears every contrast floor", "[theme][contrast]") {
    requirePaletteContrast(darkPalette(), "dark");
}

TEST_CASE("light palette clears every contrast floor", "[theme][contrast]") {
    requirePaletteContrast(lightPalette(), "light");
}

TEST_CASE("high-contrast palettes step outlineSubtle and muted and clear every floor",
          "[theme][contrast]") {
    const ThemePalette& darkHc = darkHighContrastPalette();
    const ThemePalette& lightHc = lightHighContrastPalette();
    requirePaletteContrast(darkHc, "dark-hc");
    requirePaletteContrast(lightHc, "light-hc");

    REQUIRE(darkHc.muted == darkHc.onSurface);
    REQUIRE(darkHc.outlineSubtle == darkHc.outlineStrong);
    requireContrast(darkHc.outlineSubtle, darkHc.surface, 3.0, "dark-hc outlineSubtle");

    REQUIRE(lightHc.muted == lightHc.onSurface);
    REQUIRE(lightHc.outlineSubtle == lightHc.outlineStrong);
    requireContrast(lightHc.outlineSubtle, lightHc.surface, 3.0, "light-hc outlineSubtle");
}

TEST_CASE("text on the filled accent is legible in both palettes", "[theme][contrast]") {
    requireContrast(darkPalette().onPrimary, darkPalette().primary, 4.5, "dark onPrimary");
    requireContrast(lightPalette().onPrimary, lightPalette().primary, 4.5, "light onPrimary");
}

TEST_CASE("the brand glyph is a real token and not the baked SVG hex on light",
          "[theme][contrast]") {
    REQUIRE(lightPalette().glyph != darkPalette().glyph);
    REQUIRE(wcagContrastRatio(darkPalette().glyph, lightPalette().surface) < 3.0);
    requireContrast(lightPalette().glyph, lightPalette().surface, 3.0, "light glyph");
}

TEST_CASE("the disabled foreground is never multiplied by an opacity to reach its floor",
          "[theme][contrast]") {
    for (const auto& p : {darkPalette(), lightPalette()}) {
        requireContrast(p.disabledFg, p.surface, 3.0, "disabledFg unmultiplied");
    }
    REQUIRE(darkPalette().disabledFg != darkPalette().mutedStrong);
    REQUIRE(lightPalette().disabledFg != lightPalette().mutedStrong);
}

TEST_CASE("mutedStrong is readable enough to carry a reason line", "[theme][contrast]") {
    for (const auto& p : {darkPalette(), lightPalette()}) {
        requireContrast(p.mutedStrong, p.surface, 4.5, "mutedStrong on surface");
        requireContrast(p.mutedStrong, p.background, 4.5, "mutedStrong on background");
    }
}

TEST_CASE("Linux focus ring lifts low-contrast desktop accents to >= 3:1 on surface and background",
          "[theme][contrast]") {
    for (const auto& p : {darkPalette(), lightPalette()}) {
        REQUIRE(liftFocusRingColor(std::nullopt, p.primary, p.surface, p.background, p.onSurface) ==
                p.primary);

        for (QRgb accent : {qRgb(0x10, 0x14, 0x28), qRgb(0xEE, 0xF2, 0xFA), qRgb(0xFF, 0xA0, 0x00),
                            qRgb(0x35, 0x84, 0xE4), qRgb(0x91, 0x41, 0xAC)}) {
            const QRgb lifted =
                liftFocusRingColor(accent, p.primary, p.surface, p.background, p.onSurface);
            requireContrast(lifted, p.surface, 3.0, "lifted focus ring on surface");
            requireContrast(lifted, p.background, 3.0, "lifted focus ring on background");
        }
    }
}

TEST_CASE("Settings portal parsers handle color-scheme, reduced-motion, and text-scale",
          "[theme][portal]") {
    using dish::ui::Appearance;
    using dish::ui::parsePortalColorScheme;
    using dish::ui::parsePortalReducedMotion;
    using dish::ui::parsePortalTextScale;

    CHECK(parsePortalColorScheme(QVariant(1u)) == Appearance::Dark);
    CHECK(parsePortalColorScheme(QVariant(2u)) == Appearance::Light);
    CHECK_FALSE(parsePortalColorScheme(QVariant(0u)).has_value());
    CHECK_FALSE(parsePortalColorScheme(QVariant()).has_value());

    CHECK(parsePortalReducedMotion(QVariant(1u)) == true);
    CHECK(parsePortalReducedMotion(QVariant(0u)) == false);
    CHECK_FALSE(parsePortalReducedMotion(QVariant(2u)).has_value());
    CHECK_FALSE(parsePortalReducedMotion(QVariant()).has_value());

    // GNOME text-scaling-factor wins over KDE font; KDE font falls back when GNOME absent.
    const auto gnomeScale =
        parsePortalTextScale(QVariant(1.5), QVariant(QStringLiteral("Noto Sans,12,-1,5,400,0,0")));
    REQUIRE(gnomeScale.has_value());
    CHECK(*gnomeScale == 1.5);

    const auto kdeScale =
        parsePortalTextScale(QVariant(), QVariant(QStringLiteral("Noto Sans,12.5,-1,5,400,0,0")));
    REQUIRE(kdeScale.has_value());
    CHECK(*kdeScale == 1.25);

    // Clamps out-of-range factors into [1.0 .. 2.25].
    const auto highScale = parsePortalTextScale(QVariant(4.0), QVariant());
    REQUIRE(highScale.has_value());
    CHECK(*highScale == 2.25);
    CHECK_FALSE(parsePortalTextScale(QVariant(), QVariant()).has_value());
}

TEST_CASE("dark-cinema playPill tokens clear WCAG contrast and never leak Light-HC teal",
          "[theme][contrast][play-pill]") {
    using dish::chrome::ThemeBridge;
    using dish::ui::Appearance;

    const QRgb pillBg = DishTokens::kDarkComponents.playPillSurface;
    const QRgb keyBg = DishTokens::kDarkComponents.playPillKeySurface;
    requireContrast(DishTokens::kDarkComponents.playPillText, pillBg, 4.5, "playPillText");
    requireContrast(DishTokens::kDarkComponents.playPillMuted, pillBg, 4.5, "playPillMuted");
    requireContrast(DishTokens::kDarkComponents.playPillSuccess, pillBg, 4.5, "playPillSuccess");
    requireContrast(DishTokens::kDarkComponents.playPillDisabled, pillBg, 3.0, "playPillDisabled");
    requireContrast(DishTokens::kDarkComponents.playPillText, keyBg, 4.5,
                    "playPillText on playPillKeySurface");

    // ERR-UX-03: Under Light High Contrast, playPill* stays dark-cinema and playPillActiveFill
    // must use kDarkHighContrast.primaryFill rather than Light primaryFill().
    const auto prevApp = dish::ui::activeAppearance();
    const bool prevHc = dish::ui::activeHighContrast();
    ThemeBridge bridge;
    dish::ui::setActiveAppearance(Appearance::Light, true);
    CHECK(bridge.playPillSurface().rgba() ==
          DishTokens::kDarkHighContrastComponents.playPillSurface);
    CHECK(bridge.playPillSuccess().rgba() ==
          DishTokens::kDarkHighContrastComponents.playPillSuccess);
    CHECK(bridge.playPillKeySurface().rgba() ==
          DishTokens::kDarkHighContrastComponents.playPillKeySurface);
    CHECK(bridge.playPillDisabled().rgba() ==
          DishTokens::kDarkHighContrastComponents.playPillDisabled);
    CHECK(bridge.playPillActiveFill().rgba() == DishTokens::kDarkHighContrast.primaryFill);
    CHECK(bridge.playPillActiveFill().rgba() != bridge.primaryFill().rgba());
    CHECK(bridge.qrQuietZone().rgba() == 0xFFFFFFFFu);
    CHECK(bridge.qrModule().rgba() == 0xFF000000u);

    dish::ui::setActiveAppearance(prevApp, prevHc);
}
