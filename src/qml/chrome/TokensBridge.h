// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Non-color design tokens sourced from DishTokens.h as a `Tokens` singleton beside `Theme`.

#pragma once

#include "UI/DishTokens.h"
#include "UI/Theme.h"
#include "source/system/DesktopPortalSettings.h"

#include <QColor>
#include <QEvent>
#include <QFont>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include <optional>

namespace dish::chrome {

inline std::optional<bool> kdeAnimationsEnabledFor(const QVariant& durationFactor) {
    if (!durationFactor.isValid()) { return std::nullopt; }
    bool numeric = false;
    const double factor = durationFactor.toDouble(&numeric);
    if (!numeric) { return std::nullopt; }
    return factor > 0.0;
}

template <typename PortalProbe, typename KdeProbe>
bool reducedMotionFrom(PortalProbe&& portal, KdeProbe&& kde) {
    if (const std::optional<bool> animations = portal()) { return !*animations; }
    if (const std::optional<bool> animations = kde()) { return !*animations; }
    return false;
}

// Complete 4-step cross-DE & Flatpak-safe reduced-motion ladder:
//   1. org.freedesktop.appearance reduced-motion (1u = reduced, 0u = normal)
//   2. org.gnome.desktop.interface enable-animations (bool)
//   3. portal org.kde.kdeglobals.KDE AnimationDurationFactor
//   4. disk kdeglobals KDE/AnimationDurationFactor fallback
template <typename AppearanceProbe, typename GnomeProbe, typename KdePortalProbe,
          typename KdeDiskProbe>
bool reducedMotionFromLadder(AppearanceProbe&& appearanceReduced, GnomeProbe&& gnomeAnimations,
                             KdePortalProbe&& kdePortalAnimations,
                             KdeDiskProbe&& kdeDiskAnimations) {
    if (const std::optional<bool> reduced = appearanceReduced()) { return *reduced; }
    if (const std::optional<bool> animations = gnomeAnimations()) { return !*animations; }
    if (const std::optional<bool> animations = kdePortalAnimations()) { return !*animations; }
    if (const std::optional<bool> animations = kdeDiskAnimations()) { return !*animations; }
    return false;
}

class MotionPreference {
  public:
    MotionPreference() = default;
    explicit MotionPreference(bool reducedNow) : reduced_(reducedNow) {}

    bool reduced() const { return reduced_; }

    bool update(bool reducedNow) {
        if (reducedNow == reduced_) { return false; }
        reduced_ = reducedNow;
        return true;
    }

  private:
    bool reduced_ = false;
};

class TokensBridge : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Tokens)
    QML_SINGLETON

    // Type scale (px) — live scaled across 100%..225% with hard 12 px floor (D-75, D-80)
    Q_PROPERTY(int textDisplay READ textDisplay NOTIFY scaleChanged)
    Q_PROPERTY(int textHero READ textHero NOTIFY scaleChanged)
    Q_PROPERTY(int textStatus READ textStatus NOTIFY scaleChanged)
    Q_PROPERTY(int textTitle READ textTitle NOTIFY scaleChanged)
    Q_PROPERTY(int textHeading READ textHeading NOTIFY scaleChanged)
    Q_PROPERTY(int textBase READ textBase NOTIFY scaleChanged)
    Q_PROPERTY(int textDetail READ textDetail NOTIFY scaleChanged)
    Q_PROPERTY(int textSummary READ textSummary NOTIFY scaleChanged)
    Q_PROPERTY(int textCaption READ textCaption NOTIFY scaleChanged)
    Q_PROPERTY(int textEyebrow READ textEyebrow NOTIFY scaleChanged)
    Q_PROPERTY(int textMono READ textMono NOTIFY scaleChanged)
    Q_PROPERTY(int textMonoDetail READ textMonoDetail NOTIFY scaleChanged)
    Q_PROPERTY(int textNumeric READ textNumeric NOTIFY scaleChanged)
    Q_PROPERTY(qreal sectionLetterSpacing READ sectionLetterSpacing CONSTANT)
    Q_PROPERTY(QString monoFamily READ monoFamily NOTIFY fontFamilyChanged)
    Q_PROPERTY(QString sansFamily READ sansFamily NOTIFY fontFamilyChanged)
    Q_PROPERTY(QFont monoTabularFont READ monoTabularFont NOTIFY monoTabularFontChanged)

    // Spacing scale (px)
    Q_PROPERTY(int s0 READ s0 CONSTANT)
    Q_PROPERTY(int s1 READ s1 CONSTANT)
    Q_PROPERTY(int s2 READ s2 CONSTANT)
    Q_PROPERTY(int s3 READ s3 CONSTANT)
    Q_PROPERTY(int s4 READ s4 CONSTANT)
    Q_PROPERTY(int s5 READ s5 CONSTANT)
    Q_PROPERTY(int s6 READ s6 CONSTANT)
    Q_PROPERTY(int s7 READ s7 CONSTANT)
    Q_PROPERTY(int s8 READ s8 CONSTANT)
    Q_PROPERTY(int s9 READ s9 CONSTANT)
    Q_PROPERTY(int s10 READ s10 CONSTANT)
    Q_PROPERTY(int s11 READ s11 CONSTANT)
    Q_PROPERTY(int pagePadding READ pagePadding CONSTANT)
    Q_PROPERTY(int cardInset READ cardInset CONSTANT)
    Q_PROPERTY(int cardInsetDense READ cardInsetDense CONSTANT)
    Q_PROPERTY(int cardGap READ cardGap CONSTANT)
    Q_PROPERTY(int sectionGap READ sectionGap CONSTANT)
    Q_PROPERTY(int rowGap READ rowGap CONSTANT)
    Q_PROPERTY(int clusterGap READ clusterGap CONSTANT)
    Q_PROPERTY(int menuMinWidth READ menuMinWidth CONSTANT)

    // Radii (px)
    Q_PROPERTY(int radiusChip READ radiusChip CONSTANT)
    Q_PROPERTY(int radiusButton READ radiusButton CONSTANT)
    Q_PROPERTY(int radiusCard READ radiusCard CONSTANT)
    Q_PROPERTY(int radiusTile READ radiusTile CONSTANT)
    Q_PROPERTY(int radiusBar READ radiusBar CONSTANT)
    Q_PROPERTY(int radiusDialog READ radiusDialog CONSTANT)
    Q_PROPERTY(int radiusFloating READ radiusFloating CONSTANT)
    Q_PROPERTY(int radiusPill READ radiusPill CONSTANT)

    // Glyph sizes (px)
    Q_PROPERTY(int glyphSm READ glyphSm CONSTANT)
    Q_PROPERTY(int glyphMd READ glyphMd CONSTANT)
    Q_PROPERTY(int glyphLg READ glyphLg CONSTANT)
    Q_PROPERTY(int glyphXl READ glyphXl CONSTANT)
    Q_PROPERTY(int glyphHero READ glyphHero CONSTANT)

    // Motion durations (ms) & state opacities
    Q_PROPERTY(int durInstant READ durInstant CONSTANT)
    Q_PROPERTY(int durFast READ durFast CONSTANT)
    Q_PROPERTY(int durNormal READ durNormal CONSTANT)
    Q_PROPERTY(int durPulse READ durPulse CONSTANT)
    Q_PROPERTY(int durBusy READ durBusy CONSTANT)
    Q_PROPERTY(int durToast READ durToast CONSTANT)
    Q_PROPERTY(qreal hoverOpacity READ hoverOpacity CONSTANT)
    Q_PROPERTY(qreal pressedOpacity READ pressedOpacity CONSTANT)
    Q_PROPERTY(qreal draggedOpacity READ draggedOpacity CONSTANT)
    Q_PROPERTY(qreal disabledOpacity READ disabledOpacity CONSTANT)
    Q_PROPERTY(qreal pressScale READ pressScale CONSTANT)
    Q_PROPERTY(qreal tvFocusScale READ tvFocusScale CONSTANT)
    Q_PROPERTY(qreal handheldFocusScale READ handheldFocusScale CONSTANT)

    // Shell & Layout metrics
    Q_PROPERTY(int railCompact READ railCompact CONSTANT)
    Q_PROPERTY(int railExpanded READ railExpanded CONSTANT)
    Q_PROPERTY(int tvFocusRing READ tvFocusRing CONSTANT)
    Q_PROPERTY(int handheldNavBar READ handheldNavBar CONSTANT)
    Q_PROPERTY(int handheldPromptBar READ handheldPromptBar CONSTANT)
    Q_PROPERTY(int navItemHeight READ navItemHeight CONSTANT)
    Q_PROPERTY(int hitRow READ hitRow CONSTANT)
    Q_PROPERTY(int minTouch READ minTouch CONSTANT)
    Q_PROPERTY(int dotSize READ dotSize CONSTANT)
    Q_PROPERTY(int windowMedium READ windowMedium CONSTANT)
    Q_PROPERTY(int windowExpanded READ windowExpanded CONSTANT)
    Q_PROPERTY(int windowLarge READ windowLarge CONSTANT)
    Q_PROPERTY(int windowXlarge READ windowXlarge CONSTANT)
    Q_PROPERTY(int windowHeightCompact READ windowHeightCompact CONSTANT)
    Q_PROPERTY(int windowHeightMedium READ windowHeightMedium CONSTANT)
    Q_PROPERTY(int cardMinWidth READ cardMinWidth CONSTANT)
    Q_PROPERTY(int contentMaxReading READ contentMaxReading CONSTANT)
    Q_PROPERTY(int contentMaxGrid READ contentMaxGrid CONSTANT)
    Q_PROPERTY(int sheetMaxWidth READ sheetMaxWidth CONSTANT)
    Q_PROPERTY(int minWindowWidth READ minWindowWidth CONSTANT)
    Q_PROPERTY(int minWindowHeight READ minWindowHeight CONSTANT)
    Q_PROPERTY(int windowDefaultWidth READ windowDefaultWidth CONSTANT)
    Q_PROPERTY(int windowDefaultHeight READ windowDefaultHeight CONSTANT)
    Q_PROPERTY(int playWindowDefaultWidth READ playWindowDefaultWidth CONSTANT)
    Q_PROPERTY(int playWindowDefaultHeight READ playWindowDefaultHeight CONSTANT)
    Q_PROPERTY(int playWindowMinWidth READ playWindowMinWidth CONSTANT)
    Q_PROPERTY(int playWindowMinHeight READ playWindowMinHeight CONSTANT)
    Q_PROPERTY(int desktopCardWidth READ desktopCardWidth CONSTANT)
    Q_PROPERTY(int setupColumn READ setupColumn CONSTANT)
    Q_PROPERTY(int floatingBarMaxWidth READ floatingBarMaxWidth CONSTANT)
    Q_PROPERTY(int tvDrawerWidth READ tvDrawerWidth CONSTANT)
    Q_PROPERTY(int handheldDrawerWidth READ handheldDrawerWidth CONSTANT)
    Q_PROPERTY(int desktopInspectorWidth READ desktopInspectorWidth CONSTANT)
    Q_PROPERTY(int posterCardMinWidth READ posterCardMinWidth CONSTANT)
    Q_PROPERTY(QColor artScrim READ artScrim NOTIFY artTokensChanged)
    Q_PROPERTY(QColor artOnScrim READ artOnScrim NOTIFY artTokensChanged)
    Q_PROPERTY(int narrowBreakpoint READ narrowBreakpoint CONSTANT)
    Q_PROPERTY(int stackBreakpoint READ stackBreakpoint CONSTANT)
    Q_PROPERTY(int wideBreakpoint READ wideBreakpoint CONSTANT)

    // Dynamic text-scale & box(s) metrics
    Q_PROPERTY(qreal textScale READ textScale NOTIFY scaleChanged)
    Q_PROPERTY(int cardWidth READ cardWidth NOTIFY scaleChanged)
    Q_PROPERTY(int controllerCardHeight READ controllerCardHeight NOTIFY scaleChanged)
    Q_PROPERTY(int bindingCardHeight READ bindingCardHeight NOTIFY scaleChanged)
    Q_PROPERTY(int pcCardHeight READ pcCardHeight NOTIFY scaleChanged)
    Q_PROPERTY(int playCardHeight READ playCardHeight NOTIFY scaleChanged)
    Q_PROPERTY(int appTileHeight READ appTileHeight NOTIFY scaleChanged)
    Q_PROPERTY(int appTileSidePad READ appTileSidePad NOTIFY scaleChanged)
    Q_PROPERTY(int cardControlHeight READ cardControlHeight NOTIFY scaleChanged)
    Q_PROPERTY(int cardBandHeight READ cardBandHeight NOTIFY scaleChanged)
    Q_PROPERTY(int cardRowHeight READ cardRowHeight NOTIFY scaleChanged)
    Q_PROPERTY(int cardHeaderHeight READ cardHeaderHeight NOTIFY scaleChanged)
    Q_PROPERTY(int cardLineHeightName READ cardLineHeightName NOTIFY scaleChanged)
    Q_PROPERTY(int cardLineHeightBody READ cardLineHeightBody NOTIFY scaleChanged)
    Q_PROPERTY(int cardLineHeightDetail READ cardLineHeightDetail NOTIFY scaleChanged)
    Q_PROPERTY(int cardFontName READ cardFontName NOTIFY scaleChanged)
    Q_PROPERTY(int cardFontBody READ cardFontBody NOTIFY scaleChanged)
    Q_PROPERTY(int cardFontDetail READ cardFontDetail NOTIFY scaleChanged)
    Q_PROPERTY(int cardLabelWidth READ cardLabelWidth NOTIFY scaleChanged)
    Q_PROPERTY(int cardBatteryWidth READ cardBatteryWidth NOTIFY scaleChanged)
    Q_PROPERTY(int cardRateWidth READ cardRateWidth NOTIFY scaleChanged)

    Q_PROPERTY(bool reducedMotion READ reducedMotion NOTIFY reducedMotionChanged)
    Q_PROPERTY(bool screenReaderActive READ screenReaderActive NOTIFY screenReaderActiveChanged)
    Q_PROPERTY(
        bool windowVisible READ windowVisible WRITE setWindowVisible NOTIFY windowVisibleChanged)
    Q_PROPERTY(bool portalSubscribed READ portalSubscribed CONSTANT)

  public:
    explicit TokensBridge(QObject* parent = nullptr);
    ~TokensBridge() override;

    int scaled(int basePx) const noexcept { return ui::scaleTextPx(basePx, box_.scale); }

    int textDisplay() const { return scaled(DishTokens::Text::display.size); }
    int textHero() const { return scaled(DishTokens::Text::numeric.size); }
    int textStatus() const { return scaled(DishTokens::Text::heading.size); }
    int textTitle() const { return scaled(DishTokens::Text::title.size); }
    int textHeading() const { return scaled(DishTokens::Text::heading.size); }
    int textBase() const { return scaled(DishTokens::Text::body.size); }
    int textDetail() const { return scaled(DishTokens::Text::detail.size); }
    int textSummary() const { return scaled(DishTokens::Text::detail.size); }
    int textCaption() const { return scaled(DishTokens::Text::caption.size); }
    int textEyebrow() const { return scaled(DishTokens::Text::eyebrow.size); }
    int textMono() const { return scaled(DishTokens::Text::mono.size); }
    int textMonoDetail() const { return scaled(DishTokens::Text::monoDetail.size); }
    int textNumeric() const { return scaled(DishTokens::Text::numeric.size); }
    qreal sectionLetterSpacing() const { return DishTokens::Text::eyebrowTracking; }
    QString monoFamily() const { return monoFamily_; }
    QString sansFamily() const { return sansFamily_; }
    QFont monoTabularFont() const;

    int s0() const { return DishTokens::Space::s0; }
    int s1() const { return DishTokens::Space::s1; }
    int s2() const { return DishTokens::Space::s2; }
    int s3() const { return DishTokens::Space::s3; }
    int s4() const { return DishTokens::Space::s4; }
    int s5() const { return DishTokens::Space::s5; }
    int s6() const { return DishTokens::Space::s6; }
    int s7() const { return 14; }
    int s8() const { return DishTokens::Space::s8; }
    int s9() const { return DishTokens::Space::s10; }
    int s10() const { return DishTokens::Space::s12; }
    int s11() const { return DishTokens::Space::s16; }
    int pagePadding() const { return DishTokens::Space::pageInset; }
    int cardInset() const { return DishTokens::Space::cardInset; }
    int cardInsetDense() const { return DishTokens::Space::cardInsetDense; }
    int cardGap() const { return DishTokens::Space::cardGap; }
    int sectionGap() const { return DishTokens::Space::sectionGap; }
    int rowGap() const { return DishTokens::Space::rowGap; }
    int clusterGap() const { return DishTokens::Space::clusterGap; }
    int menuMinWidth() const { return 180; }

    int radiusChip() const { return DishTokens::Radius::chip; }
    int radiusButton() const { return DishTokens::Radius::control; }
    int radiusCard() const { return DishTokens::Radius::card; }
    int radiusTile() const { return DishTokens::Radius::tile; }
    int radiusBar() const { return DishTokens::Radius::bar; }
    int radiusDialog() const { return DishTokens::Radius::dialog; }
    int radiusFloating() const { return DishTokens::Radius::floating; }
    int radiusPill() const { return DishTokens::Radius::pill; }

    int glyphSm() const { return DishTokens::Size::glyphSm; }
    int glyphMd() const { return DishTokens::Size::glyphMd; }
    int glyphLg() const { return DishTokens::Size::glyphLg; }
    int glyphXl() const { return DishTokens::Size::glyphXl; }
    int glyphHero() const { return 76; }

    int durInstant() const { return DishTokens::Motion::instant; }
    int durFast() const { return DishTokens::Motion::fast; }
    int durNormal() const { return DishTokens::Motion::normal; }
    int durPulse() const { return DishTokens::Motion::pulse; }
    int durBusy() const { return DishTokens::Motion::busy; }
    int durToast() const { return DishTokens::Motion::toast; }
    qreal hoverOpacity() const { return DishTokens::Motion::hoverOpacity; }
    qreal pressedOpacity() const { return DishTokens::Motion::pressedOpacity; }
    qreal draggedOpacity() const { return DishTokens::Motion::draggedOpacity; }
    qreal disabledOpacity() const { return DishTokens::Motion::disabledOpacity; }
    qreal pressScale() const { return DishTokens::Motion::pressScale; }
    qreal tvFocusScale() const { return DishTokens::Motion::tvFocusScale; }
    qreal handheldFocusScale() const { return DishTokens::Motion::handheldFocusScale; }

    int railCompact() const { return DishTokens::Size::railCompact; }
    int railExpanded() const { return DishTokens::Size::railExpanded; }
    int tvFocusRing() const { return DishTokens::Size::tvFocusRing; }
    int handheldNavBar() const { return DishTokens::Size::handheldNavBar; }
    int handheldPromptBar() const { return DishTokens::Size::handheldPromptBar; }
    int navItemHeight() const { return 40; }
    int hitRow() const { return DishTokens::Size::rowPointer; }
    int minTouch() const { return DishTokens::Size::targetPointer; }
    int dotSize() const { return DishTokens::Size::statusDot; }

    int windowMedium() const { return DishTokens::Layout::windowMedium; }
    int windowExpanded() const { return DishTokens::Layout::windowExpanded; }
    int windowLarge() const { return DishTokens::Layout::windowLarge; }
    int windowXlarge() const { return DishTokens::Layout::windowXlarge; }
    int windowHeightCompact() const { return DishTokens::Layout::windowHeightCompact; }
    int windowHeightMedium() const { return DishTokens::Layout::windowHeightMedium; }
    int cardMinWidth() const { return DishTokens::Layout::cardMinWidth; }
    int contentMaxReading() const { return DishTokens::Layout::contentMaxReading; }
    int contentMaxGrid() const { return DishTokens::Layout::contentMaxGrid; }
    int sheetMaxWidth() const { return DishTokens::Layout::sheetMaxWidth; }
    int minWindowWidth() const { return DishTokens::Layout::windowMinWidth; }
    int minWindowHeight() const { return DishTokens::Layout::windowMinHeight; }
    int windowDefaultWidth() const { return DishTokens::Layout::windowDefaultWidth; }
    int windowDefaultHeight() const { return DishTokens::Layout::windowDefaultHeight; }
    int playWindowDefaultWidth() const { return ui::kPlayWindowDefaultWidth; }
    int playWindowDefaultHeight() const { return ui::kPlayWindowDefaultHeight; }
    int playWindowMinWidth() const { return ui::kPlayWindowMinWidth; }
    int playWindowMinHeight() const { return ui::kPlayWindowMinHeight; }
    int desktopCardWidth() const { return DishTokens::Layout::desktopCardWidth; }
    int setupColumn() const { return DishTokens::Layout::setupColumn; }
    int floatingBarMaxWidth() const { return DishTokens::Layout::floatingBarMaxWidth; }
    int tvDrawerWidth() const { return DishTokens::Layout::tvDrawerWidth; }
    int handheldDrawerWidth() const { return DishTokens::Layout::handheldDrawerWidth; }
    int desktopInspectorWidth() const { return DishTokens::Layout::desktopInspectorWidth; }
    int posterCardMinWidth() const { return DishTokens::Layout::posterCardMinWidth; }
    QColor artScrim() const { return QColor::fromRgba(dish::ui::Theme::artScrim); }
    QColor artOnScrim() const { return QColor::fromRgba(dish::ui::Theme::artOnScrim); }
    int narrowBreakpoint() const { return 860; }
    int stackBreakpoint() const { return 760; }
    int wideBreakpoint() const { return 980; }

    qreal textScale() const { return box_.scale; }
    int cardWidth() const { return box_.width; }
    int controllerCardHeight() const { return box_.controllerHeight; }
    int bindingCardHeight() const { return box_.bindingHeight; }
    int pcCardHeight() const { return box_.pcHeight; }
    int playCardHeight() const { return box_.playHeight; }
    int appTileHeight() const { return box_.appTileHeight; }
    int appTileSidePad() const { return box_.appTileSidePad; }
    int cardControlHeight() const { return box_.controlHeight; }
    int cardBandHeight() const { return box_.bandHeight; }
    int cardRowHeight() const { return box_.rowHeight; }
    int cardHeaderHeight() const { return box_.headerHeight; }
    int cardLineHeightName() const { return box_.lineHeightName; }
    int cardLineHeightBody() const { return box_.lineHeightBody; }
    int cardLineHeightDetail() const { return box_.lineHeightDetail; }
    int cardFontName() const { return box_.pxName; }
    int cardFontBody() const { return box_.pxBody; }
    int cardFontDetail() const { return box_.pxDetail; }
    int cardLabelWidth() const { return box_.labelWidth; }
    int cardBatteryWidth() const { return box_.batteryWidth; }
    int cardRateWidth() const { return box_.rateWidth; }

    bool reducedMotion() const { return motion_.reduced(); }
    bool screenReaderActive() const { return screenReaderActive_; }
    bool windowVisible() const { return windowVisible_; }
    void setWindowVisible(bool visible);
    bool portalSubscribed() const { return portalWatcher_.subscribed(); }

    // Applies a single Settings portal SettingChanged payload directly without
    // issuing a blocking Read. Exposed for unit testing.
    void applyPortalSetting(const QString& ns, const QString& key, const QVariant& value);

    Q_INVOKABLE bool shouldCollapseRail(int windowWidth) const;
    Q_INVOKABLE void refreshMotionPreference();
    Q_INVOKABLE void refreshScreenReaderState();
    Q_INVOKABLE void refreshDesktopPreferences();
    void setUiScaleOverride(double scale);

  signals:
    void reducedMotionChanged();
    void screenReaderActiveChanged();
    void scaleChanged();
    void fontFamilyChanged();
    void monoTabularFontChanged();
    void windowVisibleChanged();
    void artTokensChanged();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void onPortalSettingChanged(const QString& ns, const QString& key, const QVariant& value);
    void applyCachedDesktopPreferences();
    void applyReducedMotionFromCache();
    void applyScreenReaderFromCache();
    void applyTextScaleFromCache();
    void refreshFontFamilies();
    void recomputeBox();

    source::system::DesktopPortalWatcher portalWatcher_;
    MotionPreference motion_;
    bool screenReaderActive_ = false;
    bool windowVisible_ = true;
    std::optional<bool> portalReducedMotion_;
    std::optional<bool> gnomeAnimationsEnabled_;
    std::optional<bool> kdePortalAnimationsEnabled_;
    std::optional<bool> gnomeScreenReaderEnabled_;
    std::optional<double> gnomeTextScale_;
    std::optional<double> kdePortalTextScale_;
    double systemTextScale_ = 1.0;
    double uiScaleOverride_ = 0.0;
    QString sansFamily_;
    QString monoFamily_;
    ui::BoxMetrics box_;
};

} // namespace dish::chrome
