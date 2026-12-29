// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DishTokens.h. Generated from the Dish design tokens (tokens/src/dish.resolver.json).
// Do not edit by hand.
// One header for the Windows and Linux Qt kit. Colours are 0xAARRGGBB (QRgb).
#pragma once

#include <QRgb>
#include <QtGlobal>

namespace DishTokens {

struct Palette {
    QRgb background;
    QRgb surface;
    QRgb surfaceDim;
    QRgb surfaceFloating;
    QRgb controlFill;
    QRgb onSurface;
    QRgb muted;
    QRgb mutedStrong;
    QRgb disabled;
    QRgb disabledFill;
    QRgb primary;
    QRgb primaryStrong;
    QRgb onPrimary;
    QRgb primaryFill;
    QRgb onPrimaryFill;
    QRgb outline;
    QRgb outlineStrong;
    QRgb outlineSubtle;
    QRgb success;
    QRgb successFill;
    QRgb warning;
    QRgb warningFill;
    QRgb error;
    QRgb errorFill;
    QRgb pulse;
    QRgb pulseFill;
    QRgb brandGlyph;
    QRgb scrim;
    QRgb hoverWash;
    QRgb pressWash;
    QRgb dimBackground;
    QRgb dimText;
    QRgb dimCard;
    QRgb pictureGround;
    QRgb hotlight;
};

inline constexpr Palette kDark{
    /*background*/ 0xFF060818u,
    /*surface*/ 0xFF0C1027u,
    /*surfaceDim*/ 0xFF131A3Au,
    /*surfaceFloating*/ 0xFF131A3Au,
    /*controlFill*/ 0xFF33384Eu,
    /*onSurface*/ 0xFFE6ECFFu,
    /*muted*/ 0xFF93A0C8u,
    /*mutedStrong*/ 0xFFA4AFD3u,
    /*disabled*/ 0xFF6C7799u,
    /*disabledFill*/ 0x1FE6ECFFu,
    /*primary*/ 0xFF4FE3FFu,
    /*primaryStrong*/ 0xFF2C93ADu,
    /*onPrimary*/ 0xFF060818u,
    /*primaryFill*/ 0x244FE3FFu,
    /*onPrimaryFill*/ 0xFF4FE3FFu,
    /*outline*/ 0x2E4FE3FFu,
    /*outlineStrong*/ 0xFF6C7799u,
    /*outlineSubtle*/ 0x1F4FE3FFu,
    /*success*/ 0xFF22C55Eu,
    /*successFill*/ 0x2922C55Eu,
    /*warning*/ 0xFFF59E0Bu,
    /*warningFill*/ 0x29F59E0Bu,
    /*error*/ 0xFFFF6B5Cu,
    /*errorFill*/ 0x29FF6B5Cu,
    /*pulse*/ 0xFFFF6FB5u,
    /*pulseFill*/ 0x1FFF6FB5u,
    /*brandGlyph*/ 0xFF8FCFE3u,
    /*scrim*/ 0xCC060818u,
    /*hoverWash*/ 0x14E6ECFFu,
    /*pressWash*/ 0x1FE6ECFFu,
    /*dimBackground*/ 0xFF000000u,
    /*dimText*/ 0xFF8F8A80u,
    /*dimCard*/ 0xFF0A0E1Cu,
    /*pictureGround*/ 0xFF000000u,
    /*hotlight*/ 0xFF4FE3FFu,
};

inline constexpr Palette kLight{
    /*background*/ 0xFFF2F4F8u,
    /*surface*/ 0xFFFFFFFFu,
    /*surfaceDim*/ 0xFFE7ECF6u,
    /*surfaceFloating*/ 0xFFFFFFFFu,
    /*controlFill*/ 0xFFE7ECF6u,
    /*onSurface*/ 0xFF0C1430u,
    /*muted*/ 0xFF5A6680u,
    /*mutedStrong*/ 0xFF4B566Eu,
    /*disabled*/ 0xFF8A93A6u,
    /*disabledFill*/ 0x1F0C1430u,
    /*primary*/ 0xFF0D748Eu,
    /*primaryStrong*/ 0xFF0A5E73u,
    /*onPrimary*/ 0xFFFFFFFFu,
    /*primaryFill*/ 0x240D748Eu,
    /*onPrimaryFill*/ 0xFF0A5E73u,
    /*outline*/ 0x330D748Eu,
    /*outlineStrong*/ 0xFF7E889Du,
    /*outlineSubtle*/ 0x1F0D748Eu,
    /*success*/ 0xFF197B39u,
    /*successFill*/ 0x29197B39u,
    /*warning*/ 0xFF916019u,
    /*warningFill*/ 0x29916019u,
    /*error*/ 0xFFC0392Bu,
    /*errorFill*/ 0x29C0392Bu,
    /*pulse*/ 0xFFB83B77u,
    /*pulseFill*/ 0x1FB83B77u,
    /*brandGlyph*/ 0xFF2F7E96u,
    /*scrim*/ 0x8F060818u,
    /*hoverWash*/ 0x140C1430u,
    /*pressWash*/ 0x1F0C1430u,
    /*dimBackground*/ 0xFF000000u,
    /*dimText*/ 0xFF8F8A80u,
    /*dimCard*/ 0xFF0A0E1Cu,
    /*pictureGround*/ 0xFF000000u,
    /*hotlight*/ 0xFF0D748Eu,
};

// Linux high-contrast palettes (D-47): steps outlineSubtle, muted and mutedStrong.

inline constexpr Palette kDarkHighContrast{
    /*background*/ 0xFF060818u,
    /*surface*/ 0xFF0C1027u,
    /*surfaceDim*/ 0xFF131A3Au,
    /*surfaceFloating*/ 0xFF131A3Au,
    /*controlFill*/ 0xFF33384Eu,
    /*onSurface*/ 0xFFE6ECFFu,
    /*muted*/ 0xFFE6ECFFu,
    /*mutedStrong*/ 0xFFE6ECFFu,
    /*disabled*/ 0xFF6C7799u,
    /*disabledFill*/ 0x1FE6ECFFu,
    /*primary*/ 0xFF4FE3FFu,
    /*primaryStrong*/ 0xFF2C93ADu,
    /*onPrimary*/ 0xFF060818u,
    /*primaryFill*/ 0x244FE3FFu,
    /*onPrimaryFill*/ 0xFF4FE3FFu,
    /*outline*/ 0x2E4FE3FFu,
    /*outlineStrong*/ 0xFF6C7799u,
    /*outlineSubtle*/ 0xFF6C7799u,
    /*success*/ 0xFF22C55Eu,
    /*successFill*/ 0x2922C55Eu,
    /*warning*/ 0xFFF59E0Bu,
    /*warningFill*/ 0x29F59E0Bu,
    /*error*/ 0xFFFF6B5Cu,
    /*errorFill*/ 0x29FF6B5Cu,
    /*pulse*/ 0xFFFF6FB5u,
    /*pulseFill*/ 0x1FFF6FB5u,
    /*brandGlyph*/ 0xFF8FCFE3u,
    /*scrim*/ 0xCC060818u,
    /*hoverWash*/ 0x14E6ECFFu,
    /*pressWash*/ 0x1FE6ECFFu,
    /*dimBackground*/ 0xFF000000u,
    /*dimText*/ 0xFF8F8A80u,
    /*dimCard*/ 0xFF0A0E1Cu,
    /*pictureGround*/ 0xFF000000u,
    /*hotlight*/ 0xFF4FE3FFu,
};

inline constexpr Palette kLightHighContrast{
    /*background*/ 0xFFF2F4F8u,
    /*surface*/ 0xFFFFFFFFu,
    /*surfaceDim*/ 0xFFE7ECF6u,
    /*surfaceFloating*/ 0xFFFFFFFFu,
    /*controlFill*/ 0xFFE7ECF6u,
    /*onSurface*/ 0xFF0C1430u,
    /*muted*/ 0xFF0C1430u,
    /*mutedStrong*/ 0xFF0C1430u,
    /*disabled*/ 0xFF8A93A6u,
    /*disabledFill*/ 0x1F0C1430u,
    /*primary*/ 0xFF0D748Eu,
    /*primaryStrong*/ 0xFF0A5E73u,
    /*onPrimary*/ 0xFFFFFFFFu,
    /*primaryFill*/ 0x240D748Eu,
    /*onPrimaryFill*/ 0xFF0A5E73u,
    /*outline*/ 0x330D748Eu,
    /*outlineStrong*/ 0xFF7E889Du,
    /*outlineSubtle*/ 0xFF7E889Du,
    /*success*/ 0xFF197B39u,
    /*successFill*/ 0x29197B39u,
    /*warning*/ 0xFF916019u,
    /*warningFill*/ 0x29916019u,
    /*error*/ 0xFFC0392Bu,
    /*errorFill*/ 0x29C0392Bu,
    /*pulse*/ 0xFFB83B77u,
    /*pulseFill*/ 0x1FB83B77u,
    /*brandGlyph*/ 0xFF2F7E96u,
    /*scrim*/ 0x8F060818u,
    /*hoverWash*/ 0x140C1430u,
    /*pressWash*/ 0x1F0C1430u,
    /*dimBackground*/ 0xFF000000u,
    /*dimText*/ 0xFF8F8A80u,
    /*dimCard*/ 0xFF0A0E1Cu,
    /*pictureGround*/ 0xFF000000u,
    /*hotlight*/ 0xFF0D748Eu,
};

// Windows contrast-theme role map (D-46): maps active GetSysColor values into a Palette.
// The 8th parameter maps COLOR_HOTLIGHT; the 7-arg overload defaults hotlight to highlight.
constexpr Palette paletteFromWindowsSystemColors(QRgb window, QRgb windowText, QRgb buttonFace,
                                                 QRgb buttonText, QRgb highlight,
                                                 QRgb highlightText, QRgb grayText,
                                                 QRgb hotlight) noexcept {
    return Palette{
        /*background*/ window,
        /*surface*/ window,
        /*surfaceDim*/ buttonFace,
        /*surfaceFloating*/ window,
        /*controlFill*/ buttonFace,
        /*onSurface*/ windowText,
        /*muted*/ windowText,
        /*mutedStrong*/ windowText,
        /*disabled*/ grayText,
        /*disabledFill*/ buttonFace,
        /*primary*/ windowText,
        /*primaryStrong*/ windowText,
        /*onPrimary*/ window,
        /*primaryFill*/ highlight,
        /*onPrimaryFill*/ highlightText,
        /*outline*/ windowText,
        /*outlineStrong*/ buttonText,
        /*outlineSubtle*/ windowText,
        /*success*/ windowText,
        /*successFill*/ window,
        /*warning*/ windowText,
        /*warningFill*/ window,
        /*error*/ windowText,
        /*errorFill*/ window,
        /*pulse*/ windowText,
        /*pulseFill*/ window,
        /*brandGlyph*/ windowText,
        /*scrim*/ window,
        /*hoverWash*/ highlight,
        /*pressWash*/ highlight,
        /*dimBackground*/ window,
        /*dimText*/ windowText,
        /*dimCard*/ window,
        /*pictureGround*/ 0xff000000u,
        /*hotlight*/ hotlight,
    };
}

constexpr Palette paletteFromWindowsSystemColors(QRgb window, QRgb windowText, QRgb buttonFace,
                                                 QRgb buttonText, QRgb highlight,
                                                 QRgb highlightText, QRgb grayText) noexcept {
    return paletteFromWindowsSystemColors(window, windowText, buttonFace, buttonText, highlight,
                                          highlightText, grayText, highlight);
}

struct ComponentPalette {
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
};

inline constexpr ComponentPalette kDarkComponents{
    /*sessionPillFill*/ 0x2922C55Eu,
    /*sessionPillText*/ 0xFFE6ECFFu,
    /*micChipLive*/ 0xFFFF6B5Cu,
    /*artScrim*/ 0xCC060818u,
    /*artOnScrim*/ 0xFFE6ECFFu,
    /*telemetryHudScrim*/ 0xEB060818u,
    /*telemetryHudBorder*/ 0xFF6C7799u,
    /*telemetryHudText*/ 0xFFE6ECFFu,
    /*telemetryHudMuted*/ 0xFF93A0C8u,
    /*playOverlayScrim*/ 0xAD000000u,
    /*playSummonHandle*/ 0x47FFFFFFu,
    /*artTopScrim*/ 0xA6060818u,
    /*padArrangeScrim*/ 0x2E000000u,
    /*touchCursorReticle*/ 0xFF4FE3FFu,
    /*padOverlayFill*/ 0x52060818u,
    /*padOverlayStroke*/ 0xC7E6ECFFu,
    /*padOverlayHalo*/ 0x80000000u,
    /*padOverlayActiveFill*/ 0x664FE3FFu,
    /*playPillSurface*/ 0xEB0C1027u,
    /*playPillText*/ 0xFFE6ECFFu,
    /*playPillMuted*/ 0xFF93A0C8u,
    /*playPillSuccess*/ 0xFF4ADE80u,
    /*playPillDisabled*/ 0xFF6C7799u,
    /*playPillKeySurface*/ 0xFF242B3Du,
    /*playPillBorder*/ 0xFF6C7799u,
    /*qrQuietZone*/ 0xFFFFFFFFu,
    /*qrModule*/ 0xFF000000u,
};

inline constexpr ComponentPalette kLightComponents{
    /*sessionPillFill*/ 0x29197B39u,
    /*sessionPillText*/ 0xFF0C1430u,
    /*micChipLive*/ 0xFF9C271Bu,
    /*artScrim*/ 0xCC060818u,
    /*artOnScrim*/ 0xFFE6ECFFu,
    /*telemetryHudScrim*/ 0xEB060818u,
    /*telemetryHudBorder*/ 0xFF6C7799u,
    /*telemetryHudText*/ 0xFFE6ECFFu,
    /*telemetryHudMuted*/ 0xFF93A0C8u,
    /*playOverlayScrim*/ 0xAD000000u,
    /*playSummonHandle*/ 0x47FFFFFFu,
    /*artTopScrim*/ 0xA6060818u,
    /*padArrangeScrim*/ 0x2E000000u,
    /*touchCursorReticle*/ 0xFF4FE3FFu,
    /*padOverlayFill*/ 0x52060818u,
    /*padOverlayStroke*/ 0xC7E6ECFFu,
    /*padOverlayHalo*/ 0x80000000u,
    /*padOverlayActiveFill*/ 0x664FE3FFu,
    /*playPillSurface*/ 0xEB0C1027u,
    /*playPillText*/ 0xFFE6ECFFu,
    /*playPillMuted*/ 0xFF93A0C8u,
    /*playPillSuccess*/ 0xFF4ADE80u,
    /*playPillDisabled*/ 0xFF6C7799u,
    /*playPillKeySurface*/ 0xFF242B3Du,
    /*playPillBorder*/ 0xFF6C7799u,
    /*qrQuietZone*/ 0xFFFFFFFFu,
    /*qrModule*/ 0xFF000000u,
};

// Linux high-contrast dark component palette (D-47, D-110): steps playSummonHandle and playPill roles.

inline constexpr ComponentPalette kDarkHighContrastComponents{
    /*sessionPillFill*/ 0x2922C55Eu,
    /*sessionPillText*/ 0xFFE6ECFFu,
    /*micChipLive*/ 0xFFFF6B5Cu,
    /*artScrim*/ 0xCC060818u,
    /*artOnScrim*/ 0xFFE6ECFFu,
    /*telemetryHudScrim*/ 0xEB060818u,
    /*telemetryHudBorder*/ 0xFF6C7799u,
    /*telemetryHudText*/ 0xFFE6ECFFu,
    /*telemetryHudMuted*/ 0xFF93A0C8u,
    /*playOverlayScrim*/ 0xAD000000u,
    /*playSummonHandle*/ 0x99FFFFFFu,
    /*artTopScrim*/ 0xA6060818u,
    /*padArrangeScrim*/ 0x2E000000u,
    /*touchCursorReticle*/ 0xFF4FE3FFu,
    /*padOverlayFill*/ 0x52060818u,
    /*padOverlayStroke*/ 0xC7E6ECFFu,
    /*padOverlayHalo*/ 0x80000000u,
    /*padOverlayActiveFill*/ 0x664FE3FFu,
    /*playPillSurface*/ 0xFA0C1027u,
    /*playPillText*/ 0xFFE6ECFFu,
    /*playPillMuted*/ 0xFFE6ECFFu,
    /*playPillSuccess*/ 0xFF4ADE80u,
    /*playPillDisabled*/ 0xFF93A0C8u,
    /*playPillKeySurface*/ 0xFF242B3Du,
    /*playPillBorder*/ 0xFFE6ECFFu,
    /*qrQuietZone*/ 0xFFFFFFFFu,
    /*qrModule*/ 0xFF000000u,
};

// Windows contrast-theme component palette helper (D-46, D-105, D-110): returns opaque system colours for HUD and overlays.
// QR quiet-zone and module remain black-on-white for camera scannability.
constexpr ComponentPalette componentPaletteForWindowsContrast(QRgb window, QRgb windowText,
                                                              QRgb highlight, QRgb grayText,
                                                              QRgb buttonFace) noexcept {
    return ComponentPalette{
        /*sessionPillFill*/ window,
        /*sessionPillText*/ windowText,
        /*micChipLive*/ windowText,
        /*artScrim*/ window,
        /*artOnScrim*/ windowText,
        /*telemetryHudScrim*/ window,
        /*telemetryHudBorder*/ windowText,
        /*telemetryHudText*/ windowText,
        /*telemetryHudMuted*/ windowText,
        /*playOverlayScrim*/ window,
        /*playSummonHandle*/ windowText,
        /*artTopScrim*/ window,
        /*padArrangeScrim*/ window,
        /*touchCursorReticle*/ highlight,
        /*padOverlayFill*/ window,
        /*padOverlayStroke*/ windowText,
        /*padOverlayHalo*/ window,
        /*padOverlayActiveFill*/ highlight,
        /*playPillSurface*/ window,
        /*playPillText*/ windowText,
        /*playPillMuted*/ windowText,
        /*playPillSuccess*/ highlight,
        /*playPillDisabled*/ grayText,
        /*playPillKeySurface*/ buttonFace,
        /*playPillBorder*/ windowText,
        /*qrQuietZone*/ 0xFFFFFFFFu,
        /*qrModule*/ 0xFF000000u,
    };
}

constexpr ComponentPalette componentPaletteForWindowsContrast(QRgb window, QRgb windowText,
                                                              QRgb highlight) noexcept {
    return componentPaletteForWindowsContrast(window, windowText, highlight, windowText, window);
}

struct FallbackStop {
    QRgb start;
    QRgb end;
};

// 8 deterministic dark-cinema fallback art stops indexed by unsigned 64-bit FNV-1a(asciiLower(appId)) & 7 (D-104, D-108).
inline constexpr FallbackStop kFallbackPalette[8]{
    {0xFF141B3Au, 0xFF0A0E22u},
    {0xFF0F2933u, 0xFF08161Eu},
    {0xFF261738u, 0xFF120B1Fu},
    {0xFF162442u, 0xFF0B1224u},
    {0xFF301E16u, 0xFF170E0Bu},
    {0xFF122B22u, 0xFF091712u},
    {0xFF331622u, 0xFF180A11u},
    {0xFF1E2538u, 0xFF0F131Fu},
};

struct Shadow {
    QRgb color;
    int x;
    int y;
    int blur;
    int spread;
};

struct Shadows {
    Shadow floating;
    Shadow overlay;
};

inline constexpr Shadows kDarkShadows{
    /*floating*/ {0x52000000u, 0, 6, 16, 0},
    /*overlay*/ {0x73000000u, 0, 12, 32, 0},
};

inline constexpr Shadows kLightShadows{
    /*floating*/ {0x290C1430u, 0, 6, 16, 0},
    /*overlay*/ {0x330C1430u, 0, 12, 32, 0},
};

namespace Space {
inline constexpr int s0 = 0;
inline constexpr int s1 = 2;
inline constexpr int s2 = 4;
inline constexpr int s3 = 6;
inline constexpr int s4 = 8;
inline constexpr int s5 = 10;
inline constexpr int s6 = 12;
inline constexpr int s8 = 16;
inline constexpr int s10 = 20;
inline constexpr int s12 = 24;
inline constexpr int s16 = 32;
inline constexpr int s20 = 40;
inline constexpr int s24 = 48;
inline constexpr int pageInset = 24;
inline constexpr int cardInset = 16;
inline constexpr int cardInsetDense = 8;
inline constexpr int cardGap = 12;
inline constexpr int sectionGap = 24;
inline constexpr int rowGap = 4;
inline constexpr int clusterGap = 8;
} // namespace Space

struct TypeStyle {
    int size;
    int lineHeight;
    int weight;
    bool mono;
    double tracking;
};

namespace Text {
inline constexpr TypeStyle display{28, 36, 600, false, 0.0};
inline constexpr TypeStyle title{20, 28, 600, false, 0.0};
inline constexpr TypeStyle heading{16, 22, 600, false, 0.0};
inline constexpr TypeStyle body{14, 20, 400, false, 0.0};
inline constexpr TypeStyle detail{12, 16, 400, false, 0.0};
inline constexpr TypeStyle caption{12, 16, 400, false, 0.0};
inline constexpr TypeStyle eyebrow{12, 16, 600, true, 1.5};
inline constexpr TypeStyle mono{12, 16, 400, true, 0.0};
inline constexpr TypeStyle monoDetail{12, 16, 400, true, 0.0};
inline constexpr TypeStyle numeric{22, 28, 600, true, 0.0};
inline constexpr qreal eyebrowTracking = 1.5;
} // namespace Text

namespace Radius {
inline constexpr int chip = 6;
inline constexpr int controlWindows = 4;
inline constexpr int controlLinux = 6;
#ifdef Q_OS_WIN
inline constexpr int control = controlWindows;
#else
inline constexpr int control = controlLinux;
#endif
inline constexpr int card = 8;
inline constexpr int tile = 10;
inline constexpr int dialog = 10;
inline constexpr int floating = 24;
inline constexpr int pill = 999;
inline constexpr int bar = 2;
} // namespace Radius

struct CubicBezier {
    qreal x1;
    qreal y1;
    qreal x2;
    qreal y2;
};

namespace Easing {
inline constexpr CubicBezier standard{0.2, 0.0, 0.0, 1.0};
inline constexpr CubicBezier decelerate{0.0, 0.0, 0.0, 1.0};
inline constexpr CubicBezier accelerate{0.3, 0.0, 1.0, 1.0};
inline constexpr CubicBezier linear{0.0, 0.0, 1.0, 1.0};
} // namespace Easing

namespace Motion {
inline constexpr int instant = 80;
inline constexpr int fast = 120;
inline constexpr int normal = 250;
inline constexpr int pulse = 750;
inline constexpr int busy = 1200;
inline constexpr int toast = 4000;
inline constexpr qreal hoverOpacity = 0.08;
inline constexpr qreal pressedOpacity = 0.12;
inline constexpr qreal draggedOpacity = 0.16;
inline constexpr qreal disabledOpacity = 0.38;
inline constexpr qreal touchOverlayDefaultOpacity = 0.4;
inline constexpr qreal touchOverlayActiveOpacity = 0.75;
inline constexpr qreal touchPillIdleOpacity = 0.24;
inline constexpr qreal pressScale = 0.97;
inline constexpr qreal tvFocusScale = 1.07;
inline constexpr qreal handheldFocusScale = 1.04;
} // namespace Motion

namespace Size {
inline constexpr int targetPointer = 32;
inline constexpr int tvFocusRing = 3;
inline constexpr int handheldNavBar = 48;
inline constexpr int handheldPromptBar = 36;
inline constexpr int rowPointer = 44;
inline constexpr int statusDot = 8;
inline constexpr int glyphSm = 16;
inline constexpr int glyphMd = 20;
inline constexpr int glyphLg = 28;
inline constexpr int glyphXl = 40;
inline constexpr int railCompact = 48;
inline constexpr int railExpanded = 236;
} // namespace Size

namespace Layout {
inline constexpr int windowMedium = 600;
inline constexpr int windowExpanded = 840;
inline constexpr int windowLarge = 1200;
inline constexpr int windowXlarge = 1600;
inline constexpr int windowHeightCompact = 480;
inline constexpr int windowHeightMedium = 900;
inline constexpr int cardMinWidth = 328;
inline constexpr int contentMaxReading = 680;
inline constexpr int contentMaxGrid = 1440;
inline constexpr int sheetMaxWidth = 560;
inline constexpr int windowMinWidth = 640;
inline constexpr int windowMinHeight = 560;
inline constexpr int windowDefaultWidth = 1040;
inline constexpr int windowDefaultHeight = 660;
inline constexpr int desktopCardWidth = 340; // D-40
inline constexpr int setupColumn = 600;
inline constexpr int floatingBarMaxWidth = 520;
inline constexpr int tvSafeXApple = 90;
inline constexpr int tvSafeYApple = 60;
inline constexpr int tvSafeXAndroid = 48;
inline constexpr int tvSafeYAndroid = 27;
inline constexpr int tvDrawerWidth = 380;
inline constexpr int handheldDrawerWidth = 340;
inline constexpr int desktopInspectorWidth = 340;
inline constexpr int posterCardMinWidth = 156;
inline constexpr int tvHaloGutterAndroid = 16;
inline constexpr int tvHaloGutterApple = 24;
inline constexpr int tvPosterCardWidthAndroid = 140;
inline constexpr int tvLauncherCardWidthAndroid = 224;
inline constexpr int tvHeroCardMinWidth = 280;
inline constexpr int touchEdgeSafeInset = 24;
inline constexpr int touchExclusionMaxHeight = 200;
} // namespace Layout

} // namespace DishTokens
