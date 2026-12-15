// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/chrome/ThemeBridge.h"

#include "UI/Theme.h"

#include <QDBusConnection>

namespace dish::chrome {

namespace {

QColor withAlpha(QRgb base, int alpha) {
    QColor c = QColor::fromRgba(base);
    c.setAlpha(alpha);
    return c;
}

bool lightActive() { return dish::ui::activeAppearance() == dish::ui::Appearance::Light; }

} // namespace

ThemeBridge::ThemeBridge(QObject* parent)
    : QObject(parent), desktopAccent_(dish::ui::detectSystemAccentColor()) {
    dish::ui::setActiveHighContrast(dish::ui::detectSystemHighContrast());

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                    QStringLiteral("/org/freedesktop/portal/desktop"),
                    QStringLiteral("org.freedesktop.portal.Settings"),
                    QStringLiteral("SettingChanged"), this,
                    SLOT(onPortalSettingChanged(QString, QString, QDBusVariant)));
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
QColor ThemeBridge::sessionPillFill() const {
    return QColor::fromRgba(dish::ui::Theme::sessionPillFill);
}
QColor ThemeBridge::sessionPillText() const {
    return QColor::fromRgba(dish::ui::Theme::sessionPillText);
}
QColor ThemeBridge::micChipLive() const { return QColor::fromRgba(dish::ui::Theme::micChipLive); }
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

void ThemeBridge::refreshDesktopPreferences() {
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

QColor ThemeBridge::alpha(const QColor& c, qreal a) const {
    QColor out = c;
    out.setAlphaF(static_cast<float>(qBound(0.0, a, 1.0)));
    return out;
}

void ThemeBridge::onPortalSettingChanged(const QString& ns, const QString& key,
                                         const QDBusVariant&) {
    if (ns == QStringLiteral("org.freedesktop.appearance") &&
        key == QStringLiteral("color-scheme")) {
        emit systemAppearanceChanged();
        return;
    }
    if ((ns == QStringLiteral("org.freedesktop.appearance") &&
         (key == QStringLiteral("contrast") || key == QStringLiteral("accent-color"))) ||
        (ns == QStringLiteral("org.gnome.desktop.a11y.interface") &&
         key == QStringLiteral("high-contrast"))) {
        refreshDesktopPreferences();
    }
}

} // namespace dish::chrome
