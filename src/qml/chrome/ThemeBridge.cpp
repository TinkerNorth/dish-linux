// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/ThemeBridge.h"

#include "UI/Theme.h"

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#include <QAccessibilityHints>
#endif
#include <QCoreApplication>
#include <QDBusConnection>
#include <QGuiApplication>
#include <QStyleHints>

namespace dish::chrome {

namespace {

QColor withAlpha(QRgb base, int alpha) {
    QColor c = QColor::fromRgba(base);
    c.setAlpha(alpha);
    return c;
}

bool lightActive() { return dish::ui::activeAppearance() == dish::ui::Appearance::Light; }

const DishTokens::ComponentPalette& darkCinemaComponents() noexcept {
    return dish::ui::activeHighContrast() ? DishTokens::kDarkHighContrastComponents
                                          : DishTokens::kDarkComponents;
}

QVariant unwrapVariant(const QDBusVariant& raw) {
    const QVariant outer = raw.variant();
    if (outer.canConvert<QDBusVariant>()) { return outer.value<QDBusVariant>().variant(); }
    return outer;
}

} // namespace

ThemeBridge::ThemeBridge(QObject* parent)
    : QObject(parent), desktopAccent_(dish::ui::detectSystemAccentColor()) {
    dish::ui::setActiveHighContrast(dish::ui::detectSystemHighContrast());

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected() && dish::ui::portalDesktopAvailable()) {
        const bool connected = bus.connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("SettingChanged"),
            this, SLOT(onPortalSettingChanged(QString, QString, QDBusVariant)));
        portalSubscribed_ = connected;
    }

    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        app->installEventFilter(this);
        if (auto* hints = QGuiApplication::styleHints()) {
            connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme scheme) {
                if (scheme == Qt::ColorScheme::Light) {
                    lastSystemAppearance_ = dish::ui::Appearance::Light;
                    emit systemAppearanceChanged();
                } else if (scheme == Qt::ColorScheme::Dark) {
                    lastSystemAppearance_ = dish::ui::Appearance::Dark;
                    emit systemAppearanceChanged();
                }
            });
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
            if (auto* a11y = hints->accessibility()) {
                connect(a11y, &QAccessibilityHints::contrastPreferenceChanged, this,
                        [this](Qt::ContrastPreference pref) {
                            qtHighContrast_ = (pref == Qt::ContrastPreference::HighContrast);
                            updateEffectiveHighContrast();
                        });
            }
#endif
        }
    }
}

ThemeBridge::~ThemeBridge() {
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        app->removeEventFilter(this);
    }
}

QColor ThemeBridge::background() const { return QColor::fromRgba(dish::ui::Theme::background); }
QColor ThemeBridge::surface() const { return QColor::fromRgba(dish::ui::Theme::surface); }
QColor ThemeBridge::surfaceDim() const { return QColor::fromRgba(dish::ui::Theme::surfaceDim); }
QColor ThemeBridge::surfaceFloating() const {
    return QColor::fromRgba(dish::ui::Theme::surfaceFloating);
}
QColor ThemeBridge::controlFill() const { return QColor::fromRgba(dish::ui::Theme::controlFill); }
QColor ThemeBridge::primary() const { return QColor::fromRgba(dish::ui::Theme::primary); }
QColor ThemeBridge::primaryDark() const { return QColor::fromRgba(dish::ui::Theme::primaryDark); }
QColor ThemeBridge::primaryStrong() const {
    return QColor::fromRgba(dish::ui::Theme::primaryStrong);
}
QColor ThemeBridge::onPrimary() const { return QColor::fromRgba(dish::ui::Theme::onPrimary); }
QColor ThemeBridge::primaryFill() const { return QColor::fromRgba(dish::ui::Theme::primaryFill); }
QColor ThemeBridge::onPrimaryFill() const {
    return QColor::fromRgba(dish::ui::Theme::onPrimaryFill);
}
QColor ThemeBridge::onSurface() const { return QColor::fromRgba(dish::ui::Theme::onSurface); }
QColor ThemeBridge::muted() const { return QColor::fromRgba(dish::ui::Theme::muted); }
QColor ThemeBridge::outline() const { return QColor::fromRgba(dish::ui::Theme::outline); }
QColor ThemeBridge::outlineStrong() const {
    return QColor::fromRgba(dish::ui::Theme::outlineStrong);
}
QColor ThemeBridge::outlineSubtle() const {
    return QColor::fromRgba(dish::ui::Theme::outlineSubtle);
}
QColor ThemeBridge::success() const { return QColor::fromRgba(dish::ui::Theme::success); }
QColor ThemeBridge::successFill() const { return QColor::fromRgba(dish::ui::Theme::successFill); }
QColor ThemeBridge::error() const { return QColor::fromRgba(dish::ui::Theme::error); }
QColor ThemeBridge::errorFill() const { return QColor::fromRgba(dish::ui::Theme::errorFill); }
QColor ThemeBridge::warning() const { return QColor::fromRgba(dish::ui::Theme::warning); }
QColor ThemeBridge::warningFill() const { return QColor::fromRgba(dish::ui::Theme::warningFill); }
QColor ThemeBridge::glyph() const { return QColor::fromRgba(dish::ui::Theme::glyph); }
QColor ThemeBridge::disabledFg() const { return QColor::fromRgba(dish::ui::Theme::disabledFg); }
QColor ThemeBridge::disabledFill() const { return QColor::fromRgba(dish::ui::Theme::disabledFill); }
QColor ThemeBridge::mutedStrong() const { return QColor::fromRgba(dish::ui::Theme::mutedStrong); }

QColor ThemeBridge::primaryHover() const {
    return withAlpha(dish::ui::Theme::primary, lightActive() ? 26 : 31);
}
QColor ThemeBridge::primaryPress() const {
    return withAlpha(dish::ui::Theme::primary, lightActive() ? 41 : 46);
}
QColor ThemeBridge::accentWash24() const {
    return withAlpha(dish::ui::Theme::primary, lightActive() ? 56 : 61);
}
QColor ThemeBridge::hoverWash() const { return QColor::fromRgba(dish::ui::Theme::hoverWash); }
QColor ThemeBridge::pressWash() const { return QColor::fromRgba(dish::ui::Theme::pressWash); }
QColor ThemeBridge::scrim() const { return QColor::fromRgba(dish::ui::Theme::scrim); }

QColor ThemeBridge::focusRing() const {
    return QColor::fromRgba(dish::ui::liftFocusRingColor(
        desktopAccent_, dish::ui::Theme::primary, dish::ui::Theme::surface,
        dish::ui::Theme::background, dish::ui::Theme::onSurface));
}

QColor ThemeBridge::pulse() const { return QColor::fromRgba(dish::ui::Theme::pulse); }
QColor ThemeBridge::pulseFill() const { return QColor::fromRgba(dish::ui::Theme::pulseFill); }
QColor ThemeBridge::pulseEdge() const { return withAlpha(dish::ui::Theme::pulse, 89); }
QColor ThemeBridge::dimBackground() const {
    return QColor::fromRgba(dish::ui::Theme::dimBackground);
}
QColor ThemeBridge::dimText() const { return QColor::fromRgba(dish::ui::Theme::dimText); }
QColor ThemeBridge::dimCard() const { return QColor::fromRgba(dish::ui::Theme::dimCard); }
QColor ThemeBridge::pictureGround() const {
    return QColor::fromRgba(dish::ui::Theme::pictureGround);
}
QColor ThemeBridge::playPillSurface() const {
    return QColor::fromRgba(darkCinemaComponents().playPillSurface);
}
QColor ThemeBridge::playPillBorder() const {
    return QColor::fromRgba(darkCinemaComponents().playPillBorder);
}
QColor ThemeBridge::playPillText() const {
    return QColor::fromRgba(darkCinemaComponents().playPillText);
}
QColor ThemeBridge::playPillMuted() const {
    return QColor::fromRgba(darkCinemaComponents().playPillMuted);
}
QColor ThemeBridge::playPillHover() const { return QColor::fromRgba(DishTokens::kDark.hoverWash); }
QColor ThemeBridge::playPillPrimary() const { return QColor::fromRgba(DishTokens::kDark.primary); }
QColor ThemeBridge::playPillActiveFill() const {
    return dish::ui::activeHighContrast()
               ? QColor::fromRgba(DishTokens::kDarkHighContrast.primaryFill)
               : withAlpha(DishTokens::kDark.primary, 56);
}
QColor ThemeBridge::playPillWarning() const { return QColor::fromRgba(DishTokens::kDark.warning); }
QColor ThemeBridge::playPillError() const { return QColor::fromRgba(DishTokens::kDark.error); }
QColor ThemeBridge::playPillErrorFill() const {
    return QColor::fromRgba(DishTokens::kDark.errorFill);
}
QColor ThemeBridge::playPillSuccess() const {
    return QColor::fromRgba(darkCinemaComponents().playPillSuccess);
}
QColor ThemeBridge::playPillDisabled() const {
    return QColor::fromRgba(darkCinemaComponents().playPillDisabled);
}
QColor ThemeBridge::playPillKeySurface() const {
    return QColor::fromRgba(darkCinemaComponents().playPillKeySurface);
}
QColor ThemeBridge::qrQuietZone() const {
    return QColor::fromRgba(darkCinemaComponents().qrQuietZone);
}
QColor ThemeBridge::qrModule() const { return QColor::fromRgba(darkCinemaComponents().qrModule); }
QColor ThemeBridge::playTelemetrySurface() const { return telemetryHudScrim(); }
QColor ThemeBridge::playTelemetryBorder() const { return telemetryHudBorder(); }
QColor ThemeBridge::telemetryHudScrim() const {
    return dish::ui::activeHighContrast() ? QColor::fromRgba(DishTokens::kDark.surfaceFloating)
                                          : QColor::fromRgba(dish::ui::Theme::telemetryHudScrim);
}
QColor ThemeBridge::telemetryHudBorder() const {
    return dish::ui::activeHighContrast() ? QColor::fromRgba(DishTokens::kDark.onSurface)
                                          : QColor::fromRgba(dish::ui::Theme::telemetryHudBorder);
}
QColor ThemeBridge::telemetryHudText() const {
    return QColor::fromRgba(dish::ui::Theme::telemetryHudText);
}
QColor ThemeBridge::telemetryHudMuted() const {
    return dish::ui::activeHighContrast() ? QColor::fromRgba(dish::ui::Theme::telemetryHudText)
                                          : QColor::fromRgba(dish::ui::Theme::telemetryHudMuted);
}
QColor ThemeBridge::playOverlayScrim() const {
    return dish::ui::activeHighContrast() ? QColor(Qt::transparent)
                                          : QColor::fromRgba(dish::ui::Theme::playOverlayScrim);
}
QColor ThemeBridge::playSummonHandle() const {
    return dish::ui::activeHighContrast() ? withAlpha(DishTokens::kDark.onSurface, 153)
                                          : QColor::fromRgba(dish::ui::Theme::playSummonHandle);
}
QColor ThemeBridge::artTopScrim() const { return QColor::fromRgba(dish::ui::Theme::artTopScrim); }
QColor ThemeBridge::padArrangeScrim() const {
    return QColor::fromRgba(dish::ui::Theme::padArrangeScrim);
}
QColor ThemeBridge::touchCursorReticle() const {
    return QColor::fromRgba(dish::ui::Theme::touchCursorReticle);
}
QColor ThemeBridge::sessionPillFill() const {
    return QColor::fromRgba(dish::ui::Theme::sessionPillFill);
}
QColor ThemeBridge::sessionPillText() const {
    return QColor::fromRgba(dish::ui::Theme::sessionPillText);
}
QColor ThemeBridge::micChipLive() const { return QColor::fromRgba(dish::ui::Theme::micChipLive); }
QColor ThemeBridge::artScrim() const { return QColor::fromRgba(dish::ui::Theme::artScrim); }
QColor ThemeBridge::artOnScrim() const { return QColor::fromRgba(dish::ui::Theme::artOnScrim); }
QColor ThemeBridge::shadowFloatingColor() const {
    return QColor::fromRgba(dish::ui::Theme::shadows.floating.color);
}
int ThemeBridge::shadowFloatingY() const { return dish::ui::Theme::shadows.floating.y; }
int ThemeBridge::shadowFloatingBlur() const { return dish::ui::Theme::shadows.floating.blur; }
QColor ThemeBridge::shadowOverlayColor() const {
    return QColor::fromRgba(dish::ui::Theme::shadows.overlay.color);
}
int ThemeBridge::shadowOverlayY() const { return dish::ui::Theme::shadows.overlay.y; }
int ThemeBridge::shadowOverlayBlur() const { return dish::ui::Theme::shadows.overlay.blur; }
bool ThemeBridge::highContrast() const { return dish::ui::activeHighContrast(); }

void ThemeBridge::refresh() { emit paletteChanged(); }

void ThemeBridge::applyCachedDesktopPreferences() {
    const bool hcNow = dish::ui::detectSystemHighContrast();
    const std::optional<QRgb> accentNow = dish::ui::detectSystemAccentColor();
    bool changed = false;
    if (hcNow != dish::ui::activeHighContrast()) {
        dish::ui::setActiveHighContrast(hcNow);
        changed = true;
    }
    if (accentNow != desktopAccent_) {
        desktopAccent_ = accentNow;
        changed = true;
    }
    if (changed) { emit paletteChanged(); }
}

void ThemeBridge::refreshDesktopPreferences() {
    applyCachedDesktopPreferences();
    if (!portalSubscribed_ && dish::ui::portalDesktopAvailable()) {
        dish::ui::refreshPortalSettingsAsync(this, [this]() { applyCachedDesktopPreferences(); });
    }
}

QColor ThemeBridge::alpha(const QColor& c, qreal a) const {
    QColor out = c;
    out.setAlphaF(static_cast<float>(qBound(0.0, a, 1.0)));
    return out;
}

QColor ThemeBridge::fallbackStopStart(int index) const {
    if (dish::ui::activeHighContrast()) { return surface(); }
    const std::size_t idx = static_cast<std::size_t>(index) & 7U;
    return QColor::fromRgba(DishTokens::kFallbackPalette[idx].start);
}

QColor ThemeBridge::fallbackStopEnd(int index) const {
    if (dish::ui::activeHighContrast()) { return surface(); }
    const std::size_t idx = static_cast<std::size_t>(index) & 7U;
    return QColor::fromRgba(DishTokens::kFallbackPalette[idx].end);
}

bool ThemeBridge::eventFilter(QObject* watched, QEvent* event) {
    if (event != nullptr && event->type() == QEvent::ApplicationPaletteChange &&
        !portalAccent_.has_value()) {
        const auto kdeAccent = dish::ui::detectKdePaletteAccent();
        if (kdeAccent != desktopAccent_) {
            desktopAccent_ = kdeAccent;
            emit paletteChanged();
        }
    }
    return QObject::eventFilter(watched, event);
}

void ThemeBridge::applyPortalSetting(const QString& ns, const QString& key, const QVariant& value) {
    if (ns == QStringLiteral("org.freedesktop.appearance")) {
        if (key == QStringLiteral("color-scheme")) {
            if (const auto parsed = dish::ui::parsePortalColorScheme(value)) {
                lastSystemAppearance_ = *parsed;
                emit systemAppearanceChanged();
            }
            return;
        }
        if (key == QStringLiteral("contrast")) {
            if (const auto parsed = dish::ui::parsePortalHighContrast(value, QVariant())) {
                portalContrast_ = *parsed;
                updateEffectiveHighContrast();
            }
            return;
        }
        if (key == QStringLiteral("accent-color")) {
            const auto parsed = dish::ui::parsePortalAccentColor(value);
            portalAccent_ = parsed;
            const auto nextAccent =
                parsed.has_value() ? parsed : dish::ui::detectKdePaletteAccent();
            if (nextAccent != desktopAccent_) {
                desktopAccent_ = nextAccent;
                emit paletteChanged();
            }
            return;
        }
    }
    if (ns == QStringLiteral("org.gnome.desktop.a11y.interface") &&
        key == QStringLiteral("high-contrast")) {
        if (const auto parsed = dish::ui::parsePortalHighContrast(QVariant(), value)) {
            gnomeHighContrast_ = *parsed;
            updateEffectiveHighContrast();
        }
    }
}

void ThemeBridge::onPortalSettingChanged(const QString& ns, const QString& key,
                                         const QDBusVariant& value) {
    const QVariant unwrapped = unwrapVariant(value);
    dish::ui::updateCachedPortalSetting(ns, key, unwrapped);
    applyPortalSetting(ns, key, unwrapped);
}

void ThemeBridge::updateEffectiveHighContrast() {
    const bool next = portalContrast_.has_value()      ? *portalContrast_
                      : gnomeHighContrast_.has_value() ? *gnomeHighContrast_
                      : qtHighContrast_.has_value()    ? *qtHighContrast_
                                                       : dish::ui::activeHighContrast();
    if (next == dish::ui::activeHighContrast()) { return; }
    dish::ui::setActiveHighContrast(next);
    emit paletteChanged();
}

} // namespace dish::chrome
