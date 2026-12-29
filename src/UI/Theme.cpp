// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Theme.h"

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#include <QAccessibilityHints>
#endif
#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QPalette>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QVariantMap>

#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace dish::ui {

namespace {

ThemePalette fromDishTokens(const DishTokens::Palette& p, const DishTokens::ComponentPalette& c,
                            const DishTokens::Shadows& s) noexcept {
    return ThemePalette{
        p.background,
        p.surface,
        p.surfaceDim,
        p.surfaceFloating,
        p.controlFill,
        p.primary,
        p.primaryStrong,
        p.primaryStrong,
        p.onPrimary,
        p.primaryFill,
        p.onPrimaryFill,
        p.onSurface,
        p.muted,
        p.outline,
        p.outlineStrong,
        p.outlineSubtle,
        p.success,
        p.successFill,
        p.error,
        p.errorFill,
        p.warning,
        p.warningFill,
        p.pulse,
        p.pulseFill,
        p.brandGlyph,
        p.disabled,
        p.disabledFill,
        p.mutedStrong,
        p.scrim,
        p.hoverWash,
        p.pressWash,
        p.dimBackground,
        p.dimText,
        p.dimCard,
        p.pictureGround,
        c.sessionPillFill,
        c.sessionPillText,
        c.micChipLive,
        c.artScrim,
        c.artOnScrim,
        c.telemetryHudScrim,
        c.telemetryHudBorder,
        c.telemetryHudText,
        c.telemetryHudMuted,
        c.playOverlayScrim,
        c.playSummonHandle,
        c.artTopScrim,
        c.padArrangeScrim,
        c.touchCursorReticle,
        c.padOverlayFill,
        c.padOverlayStroke,
        c.padOverlayHalo,
        c.padOverlayActiveFill,
        c.playPillSurface,
        c.playPillText,
        c.playPillMuted,
        c.playPillSuccess,
        c.playPillDisabled,
        c.playPillKeySurface,
        c.playPillBorder,
        c.qrQuietZone,
        c.qrModule,
        s,
    };
}

double channelLuminance(int value8) noexcept {
    const double c = static_cast<double>(value8) / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double relativeLuminance(QRgb rgb) noexcept {
    return 0.2126 * channelLuminance(qRed(rgb)) + 0.7152 * channelLuminance(qGreen(rgb)) +
           0.0722 * channelLuminance(qBlue(rgb));
}

struct PortalCache {
    bool probed = false;
    bool portalAvailable = false;
    bool refreshInFlight = false;
    std::uint64_t generation = 0;
    QVariantMap values;
    struct PendingCallback {
        bool hasContext = false;
        QPointer<QObject> context;
        std::function<void()> callback;
    };
    std::vector<PendingCallback> pendingCallbacks;
};

PortalCache& portalCache() {
    static PortalCache cache;
    return cache;
}

QString portalCacheKey(const QString& ns, const QString& key) {
    return ns + QLatin1Char('/') + key;
}

QVariant unwrapPortalVariant(const QVariant& raw) {
    QVariant value = raw;
    while (value.canConvert<QDBusVariant>()) { value = value.value<QDBusVariant>().variant(); }
    return value;
}

QVariant normalizePortalValue(const QString& ns, const QString& key, const QVariant& raw) {
    const QVariant unwrapped = unwrapPortalVariant(raw);
    if (ns == QLatin1String("org.freedesktop.appearance") && key == QLatin1String("accent-color")) {
        if (const auto accent = parsePortalAccentColor(unwrapped)) {
            return QColor::fromRgb(*accent);
        }
        return {};
    }
    return unwrapped;
}

QDBusMessage makePortalReadAllCall() {
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Settings"), QStringLiteral("ReadAll"));
    const QStringList namespaces{
        QStringLiteral("org.freedesktop.appearance"),
        QStringLiteral("org.gnome.desktop.interface"),
        QStringLiteral("org.gnome.desktop.a11y.interface"),
        QStringLiteral("org.kde.kdeglobals.KDE"),
        QStringLiteral("org.kde.kdeglobals.General"),
    };
    call << namespaces;
    return call;
}

QVariantMap parsePortalReadAllReply(const QDBusMessage& reply) {
    QVariantMap out;
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) { return out; }
    const QVariant first = reply.arguments().first();
    if (!first.canConvert<QDBusArgument>()) { return out; }
    const auto outer = first.value<QDBusArgument>();
    if (outer.currentType() != QDBusArgument::MapType) { return out; }
    outer.beginMap();
    while (!outer.atEnd()) {
        outer.beginMapEntry();
        QString ns;
        outer >> ns;
        if (outer.currentType() == QDBusArgument::MapType) {
            outer.beginMap();
            while (!outer.atEnd()) {
                outer.beginMapEntry();
                QString key;
                QDBusVariant val;
                outer >> key >> val;
                outer.endMapEntry();
                out.insert(portalCacheKey(ns, key), normalizePortalValue(ns, key, val.variant()));
            }
            outer.endMap();
        }
        outer.endMapEntry();
    }
    outer.endMap();
    return out;
}

void ensurePortalCacheProbed() {
    PortalCache& cache = portalCache();
    if (cache.probed) { return; }
    cache.probed = true;
    cache.portalAvailable = false;
    cache.values.clear();

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }
    QDBusConnectionInterface* iface = bus.interface();
    if (iface == nullptr) { return; }
    const QDBusReply<bool> registered =
        iface->isServiceRegistered(QStringLiteral("org.freedesktop.portal.Desktop"));
    if (!registered.isValid() || !registered.value()) { return; }

    cache.portalAvailable = true;
    const QDBusMessage reply = bus.call(makePortalReadAllCall(), QDBus::Block, /*timeoutMs=*/150);
    if (reply.type() == QDBusMessage::ReplyMessage) {
        cache.values = parsePortalReadAllReply(reply);
    }
}

QVariant readPortalSetting(const QString& ns, const QString& key) {
    return cachedPortalSetting(ns, key);
}

void applyQtColorScheme(Appearance appearance) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr) {
        if (auto* hints = QGuiApplication::styleHints()) {
            hints->setColorScheme(appearance == Appearance::Light ? Qt::ColorScheme::Light
                                                                  : Qt::ColorScheme::Dark);
        }
    }
#else
    static_cast<void>(appearance);
#endif
}

Appearance g_activeAppearance = Appearance::Dark;
bool g_activeHighContrast = false;

} // namespace

double wcagContrastRatio(QRgb a, QRgb b) noexcept {
    const double la = relativeLuminance(a);
    const double lb = relativeLuminance(b);
    const double hi = la > lb ? la : lb;
    const double lo = la > lb ? lb : la;
    return (hi + 0.05) / (lo + 0.05);
}

QRgb liftFocusRingColor(std::optional<QRgb> desktopAccent, QRgb primary, QRgb surface,
                        QRgb background, QRgb onSurface) noexcept {
    if (!desktopAccent.has_value()) { return primary; }
    const QRgb accent = *desktopAccent;
    const int br = qRed(accent);
    const int bg = qGreen(accent);
    const int bb = qBlue(accent);
    const int gr = qRed(onSurface);
    const int gg = qGreen(onSurface);
    const int gb = qBlue(onSurface);
    for (int step = 0; step <= 100; ++step) {
        const double t = static_cast<double>(step) / 100.0;
        const int r = static_cast<int>(
            std::llround(static_cast<double>(br) + static_cast<double>(gr - br) * t));
        const int g = static_cast<int>(
            std::llround(static_cast<double>(bg) + static_cast<double>(gg - bg) * t));
        const int b = static_cast<int>(
            std::llround(static_cast<double>(bb) + static_cast<double>(gb - bb) * t));
        const QRgb candidate = qRgb(r, g, b);
        if (wcagContrastRatio(candidate, surface) >= 3.0 &&
            wcagContrastRatio(candidate, background) >= 3.0) {
            return candidate;
        }
    }
    return onSurface;
}

const ThemePalette& darkPalette() {
    static const ThemePalette kDark =
        fromDishTokens(DishTokens::kDark, DishTokens::kDarkComponents, DishTokens::kDarkShadows);
    return kDark;
}

const ThemePalette& lightPalette() {
    static const ThemePalette kLight =
        fromDishTokens(DishTokens::kLight, DishTokens::kLightComponents, DishTokens::kLightShadows);
    return kLight;
}

const ThemePalette& darkHighContrastPalette() {
    static const ThemePalette kDarkHc =
        fromDishTokens(DishTokens::kDarkHighContrast, DishTokens::kDarkHighContrastComponents,
                       DishTokens::kDarkShadows);
    return kDarkHc;
}

const ThemePalette& lightHighContrastPalette() {
    static const ThemePalette kLightHc = fromDishTokens(
        DishTokens::kLightHighContrast, DishTokens::kLightComponents, DishTokens::kLightShadows);
    return kLightHc;
}

const ThemePalette& paletteFor(Appearance appearance, bool highContrast) {
    if (appearance == Appearance::Light) {
        return highContrast ? lightHighContrastPalette() : lightPalette();
    }
    return highContrast ? darkHighContrastPalette() : darkPalette();
}

QRgb Theme::background = darkPalette().background;
QRgb Theme::surface = darkPalette().surface;
QRgb Theme::surfaceDim = darkPalette().surfaceDim;
QRgb Theme::surfaceFloating = darkPalette().surfaceFloating;
QRgb Theme::controlFill = darkPalette().controlFill;
QRgb Theme::primary = darkPalette().primary;
QRgb Theme::primaryDark = darkPalette().primaryDark;
QRgb Theme::primaryStrong = darkPalette().primaryStrong;
QRgb Theme::onPrimary = darkPalette().onPrimary;
QRgb Theme::primaryFill = darkPalette().primaryFill;
QRgb Theme::onPrimaryFill = darkPalette().onPrimaryFill;
QRgb Theme::onSurface = darkPalette().onSurface;
QRgb Theme::muted = darkPalette().muted;
QRgb Theme::outline = darkPalette().outline;
QRgb Theme::outlineStrong = darkPalette().outlineStrong;
QRgb Theme::outlineSubtle = darkPalette().outlineSubtle;
QRgb Theme::success = darkPalette().success;
QRgb Theme::successFill = darkPalette().successFill;
QRgb Theme::error = darkPalette().error;
QRgb Theme::errorFill = darkPalette().errorFill;
QRgb Theme::warning = darkPalette().warning;
QRgb Theme::warningFill = darkPalette().warningFill;
QRgb Theme::pulse = darkPalette().pulse;
QRgb Theme::pulseFill = darkPalette().pulseFill;
QRgb Theme::glyph = darkPalette().glyph;
QRgb Theme::disabledFg = darkPalette().disabledFg;
QRgb Theme::disabledFill = darkPalette().disabledFill;
QRgb Theme::mutedStrong = darkPalette().mutedStrong;
QRgb Theme::scrim = darkPalette().scrim;
QRgb Theme::hoverWash = darkPalette().hoverWash;
QRgb Theme::pressWash = darkPalette().pressWash;
QRgb Theme::dimBackground = darkPalette().dimBackground;
QRgb Theme::dimText = darkPalette().dimText;
QRgb Theme::dimCard = darkPalette().dimCard;
QRgb Theme::pictureGround = darkPalette().pictureGround;
QRgb Theme::sessionPillFill = darkPalette().sessionPillFill;
QRgb Theme::sessionPillText = darkPalette().sessionPillText;
QRgb Theme::micChipLive = darkPalette().micChipLive;
QRgb Theme::artScrim = darkPalette().artScrim;
QRgb Theme::artOnScrim = darkPalette().artOnScrim;
QRgb Theme::telemetryHudScrim = darkPalette().telemetryHudScrim;
QRgb Theme::telemetryHudBorder = darkPalette().telemetryHudBorder;
QRgb Theme::telemetryHudText = darkPalette().telemetryHudText;
QRgb Theme::telemetryHudMuted = darkPalette().telemetryHudMuted;
QRgb Theme::playOverlayScrim = darkPalette().playOverlayScrim;
QRgb Theme::playSummonHandle = darkPalette().playSummonHandle;
QRgb Theme::artTopScrim = darkPalette().artTopScrim;
QRgb Theme::padArrangeScrim = darkPalette().padArrangeScrim;
QRgb Theme::touchCursorReticle = darkPalette().touchCursorReticle;
QRgb Theme::padOverlayFill = darkPalette().padOverlayFill;
QRgb Theme::padOverlayStroke = darkPalette().padOverlayStroke;
QRgb Theme::padOverlayHalo = darkPalette().padOverlayHalo;
QRgb Theme::padOverlayActiveFill = darkPalette().padOverlayActiveFill;
QRgb Theme::playPillSurface = darkPalette().playPillSurface;
QRgb Theme::playPillText = darkPalette().playPillText;
QRgb Theme::playPillMuted = darkPalette().playPillMuted;
QRgb Theme::playPillSuccess = darkPalette().playPillSuccess;
QRgb Theme::playPillDisabled = darkPalette().playPillDisabled;
QRgb Theme::playPillKeySurface = darkPalette().playPillKeySurface;
QRgb Theme::playPillBorder = darkPalette().playPillBorder;
QRgb Theme::qrQuietZone = darkPalette().qrQuietZone;
QRgb Theme::qrModule = darkPalette().qrModule;
DishTokens::Shadows Theme::shadows = darkPalette().shadows;

void setActivePalette(const ThemePalette& palette) {
    Theme::background = palette.background;
    Theme::surface = palette.surface;
    Theme::surfaceDim = palette.surfaceDim;
    Theme::surfaceFloating = palette.surfaceFloating;
    Theme::controlFill = palette.controlFill;
    Theme::primary = palette.primary;
    Theme::primaryDark = palette.primaryDark;
    Theme::primaryStrong = palette.primaryStrong;
    Theme::onPrimary = palette.onPrimary;
    Theme::primaryFill = palette.primaryFill;
    Theme::onPrimaryFill = palette.onPrimaryFill;
    Theme::onSurface = palette.onSurface;
    Theme::muted = palette.muted;
    Theme::outline = palette.outline;
    Theme::outlineStrong = palette.outlineStrong;
    Theme::outlineSubtle = palette.outlineSubtle;
    Theme::success = palette.success;
    Theme::successFill = palette.successFill;
    Theme::error = palette.error;
    Theme::errorFill = palette.errorFill;
    Theme::warning = palette.warning;
    Theme::warningFill = palette.warningFill;
    Theme::pulse = palette.pulse;
    Theme::pulseFill = palette.pulseFill;
    Theme::glyph = palette.glyph;
    Theme::disabledFg = palette.disabledFg;
    Theme::disabledFill = palette.disabledFill;
    Theme::mutedStrong = palette.mutedStrong;
    Theme::scrim = palette.scrim;
    Theme::hoverWash = palette.hoverWash;
    Theme::pressWash = palette.pressWash;
    Theme::dimBackground = palette.dimBackground;
    Theme::dimText = palette.dimText;
    Theme::dimCard = palette.dimCard;
    Theme::pictureGround = palette.pictureGround;
    Theme::sessionPillFill = palette.sessionPillFill;
    Theme::sessionPillText = palette.sessionPillText;
    Theme::micChipLive = palette.micChipLive;
    Theme::artScrim = palette.artScrim;
    Theme::artOnScrim = palette.artOnScrim;
    Theme::telemetryHudScrim = palette.telemetryHudScrim;
    Theme::telemetryHudBorder = palette.telemetryHudBorder;
    Theme::telemetryHudText = palette.telemetryHudText;
    Theme::telemetryHudMuted = palette.telemetryHudMuted;
    Theme::playOverlayScrim = palette.playOverlayScrim;
    Theme::playSummonHandle = palette.playSummonHandle;
    Theme::artTopScrim = palette.artTopScrim;
    Theme::padArrangeScrim = palette.padArrangeScrim;
    Theme::touchCursorReticle = palette.touchCursorReticle;
    Theme::padOverlayFill = palette.padOverlayFill;
    Theme::padOverlayStroke = palette.padOverlayStroke;
    Theme::padOverlayHalo = palette.padOverlayHalo;
    Theme::padOverlayActiveFill = palette.padOverlayActiveFill;
    Theme::playPillSurface = palette.playPillSurface;
    Theme::playPillText = palette.playPillText;
    Theme::playPillMuted = palette.playPillMuted;
    Theme::playPillSuccess = palette.playPillSuccess;
    Theme::playPillDisabled = palette.playPillDisabled;
    Theme::playPillKeySurface = palette.playPillKeySurface;
    Theme::playPillBorder = palette.playPillBorder;
    Theme::qrQuietZone = palette.qrQuietZone;
    Theme::qrModule = palette.qrModule;
    Theme::shadows = palette.shadows;
}

Appearance activeAppearance() { return g_activeAppearance; }

bool activeHighContrast() { return g_activeHighContrast; }

void setActiveAppearance(Appearance appearance) {
    setActiveAppearance(appearance, g_activeHighContrast);
}

void setActiveAppearance(Appearance appearance, bool highContrast) {
    g_activeAppearance = appearance;
    g_activeHighContrast = highContrast;
    setActivePalette(paletteFor(appearance, highContrast));
    applyQtColorScheme(appearance);
}

void setActiveHighContrast(bool highContrast) {
    setActiveAppearance(g_activeAppearance, highContrast);
}

Appearance detectSystemAppearance() {
    // Read the Settings portal first: Qt's GTK 3 platform theme reports light whenever GNOME
    // High Contrast is on (QTBUG-139358), while the portal keeps the user's colour scheme.
    const QVariant portalScheme = readPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                                                    QStringLiteral("color-scheme"));
    if (const auto parsed = parsePortalColorScheme(portalScheme)) { return *parsed; }
    if (auto* hints = QGuiApplication::styleHints()) {
        if (hints->colorScheme() == Qt::ColorScheme::Light) { return Appearance::Light; }
        if (hints->colorScheme() == Qt::ColorScheme::Dark) { return Appearance::Dark; }
    }
    return Appearance::Dark;
}

bool detectSystemHighContrast() {
    const QVariant portalContrast =
        readPortalSetting(QStringLiteral("org.freedesktop.appearance"), QStringLiteral("contrast"));
    const QVariant gnomeContrast =
        portalContrast.isValid()
            ? QVariant()
            : readPortalSetting(QStringLiteral("org.gnome.desktop.a11y.interface"),
                                QStringLiteral("high-contrast"));
    if (const auto parsed = parsePortalHighContrast(portalContrast, gnomeContrast)) {
        return *parsed;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    if (auto* hints = QGuiApplication::styleHints()) {
        if (const auto* a11y = hints->accessibility()) {
            return a11y->contrastPreference() == Qt::ContrastPreference::HighContrast;
        }
    }
#endif
    return false;
}

std::optional<QRgb> parsePortalAccentColor(const QVariant& raw) {
    const QVariant value =
        raw.canConvert<QDBusVariant>() ? raw.value<QDBusVariant>().variant() : raw;
    if (value.metaType().id() == QMetaType::QColor) {
        const QColor color = value.value<QColor>();
        return color.isValid() ? std::optional<QRgb>(color.rgb()) : std::nullopt;
    }
    if (value.canConvert<QDBusArgument>()) {
        const auto arg = value.value<QDBusArgument>();
        if (arg.currentType() == QDBusArgument::StructureType) {
            double r = -1.0;
            double g = -1.0;
            double b = -1.0;
            arg.beginStructure();
            if (!arg.atEnd()) { arg >> r; }
            if (!arg.atEnd()) { arg >> g; }
            if (!arg.atEnd()) { arg >> b; }
            arg.endStructure();
            return accentFromUnitRgb(r, g, b);
        }
    }
    return std::nullopt;
}

std::optional<QRgb> detectKdePaletteAccent() {
    if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) != nullptr &&
        qEnvironmentVariable("XDG_CURRENT_DESKTOP")
            .contains(QStringLiteral("KDE"), Qt::CaseInsensitive)) {
        const QPalette pal = QGuiApplication::palette();
        if (pal.isBrushSet(QPalette::Active, QPalette::Accent)) {
            const QColor accent = pal.color(QPalette::Accent);
            if (accent.isValid()) { return accent.rgba(); }
        }
    }
    return std::nullopt;
}

std::optional<QRgb> detectSystemAccentColor() {
    const QVariant raw = readPortalSetting(QStringLiteral("org.freedesktop.appearance"),
                                           QStringLiteral("accent-color"));
    if (const auto accent = parsePortalAccentColor(raw)) { return accent; }
    return detectKdePaletteAccent();
}

double detectSystemTextScale() {
    const QVariant portalScale = readPortalSetting(QStringLiteral("org.gnome.desktop.interface"),
                                                   QStringLiteral("text-scaling-factor"));
    const QVariant kdePortalFont =
        portalScale.isValid() ? QVariant()
                              : readPortalSetting(QStringLiteral("org.kde.kdeglobals.General"),
                                                  QStringLiteral("font"));
    if (const auto parsed = parsePortalTextScale(portalScale, kdePortalFont)) { return *parsed; }
    const QString config =
        QStandardPaths::locate(QStandardPaths::GenericConfigLocation, QStringLiteral("kdeglobals"));
    if (!config.isEmpty()) {
        QSettings globals(config, QSettings::IniFormat);
        if (const auto kdeScale =
                parseKdeFontScale(globals.value(QStringLiteral("General/font")).toString())) {
            return *kdeScale;
        }
    }
    return 1.0;
}

QVariant cachedPortalSetting(const QString& ns, const QString& key) {
    ensurePortalCacheProbed();
    const PortalCache& cache = portalCache();
    if (!cache.portalAvailable) { return {}; }
    return cache.values.value(portalCacheKey(ns, key));
}

bool portalDesktopAvailable() {
    ensurePortalCacheProbed();
    return portalCache().portalAvailable;
}

void updateCachedPortalSetting(const QString& ns, const QString& key, const QVariant& value) {
    PortalCache& cache = portalCache();
    cache.probed = true;
    cache.portalAvailable = true;
    cache.values.insert(portalCacheKey(ns, key), normalizePortalValue(ns, key, value));
}

void refreshPortalSettingsAsync(QObject* context, std::function<void()> onDone) {
    ensurePortalCacheProbed();
    PortalCache& cache = portalCache();
    if (!cache.portalAvailable) { return; }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return; }

    if (onDone) {
        cache.pendingCallbacks.push_back(PortalCache::PendingCallback{
            context != nullptr, QPointer<QObject>(context), std::move(onDone)});
    }
    if (cache.refreshInFlight) { return; }

    cache.refreshInFlight = true;
    const std::uint64_t generation = cache.generation;
    const QDBusPendingCall call = bus.asyncCall(makePortalReadAllCall(), /*timeout=*/150);
    auto* watcher = new QDBusPendingCallWatcher(call, QCoreApplication::instance());
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished,
                     [generation](QDBusPendingCallWatcher* finished) {
                         QDBusMessage reply;
                         if (finished != nullptr) {
                             reply = finished->reply();
                             finished->deleteLater();
                         }
                         PortalCache& state = portalCache();
                         if (state.generation != generation) { return; }
                         state.refreshInFlight = false;
                         if (reply.type() == QDBusMessage::ReplyMessage) {
                             state.values = parsePortalReadAllReply(reply);
                         }
                         auto callbacks = std::move(state.pendingCallbacks);
                         state.pendingCallbacks.clear();
                         for (const auto& entry : callbacks) {
                             if ((!entry.hasContext || entry.context != nullptr) &&
                                 entry.callback) {
                                 entry.callback();
                             }
                         }
                     });
}

void invalidatePortalSettingsCache() {
    PortalCache& cache = portalCache();
    ++cache.generation;
    cache.probed = false;
    cache.portalAvailable = false;
    cache.refreshInFlight = false;
    cache.values.clear();
    cache.pendingCallbacks.clear();
}

QString hex(QRgb c) {
    return QStringLiteral("#%1%2%3")
        .arg(qRed(c), 2, 16, QLatin1Char('0'))
        .arg(qGreen(c), 2, 16, QLatin1Char('0'))
        .arg(qBlue(c), 2, 16, QLatin1Char('0'));
}

} // namespace dish::ui
