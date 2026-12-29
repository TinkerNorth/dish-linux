// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Colour tokens and desktop accessibility metrics sourced from DishTokens.h.

#pragma once

#include "UI/DishTokens.h"
#include "core/model/Appearance.h"
#include "core/model/WindowBounds.h"

#include <QColor>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>

class QObject;

namespace dish::ui {

struct ThemePalette {
    QRgb background;
    QRgb surface;
    QRgb surfaceDim;
    QRgb surfaceFloating;
    QRgb controlFill;
    QRgb primary;
    QRgb primaryDark;
    QRgb primaryStrong;
    QRgb onPrimary;
    QRgb primaryFill;
    QRgb onPrimaryFill;
    QRgb onSurface;
    QRgb muted;
    QRgb outline;
    QRgb outlineStrong;
    QRgb outlineSubtle;
    QRgb success;
    QRgb successFill;
    QRgb error;
    QRgb errorFill;
    QRgb warning;
    QRgb warningFill;
    QRgb pulse;
    QRgb pulseFill;
    QRgb glyph;
    QRgb disabledFg;
    QRgb disabledFill;
    QRgb mutedStrong;
    QRgb scrim;
    QRgb hoverWash;
    QRgb pressWash;
    QRgb dimBackground;
    QRgb dimText;
    QRgb dimCard;
    QRgb pictureGround;
    QRgb sessionPillFill;
    QRgb sessionPillText;
    QRgb micChipLive;
    QRgb artScrim;
    QRgb artOnScrim;
    QRgb telemetryHudScrim;
    QRgb telemetryHudBorder;
    QRgb telemetryHudText;
    QRgb telemetryHudMuted;
    QRgb playOverlayScrim;
    QRgb playSummonHandle;
    QRgb artTopScrim;
    QRgb padArrangeScrim;
    QRgb touchCursorReticle;
    QRgb padOverlayFill;
    QRgb padOverlayStroke;
    QRgb padOverlayHalo;
    QRgb padOverlayActiveFill;
    QRgb playPillSurface;
    QRgb playPillText;
    QRgb playPillMuted;
    QRgb playPillSuccess;
    QRgb playPillDisabled;
    QRgb playPillKeySurface;
    QRgb playPillBorder;
    QRgb qrQuietZone;
    QRgb qrModule;
    DishTokens::Shadows shadows;
};

static_assert(kWindowMinWidth == DishTokens::Layout::windowMinWidth,
              "WindowBounds.h must match DishTokens::Layout::windowMinWidth");
static_assert(kWindowMinHeight == DishTokens::Layout::windowMinHeight,
              "WindowBounds.h must match DishTokens::Layout::windowMinHeight");

struct BoxMetrics {
    double scale;
    int width;
    int controllerHeight;
    int bindingHeight;
    int pcHeight;
    int playHeight;
    int appTileHeight;
    int appTileSidePad;
    int controlHeight;
    int bandHeight;
    int rowHeight;
    int headerHeight;
    int lineHeightName;
    int lineHeightBody;
    int lineHeightDetail;
    int pxName;
    int pxBody;
    int pxDetail;
    int labelWidth;
    int batteryWidth;
    int rateWidth;
};

inline double clampTextScale(double scale) noexcept {
    if (!std::isfinite(scale)) { return 1.0; }
    return std::clamp(scale, 1.0, 2.25);
}

inline int scaleTextPx(int basePx, double rawScale) noexcept {
    const double s = std::isfinite(rawScale) && rawScale > 0.0 ? rawScale : 1.0;
    return std::max(12, static_cast<int>(std::llround(static_cast<double>(basePx) * s)));
}

struct WindowSize {
    int width;
    int height;
};

// Restored or default launch size clamped to [minWindow .. available - margin]
// (D-65, D-80) so compact laptops and screen changes never clip the window.
inline WindowSize clampedRestoredWindowSize(int savedWidth, int savedHeight, int availableWidth,
                                            int availableHeight,
                                            int margin = DishTokens::Space::pageInset) noexcept {
    int w = savedWidth > 0 ? std::max(DishTokens::Layout::windowMinWidth, savedWidth)
                           : DishTokens::Layout::windowDefaultWidth;
    int h = savedHeight > 0 ? std::max(DishTokens::Layout::windowMinHeight, savedHeight)
                            : DishTokens::Layout::windowDefaultHeight;
    if (availableWidth > 0) {
        w = std::max(DishTokens::Layout::windowMinWidth, std::min(w, availableWidth - margin));
    }
    if (availableHeight > 0) {
        h = std::max(DishTokens::Layout::windowMinHeight, std::min(h, availableHeight - margin));
    }
    return WindowSize{w, h};
}

// Launch size clamped to available screen geometry minus 24 px, floored at D-80 minimums (640 x
// 560) so compact laptops (e.g. 1366 x 768 at 125%) open without clipping.
inline WindowSize clampedLaunchWindowSize(int availableWidth, int availableHeight,
                                          int margin = DishTokens::Space::pageInset) noexcept {
    return clampedRestoredWindowSize(0, 0, availableWidth, availableHeight, margin);
}

// D-94 dedicated Play window content-area constants (16:9) live in
// core/model/WindowBounds.h so source/store/UiPreferenceStore does not depend
// upward on UI/Theme.h.

// D-94 / D-85 Wayland-safe Play window size clamping (size only, never (x, y)):
// - First open (saved <= 0): 1280x720 scaled down to fit within 85% of the
//   active display's work area preserving 16:9, floored at min(480, availW) x
//   min(270, availH).
// - Subsequent open (saved > 0): clamped to [min(480, availW) .. availW] x
//   [min(270, availH) .. availH].
inline WindowSize clampedPlayWindowSize(int savedWidth, int savedHeight, int availableWidth,
                                        int availableHeight) noexcept {
    if (savedWidth <= 0 || savedHeight <= 0) {
        if (availableWidth <= 0 || availableHeight <= 0) {
            return WindowSize{kPlayWindowDefaultWidth, kPlayWindowDefaultHeight};
        }
        const double maxW = static_cast<double>(availableWidth) * kPlayWindowMaxWorkFraction;
        const double maxH = static_cast<double>(availableHeight) * kPlayWindowMaxWorkFraction;
        const double scaleW = maxW / static_cast<double>(kPlayWindowDefaultWidth);
        const double scaleH = maxH / static_cast<double>(kPlayWindowDefaultHeight);
        const double fitScale = std::min({1.0, scaleW, scaleH});
        const int rawW =
            static_cast<int>(std::floor(static_cast<double>(kPlayWindowDefaultWidth) * fitScale));
        const int rawH =
            static_cast<int>(std::floor(static_cast<double>(kPlayWindowDefaultHeight) * fitScale));
        const int minW = std::min(kPlayWindowMinWidth, availableWidth);
        const int minH = std::min(kPlayWindowMinHeight, availableHeight);
        return WindowSize{std::clamp(rawW, minW, availableWidth),
                          std::clamp(rawH, minH, availableHeight)};
    }
    const int minW =
        availableWidth > 0 ? std::min(kPlayWindowMinWidth, availableWidth) : kPlayWindowMinWidth;
    const int minH = availableHeight > 0 ? std::min(kPlayWindowMinHeight, availableHeight)
                                         : kPlayWindowMinHeight;
    int w = std::max(minW, savedWidth);
    int h = std::max(minH, savedHeight);
    if (availableWidth > 0) { w = std::min(w, availableWidth); }
    if (availableHeight > 0) { h = std::min(h, availableHeight); }
    return WindowSize{w, h};
}

inline BoxMetrics computeBoxMetrics(double rawScale) noexcept {
    const double s = std::isfinite(rawScale) && rawScale > 0.0 ? rawScale : 1.0;
    const auto line = [s](int lh) noexcept {
        return 2 * static_cast<int>(std::ceil(static_cast<double>(lh) * s / 2.0 - 1e-9));
    };
    constexpr int kBorder = 1;
    constexpr int kPad = DishTokens::Space::cardInset;
    constexpr int kAppGlyph = 24;
    constexpr int kAppPad = 8;
    constexpr int kLabelW = 80;
    constexpr int kBattW = 64;
    constexpr int kRateW = 82;

    const int lhName = line(DishTokens::Text::heading.lineHeight);
    const int lhBody = line(DishTokens::Text::body.lineHeight);
    const int lhDetail = line(DishTokens::Text::detail.lineHeight);
    const int control = std::max(DishTokens::Size::targetPointer, lhBody + 12);
    const int band = control + 8;
    const int row = lhBody + 4;
    const int head = lhName + 2 + lhDetail;
    const int controller =
        kBorder + kPad + head + 8 + band + 4 + 2 * row + 12 + control + kPad + kBorder;
    const int binding =
        kBorder + kPad + head + 8 + band + 4 + 4 * row + 12 + control + kPad + kBorder;
    const int pc = kBorder + kPad + head + 8 + band + 4 + 2 * row + kPad + kBorder;
    const int appTile = 2 * kAppPad + kAppGlyph + 4 + 2 * lhDetail;
    const int appSidePad = static_cast<int>(std::llround(static_cast<double>(kAppPad) * s));
    const int play = kBorder + kPad + head + 8 + band + 8 + appTile + kPad + kBorder;
    const int width =
        4 * static_cast<int>(std::ceil(
                static_cast<double>(DishTokens::Layout::desktopCardWidth) * s / 4.0 - 1e-9));
    return BoxMetrics{
        s,
        width,
        controller,
        binding,
        pc,
        play,
        appTile,
        appSidePad,
        control,
        band,
        row,
        head,
        lhName,
        lhBody,
        lhDetail,
        scaleTextPx(DishTokens::Text::heading.size, s),
        scaleTextPx(DishTokens::Text::body.size, s),
        scaleTextPx(DishTokens::Text::detail.size, s),
        static_cast<int>(std::llround(static_cast<double>(kLabelW) * s)),
        static_cast<int>(std::llround(static_cast<double>(kBattW) * s)),
        static_cast<int>(std::llround(static_cast<double>(kRateW) * s)),
    };
}

// Monotonic reactive rail auto-collapse formula (D-80 Law 1, amending D-65): collapses the 236 px
// rail to 48 px whenever available content width beside the expanded rail drops below max(2 *
// cardWidth(s) + cardGap, 640), keeping >= 2 full cards continuously at and above 993 px at 1.0x.
inline bool shouldCollapseRail(int windowWidth, double textScale,
                               int pagePad = DishTokens::Space::pageInset,
                               int scrollbar = 16) noexcept {
    const int cardW = computeBoxMetrics(clampTextScale(textScale)).width;
    const int floorW = std::max(2 * cardW + DishTokens::Space::cardGap, 640);
    const int available =
        windowWidth - DishTokens::Size::railExpanded - 1 - 2 * pagePad - scrollbar;
    return available < floorW;
}

inline std::optional<Appearance> parsePortalColorScheme(const QVariant& value) {
    if (!value.isValid()) { return std::nullopt; }
    bool ok = false;
    const uint val = value.toUInt(&ok);
    if (!ok) { return std::nullopt; }
    if (val == 1u) { return Appearance::Dark; }
    if (val == 2u) { return Appearance::Light; }
    return std::nullopt;
}

inline std::optional<bool> parsePortalReducedMotion(const QVariant& value) {
    if (!value.isValid()) { return std::nullopt; }
    bool ok = false;
    const uint val = value.toUInt(&ok);
    if (!ok) { return std::nullopt; }
    if (val == 1u) { return true; }
    if (val == 0u) { return false; }
    return std::nullopt;
}

inline std::optional<bool> parsePortalHighContrast(const QVariant& appearanceContrast,
                                                   const QVariant& gnomeHighContrast) {
    if (appearanceContrast.isValid()) {
        bool ok = false;
        const uint val = appearanceContrast.toUInt(&ok);
        if (ok) { return val == 1u; }
    }
    if (gnomeHighContrast.isValid() && gnomeHighContrast.metaType().id() == QMetaType::Bool) {
        return gnomeHighContrast.toBool();
    }
    return std::nullopt;
}

inline std::optional<QRgb> accentFromUnitRgb(double r, double g, double b) noexcept {
    if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) { return std::nullopt; }
    if (r < 0.0 || r > 1.0 || g < 0.0 || g > 1.0 || b < 0.0 || b > 1.0) { return std::nullopt; }
    const int r8 = static_cast<int>(std::llround(r * 255.0));
    const int g8 = static_cast<int>(std::llround(g * 255.0));
    const int b8 = static_cast<int>(std::llround(b * 255.0));
    return qRgb(r8, g8, b8);
}

inline std::optional<double> parseKdeFontScale(const QString& kdeFontEntry) {
    const QStringList fields = kdeFontEntry.split(QLatin1Char(','));
    if (fields.size() < 2) { return std::nullopt; }
    bool ok = false;
    const double pt = fields.at(1).toDouble(&ok);
    if (!ok || pt <= 0.0) { return std::nullopt; }
    return clampTextScale(pt / 10.0);
}

inline std::optional<double> parsePortalTextScale(const QVariant& gnomeScale,
                                                  const QVariant& kdePortalFont) {
    if (gnomeScale.isValid()) {
        bool ok = false;
        const double factor = gnomeScale.toDouble(&ok);
        if (ok && factor > 0.0) { return clampTextScale(factor); }
    }
    if (kdePortalFont.isValid()) {
        if (const auto kdeScale = parseKdeFontScale(kdePortalFont.toString())) { return kdeScale; }
    }
    return std::nullopt;
}

std::optional<QRgb> parsePortalAccentColor(const QVariant& raw);
std::optional<QRgb> detectKdePaletteAccent();

double wcagContrastRatio(QRgb a, QRgb b) noexcept;

// Lifts the desktop accent toward onSurface until WCAG contrast is >= 3.0 on both surface and
// background (D-26, qtkit.py focus_ring). Falls back to primary when desktopAccent is absent.
QRgb liftFocusRingColor(std::optional<QRgb> desktopAccent, QRgb primary, QRgb surface,
                        QRgb background, QRgb onSurface) noexcept;

const ThemePalette& darkPalette();
const ThemePalette& lightPalette();
const ThemePalette& darkHighContrastPalette();
const ThemePalette& lightHighContrastPalette();
const ThemePalette& paletteFor(Appearance appearance, bool highContrast = false);

struct Theme {
    static QRgb background;
    static QRgb surface;
    static QRgb surfaceDim;
    static QRgb surfaceFloating;
    static QRgb controlFill;
    static QRgb primary;
    static QRgb primaryDark;
    static QRgb primaryStrong;
    static QRgb onPrimary;
    static QRgb primaryFill;
    static QRgb onPrimaryFill;
    static QRgb onSurface;
    static QRgb muted;
    static QRgb outline;
    static QRgb outlineStrong;
    static QRgb outlineSubtle;
    static QRgb success;
    static QRgb successFill;
    static QRgb error;
    static QRgb errorFill;
    static QRgb warning;
    static QRgb warningFill;
    static QRgb pulse;
    static QRgb pulseFill;
    static QRgb glyph;
    static QRgb disabledFg;
    static QRgb disabledFill;
    static QRgb mutedStrong;
    static QRgb scrim;
    static QRgb hoverWash;
    static QRgb pressWash;
    static QRgb dimBackground;
    static QRgb dimText;
    static QRgb dimCard;
    static QRgb pictureGround;
    static QRgb sessionPillFill;
    static QRgb sessionPillText;
    static QRgb micChipLive;
    static QRgb artScrim;
    static QRgb artOnScrim;
    static QRgb telemetryHudScrim;
    static QRgb telemetryHudBorder;
    static QRgb telemetryHudText;
    static QRgb telemetryHudMuted;
    static QRgb playOverlayScrim;
    static QRgb playSummonHandle;
    static QRgb artTopScrim;
    static QRgb padArrangeScrim;
    static QRgb touchCursorReticle;
    static QRgb padOverlayFill;
    static QRgb padOverlayStroke;
    static QRgb padOverlayHalo;
    static QRgb padOverlayActiveFill;
    static QRgb playPillSurface;
    static QRgb playPillText;
    static QRgb playPillMuted;
    static QRgb playPillSuccess;
    static QRgb playPillDisabled;
    static QRgb playPillKeySurface;
    static QRgb playPillBorder;
    static QRgb qrQuietZone;
    static QRgb qrModule;
    static DishTokens::Shadows shadows;
};

void setActivePalette(const ThemePalette& palette);

Appearance activeAppearance();
bool activeHighContrast();
void setActiveAppearance(Appearance appearance);
void setActiveAppearance(Appearance appearance, bool highContrast);
void setActiveHighContrast(bool highContrast);

Appearance detectSystemAppearance();
bool detectSystemHighContrast();
std::optional<QRgb> detectSystemAccentColor();
double detectSystemTextScale();

// Consolidated XDG Settings portal cache: one `ReadAll` snapshot per session,
// negative-cached when `org.freedesktop.portal.Desktop` is not on the bus so
// startup and Alt-Tab never fire blocking per-key `Read` storms.
QVariant cachedPortalSetting(const QString& ns, const QString& key);
bool portalDesktopAvailable();
void updateCachedPortalSetting(const QString& ns, const QString& key, const QVariant& value);
void refreshPortalSettingsAsync(QObject* context, std::function<void()> onDone);
void invalidatePortalSettingsCache();

QString hex(QRgb c);

} // namespace dish::ui
