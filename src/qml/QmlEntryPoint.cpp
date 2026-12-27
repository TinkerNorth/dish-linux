// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/QmlEntryPoint.h"

#include "AppModel.h"
#include "qml/AppViewModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/ScreenVideoItem.h"
#include "qml/SlotListModel.h"
#include "qml/chrome/ForeignTypes.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/system/SingleInstance.h"
#include "UI/common/ExternalLink.h"

#include "UI/Theme.h"

#include <QByteArray>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickImageProvider>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRect>
#include <QRegularExpression>
#include <QScreen>
#include <QSvgRenderer>
#include <QWindow>
#include <QtQml/QQmlExtensionPlugin>
#include <qqml.h>

#include <mutex>

Q_IMPORT_QML_PLUGIN(DishKitFacePlugin)

namespace dish::qml {

namespace {

class BrandGlyphImageProvider final : public QQuickImageProvider {
  public:
    BrandGlyphImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        const qsizetype slash = id.indexOf(QLatin1Char('/'));
        const QString asset = slash >= 0 ? id.left(slash) : id;
        const QString hex = slash >= 0 ? id.mid(slash + 1) : QString();
        static const QRegularExpression kSafeAsset(QStringLiteral("^[a-z0-9-]+$"));
        if (!kSafeAsset.match(asset).hasMatch()) { return {}; }

        const QString cacheKey = QStringLiteral("%1/%2/%3x%4")
                                     .arg(asset, hex)
                                     .arg(requestedSize.width())
                                     .arg(requestedSize.height());
        QByteArray svgBytes;
        {
            std::lock_guard<std::mutex> lock(cacheMtx_);
            if (const auto imgIt = renderedCache_.constFind(cacheKey);
                imgIt != renderedCache_.constEnd()) {
                if (size != nullptr) { *size = imgIt->size(); }
                return *imgIt;
            }
            if (const auto svgIt = svgCache_.constFind(asset); svgIt != svgCache_.constEnd()) {
                svgBytes = *svgIt;
            }
        }

        if (svgBytes.isEmpty()) {
            QFile file(QStringLiteral(":/brand/") + asset + QStringLiteral(".svg"));
            if (!file.open(QIODevice::ReadOnly)) { return {}; }
            svgBytes = file.readAll();
            if (svgBytes.isEmpty()) { return {}; }
            std::lock_guard<std::mutex> lock(cacheMtx_);
            svgCache_.insert(asset, svgBytes);
        }

        QSvgRenderer renderer(svgBytes);
        if (!renderer.isValid()) { return {}; }

        QSize target = requestedSize.isValid() && !requestedSize.isEmpty() ? requestedSize
                                                                           : renderer.defaultSize();
        if (target.isEmpty()) { target = QSize(32, 32); }
        if (size != nullptr) { *size = target; }

        QImage img(target, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter painter(&img);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        renderer.render(&painter, QRectF(QPointF(0.0, 0.0), QSizeF(target)));
        if (!hex.isEmpty()) {
            const QColor tint(QStringLiteral("#") + hex);
            if (tint.isValid()) {
                painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
                painter.fillRect(img.rect(), tint);
            }
        }
        painter.end();

        {
            std::lock_guard<std::mutex> lock(cacheMtx_);
            constexpr qsizetype kMaxRenderedEntries = 256;
            if (renderedCache_.size() >= kMaxRenderedEntries) { renderedCache_.clear(); }
            renderedCache_.insert(cacheKey, img);
        }
        return img;
    }

  private:
    std::mutex cacheMtx_;
    QHash<QString, QByteArray> svgCache_;
    QHash<QString, QImage> renderedCache_;
};

// Serves cached offline box art fetched from Satellite (/api/screen/apps/{id}/art)
// or Moonlight (/appasset?appid=<id>) via `image://dishart/<connId>/<appId>`.
class AppArtImageProvider final : public QQuickImageProvider {
  public:
    explicit AppArtImageProvider(dish::source::screen::ScreenSessionManager* screen)
        : QQuickImageProvider(QQuickImageProvider::Image), screen_(screen) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        if (screen_ == nullptr) { return {}; }
        const qsizetype slash = id.indexOf(QLatin1Char('/'));
        if (slash <= 0 || slash + 1 >= id.size()) { return {}; }
        const QString connId = id.left(slash);
        const QString appId = id.mid(slash + 1);
        const QByteArray bytes = screen_->cachedAppArt(connId, appId);
        if (bytes.isEmpty()) { return {}; }
        QImage img;
        if (!img.loadFromData(bytes)) { return {}; }
        if (requestedSize.isValid() && !requestedSize.isEmpty()) {
            img =
                img.scaled(requestedSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        }
        if (size != nullptr) { *size = img.size(); }
        return img;
    }

  private:
    dish::source::screen::ScreenSessionManager* screen_ = nullptr;
};

// Uncreatable: instances are only ever vended through App.slotModel / App.connectionModel, but QML
// must be able to name the type in a delegate. By instance for the same LTO reason the singletons
// below are; the matching QML_FOREIGN declarations in ForeignTypes.h are what put the two names
// into the module's qmltypes for qmllint.
void registerListModelTypes() {
    qmlRegisterUncreatableType<dish::qml::SlotListModel>(
        "Dish.Chrome", 1, 0, "SlotListModel",
        QStringLiteral("SlotListModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::ConnectionListModel>(
        "Dish.Chrome", 1, 0, "ConnectionListModel",
        QStringLiteral("ConnectionListModel is owned by AppViewModel"));
    qmlRegisterType<dish::qml::ScreenVideoItem>("Dish.Chrome", 1, 0, "ScreenVideoItem");
}

// model.start() already ran the ThemeController; re-resolving here unconditionally (idempotent)
// makes the active palette provably match the stored mode before the Theme singleton is first
// read.
void resolveStartupAppearance(dish::AppModel& model) {
    const auto mode = model.themeStore()->mode();
    const auto appearance = mode == dish::source::ThemeMode::Light ? dish::ui::Appearance::Light
                            : mode == dish::source::ThemeMode::Dark
                                ? dish::ui::Appearance::Dark
                                : dish::ui::detectSystemAppearance();
    dish::ui::setActiveAppearance(appearance, dish::ui::detectSystemHighContrast());
}

// Registered BY INSTANCE rather than via QML_SINGLETON so the names reach the engine even when
// link-time optimization strips the generated QQmlModuleRegistration initializer. Parented to qApp
// so they outlive the engine; CppOwnership so QML never deletes them. Returns the theme bridge,
// the one the window wiring below needs again.
struct ChromeBridges {
    dish::chrome::ThemeBridge* theme = nullptr;
    dish::chrome::TokensBridge* tokens = nullptr;
};

ChromeBridges registerChromeSingletons() {
    auto* themeBridge = new dish::chrome::ThemeBridge(qApp);
    auto* tokensBridge = new dish::chrome::TokensBridge(qApp);
    QQmlEngine::setObjectOwnership(themeBridge, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(tokensBridge, QQmlEngine::CppOwnership);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Theme", themeBridge);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Tokens", tokensBridge);
    return {themeBridge, tokensBridge};
}

// `App` is a module singleton, not a context property: a context property is invisible to qmllint,
// so every `App.x` in the QML read as an unqualified access and the whole category had to be
// downgraded. It is registered by instance like the two above, and ForeignTypes.h declares the
// same name declaratively so it reaches the qmltypes; that declaration vends THIS object too, so
// the two registrations cannot disagree. The caller's appVm outlives the engine, and CppOwnership
// keeps QML from ever deleting a stack object.
void registerAppSingleton(dish::qml::AppViewModel& appVm) {
    QQmlEngine::setObjectOwnership(&appVm, QQmlEngine::CppOwnership);
    dish::chrome::AppViewModelForeign::setInstance(&appVm);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "App", &appVm);
}

// Any binding that evaluated before the palette settled re-reads once the window exists, and again
// on every later theme change. Also clamps launch size to available screen geometry minus 24 px
// (D-80 Law 5).
void wireThemeRefresh(QQmlApplicationEngine& engine, dish::AppModel& model,
                      dish::qml::AppViewModel& appVm, dish::chrome::ThemeBridge* themeBridge) {
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreated, qApp,
        [&appVm, themeBridge](QObject* obj, const QUrl&) {
            auto* window = qobject_cast<QQuickWindow*>(obj);
            if (window == nullptr) { return; }
            if (appVm.insideGamescope() || appVm.handheldMode()) {
                window->setVisibility(QWindow::FullScreen);
            } else {
                QScreen* screen = window->screen();
                if (screen == nullptr) { screen = QGuiApplication::primaryScreen(); }
                if (screen != nullptr) {
                    const QRect avail = screen->availableGeometry();
                    const dish::ui::WindowSize launch = dish::ui::clampedRestoredWindowSize(
                        appVm.windowWidth(), appVm.windowHeight(), avail.width(), avail.height());
                    window->setWidth(launch.width);
                    window->setHeight(launch.height);
                }
                if (appVm.windowMaximized() && window->isVisible()) {
                    window->setVisibility(QWindow::Maximized);
                }
            }
            if (themeBridge != nullptr) { themeBridge->refresh(); }
        },
        Qt::DirectConnection);
    appVm.setThemeAppliedSink([themeBridge](bool) {
        if (themeBridge != nullptr) { themeBridge->refresh(); }
    });
    if (themeBridge != nullptr) {
        QObject::connect(themeBridge, &dish::chrome::ThemeBridge::systemAppearanceChanged, qApp,
                         [&model, themeBridge]() {
                             if (model.themeStore()->mode() == dish::source::ThemeMode::System) {
                                 if (const auto pushed = themeBridge->lastSystemAppearance()) {
                                     dish::ui::setActiveAppearance(*pushed,
                                                                   dish::ui::activeHighContrast());
                                 } else {
                                     resolveStartupAppearance(model);
                                 }
                                 themeBridge->refresh();
                             }
                         });
    }
}

} // namespace

int runQmlApp(dish::AppModel& model, const QmlLaunchOptions& options) {
    // Every kit control is custom-painted from Theme tokens, so the platform styles would only
    // fight them.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // Closing the window is allowed to mean "keep streaming", so the process must outlive it.
    // Main.qml's approveClose() is the one real quit path.
    QGuiApplication::setQuitOnLastWindowClosed(false);

    registerListModelTypes();
    if (auto* screen = model.screenManager()) {
        dish::qml::ScreenVideoItem::setSharedExchange(screen->frameExchange());
        screen->setFrameWakeCallback([] { dish::qml::ScreenVideoItem::notifyActiveItems(); });
    }

    // Declared before the engine so it outlives it.
    dish::qml::AppViewModel appVm(&model);
    appVm.setStartInBackground(options.startInBackground);
    appVm.setCliHandheldMode(options.handheldMode);
    if (options.initialDeepLink.has_value()) { appVm.setInitialDeepLink(*options.initialDeepLink); }
    if (options.singleInstance != nullptr) {
        QObject::connect(options.singleInstance, &dish::source::SingleInstance::activateRequested,
                         &appVm, &dish::qml::AppViewModel::dispatchActivate);
        QObject::connect(options.singleInstance, &dish::source::SingleInstance::openUriRequested,
                         &appVm, &dish::qml::AppViewModel::dispatchDeepLinkUri);
        QObject::connect(options.singleInstance,
                         &dish::source::SingleInstance::activateActionRequested, &appVm,
                         &dish::qml::AppViewModel::dispatchDesktopAction);
    }

    resolveStartupAppearance(model);
    auto bridges = registerChromeSingletons();
    registerAppSingleton(appVm);
    if (bridges.tokens != nullptr) {
        bridges.tokens->setUiScaleOverride(appVm.uiScale());
        QObject::connect(
            &appVm, &dish::qml::AppViewModel::uiScaleChanged, bridges.tokens,
            [&appVm, tokens = bridges.tokens]() { tokens->setUiScaleOverride(appVm.uiScale()); });
    }

    // Configure default QSurfaceFormat BEFORE Main.qml constructs its
    // single-window QPlatformWindow (Gamescope / Handheld Mode) so 10-bit PQ
    // HDR10 and swapInterval reach the native surface on first creation.
    if (appVm.singleWindowPlay()) {
        const auto quick = model.screenManager() != nullptr ? model.screenManager()->quickSettings()
                                                            : dish::screen::StreamQuickSettings{};
        const bool wantHdr = quick.hdr != dish::screen::HdrPreference::Off;
        const bool allowTearing = quick.pacing == dish::screen::FramePacingMode::LowestLatency;
        dish::source::screen::configureDefaultSingleWindowFormat(wantHdr, allowTearing);
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("brand"), new BrandGlyphImageProvider);
    engine.addImageProvider(QStringLiteral("dishart"),
                            new AppArtImageProvider(model.screenManager()));
    wireThemeRefresh(engine, model, appVm, bridges.theme);
    // A false return falls through to App.errorMessage (the QML toast channel).
    appVm.setExternalOpenSink([](const QString& url) { return dish::ui::openExternalUrl(url); });

    engine.loadFromModule(QStringLiteral("Dish.Chrome"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) { return 1; }

    return QGuiApplication::exec();
}

} // namespace dish::qml
