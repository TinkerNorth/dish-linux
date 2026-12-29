// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Exposes the C++ design-token palette (dish::ui::Theme / DishTokens.h) to QML as a `Theme`
// singleton, tracking Linux high contrast (D-47) and desktop accent focus ring (D-26).

#pragma once

#include "UI/Theme.h"
#include "source/system/DesktopPortalSettings.h"

#include <QColor>
#include <QEvent>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include <optional>

namespace dish::chrome {

class ThemeBridge : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Theme)
    QML_SINGLETON

    Q_PROPERTY(QColor background READ background NOTIFY paletteChanged)
    Q_PROPERTY(QColor surface READ surface NOTIFY paletteChanged)
    Q_PROPERTY(QColor surfaceDim READ surfaceDim NOTIFY paletteChanged)
    Q_PROPERTY(QColor surfaceFloating READ surfaceFloating NOTIFY paletteChanged)
    Q_PROPERTY(QColor controlFill READ controlFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor primary READ primary NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryDark READ primaryDark NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryStrong READ primaryStrong NOTIFY paletteChanged)
    Q_PROPERTY(QColor onPrimary READ onPrimary NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryFill READ primaryFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor onPrimaryFill READ onPrimaryFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor onSurface READ onSurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor muted READ muted NOTIFY paletteChanged)
    Q_PROPERTY(QColor outline READ outline NOTIFY paletteChanged)
    Q_PROPERTY(QColor outlineStrong READ outlineStrong NOTIFY paletteChanged)
    Q_PROPERTY(QColor outlineSubtle READ outlineSubtle NOTIFY paletteChanged)
    Q_PROPERTY(QColor success READ success NOTIFY paletteChanged)
    Q_PROPERTY(QColor successFill READ successFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor error READ error NOTIFY paletteChanged)
    Q_PROPERTY(QColor errorFill READ errorFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor warning READ warning NOTIFY paletteChanged)
    Q_PROPERTY(QColor warningFill READ warningFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor glyph READ glyph NOTIFY paletteChanged)
    Q_PROPERTY(QColor disabledFg READ disabledFg NOTIFY paletteChanged)
    Q_PROPERTY(QColor disabledFill READ disabledFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor mutedStrong READ mutedStrong NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryHover READ primaryHover NOTIFY paletteChanged)
    Q_PROPERTY(QColor primaryPress READ primaryPress NOTIFY paletteChanged)
    Q_PROPERTY(QColor accentWash24 READ accentWash24 NOTIFY paletteChanged)
    Q_PROPERTY(QColor hoverWash READ hoverWash NOTIFY paletteChanged)
    Q_PROPERTY(QColor pressWash READ pressWash NOTIFY paletteChanged)
    Q_PROPERTY(QColor scrim READ scrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor focusRing READ focusRing NOTIFY paletteChanged)
    Q_PROPERTY(QColor pulse READ pulse NOTIFY paletteChanged)
    Q_PROPERTY(QColor pulseFill READ pulseFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor pulseEdge READ pulseEdge NOTIFY paletteChanged)
    Q_PROPERTY(QColor dimBackground READ dimBackground NOTIFY paletteChanged)
    Q_PROPERTY(QColor dimText READ dimText NOTIFY paletteChanged)
    Q_PROPERTY(QColor dimCard READ dimCard NOTIFY paletteChanged)
    Q_PROPERTY(QColor pictureGround READ pictureGround NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillSurface READ playPillSurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillBorder READ playPillBorder NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillText READ playPillText NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillMuted READ playPillMuted NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillHover READ playPillHover NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillPrimary READ playPillPrimary NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillActiveFill READ playPillActiveFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillWarning READ playPillWarning NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillError READ playPillError NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillErrorFill READ playPillErrorFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillSuccess READ playPillSuccess NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillDisabled READ playPillDisabled NOTIFY paletteChanged)
    Q_PROPERTY(QColor playPillKeySurface READ playPillKeySurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor qrQuietZone READ qrQuietZone NOTIFY paletteChanged)
    Q_PROPERTY(QColor qrModule READ qrModule NOTIFY paletteChanged)
    Q_PROPERTY(QColor playTelemetrySurface READ playTelemetrySurface NOTIFY paletteChanged)
    Q_PROPERTY(QColor playTelemetryBorder READ playTelemetryBorder NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudScrim READ telemetryHudScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudBorder READ telemetryHudBorder NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudText READ telemetryHudText NOTIFY paletteChanged)
    Q_PROPERTY(QColor telemetryHudMuted READ telemetryHudMuted NOTIFY paletteChanged)
    Q_PROPERTY(QColor playOverlayScrim READ playOverlayScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor playSummonHandle READ playSummonHandle NOTIFY paletteChanged)
    Q_PROPERTY(QColor artTopScrim READ artTopScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor padArrangeScrim READ padArrangeScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor touchCursorReticle READ touchCursorReticle NOTIFY paletteChanged)
    Q_PROPERTY(QColor sessionPillFill READ sessionPillFill NOTIFY paletteChanged)
    Q_PROPERTY(QColor sessionPillText READ sessionPillText NOTIFY paletteChanged)
    Q_PROPERTY(QColor micChipLive READ micChipLive NOTIFY paletteChanged)
    Q_PROPERTY(QColor artScrim READ artScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor artOnScrim READ artOnScrim NOTIFY paletteChanged)
    Q_PROPERTY(QColor shadowFloatingColor READ shadowFloatingColor NOTIFY paletteChanged)
    Q_PROPERTY(int shadowFloatingY READ shadowFloatingY NOTIFY paletteChanged)
    Q_PROPERTY(int shadowFloatingBlur READ shadowFloatingBlur NOTIFY paletteChanged)
    Q_PROPERTY(QColor shadowOverlayColor READ shadowOverlayColor NOTIFY paletteChanged)
    Q_PROPERTY(int shadowOverlayY READ shadowOverlayY NOTIFY paletteChanged)
    Q_PROPERTY(int shadowOverlayBlur READ shadowOverlayBlur NOTIFY paletteChanged)
    Q_PROPERTY(bool highContrast READ highContrast NOTIFY paletteChanged)
    Q_PROPERTY(bool portalSubscribed READ portalSubscribed CONSTANT)

  public:
    explicit ThemeBridge(QObject* parent = nullptr);
    ~ThemeBridge() override;

    QColor background() const;
    QColor surface() const;
    QColor surfaceDim() const;
    QColor surfaceFloating() const;
    QColor controlFill() const;
    QColor primary() const;
    QColor primaryDark() const;
    QColor primaryStrong() const;
    QColor onPrimary() const;
    QColor primaryFill() const;
    QColor onPrimaryFill() const;
    QColor onSurface() const;
    QColor muted() const;
    QColor outline() const;
    QColor outlineStrong() const;
    QColor outlineSubtle() const;
    QColor success() const;
    QColor successFill() const;
    QColor error() const;
    QColor errorFill() const;
    QColor warning() const;
    QColor warningFill() const;
    QColor glyph() const;
    QColor disabledFg() const;
    QColor disabledFill() const;
    QColor mutedStrong() const;
    QColor primaryHover() const;
    QColor primaryPress() const;
    QColor accentWash24() const;
    QColor hoverWash() const;
    QColor pressWash() const;
    QColor scrim() const;
    QColor focusRing() const;
    QColor pulse() const;
    QColor pulseFill() const;
    QColor pulseEdge() const;
    QColor dimBackground() const;
    QColor dimText() const;
    QColor dimCard() const;
    QColor pictureGround() const;
    QColor playPillSurface() const;
    QColor playPillBorder() const;
    QColor playPillText() const;
    QColor playPillMuted() const;
    QColor playPillHover() const;
    QColor playPillPrimary() const;
    QColor playPillActiveFill() const;
    QColor playPillWarning() const;
    QColor playPillError() const;
    QColor playPillErrorFill() const;
    QColor playPillSuccess() const;
    QColor playPillDisabled() const;
    QColor playPillKeySurface() const;
    QColor qrQuietZone() const;
    QColor qrModule() const;
    QColor playTelemetrySurface() const;
    QColor playTelemetryBorder() const;
    QColor telemetryHudScrim() const;
    QColor telemetryHudBorder() const;
    QColor telemetryHudText() const;
    QColor telemetryHudMuted() const;
    QColor playOverlayScrim() const;
    QColor playSummonHandle() const;
    QColor artTopScrim() const;
    QColor padArrangeScrim() const;
    QColor touchCursorReticle() const;
    QColor sessionPillFill() const;
    QColor sessionPillText() const;
    QColor micChipLive() const;
    QColor artScrim() const;
    QColor artOnScrim() const;
    QColor shadowFloatingColor() const;
    int shadowFloatingY() const;
    int shadowFloatingBlur() const;
    QColor shadowOverlayColor() const;
    int shadowOverlayY() const;
    int shadowOverlayBlur() const;
    bool highContrast() const;
    bool portalSubscribed() const { return portalWatcher_.subscribed(); }

    // Last pushed system appearance from portal/Qt hints so QmlEntryPoint
    // can apply it without a redundant blocking portal Read.
    std::optional<dish::ui::Appearance> lastSystemAppearance() const {
        return lastSystemAppearance_;
    }

    // Applies a single Settings portal SettingChanged payload directly without
    // issuing a blocking Read. Exposed for unit testing.
    void applyPortalSetting(const QString& ns, const QString& key, const QVariant& value);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshDesktopPreferences();
    Q_INVOKABLE QColor alpha(const QColor& c, qreal a) const;
    Q_INVOKABLE QColor fallbackStopStart(int index) const;
    Q_INVOKABLE QColor fallbackStopEnd(int index) const;

  signals:
    void paletteChanged();
    void systemAppearanceChanged();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void onPortalSettingChanged(const QString& ns, const QString& key, const QVariant& value);
    void applyCachedDesktopPreferences();
    void updateEffectiveHighContrast();

    source::system::DesktopPortalWatcher portalWatcher_;
    std::optional<dish::ui::Appearance> lastSystemAppearance_;
    std::optional<bool> portalContrast_;
    std::optional<bool> gnomeHighContrast_;
    std::optional<bool> qtHighContrast_;
    std::optional<QRgb> portalAccent_;
    std::optional<QRgb> desktopAccent_;
};

} // namespace dish::chrome
