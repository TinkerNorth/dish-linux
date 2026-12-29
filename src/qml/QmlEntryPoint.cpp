// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/QmlEntryPoint.h"

#include "UI/Theme.h"
#include "UI/common/ExternalLink.h"
#include "app/AppModel.h"
#include "qml/AppLibraryModel.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/AppViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/ImageProviders.h"
#include "qml/PlayInputViewModel.h"
#include "qml/PlayOverlayController.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayViewModel.h"
#include "qml/ScreenVideoItem.h"
#include "qml/SettingsViewModel.h"
#include "qml/SlotListModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"
#include "qml/chrome/ForeignTypes.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/system/SingleInstance.h"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRect>
#include <QScreen>
#include <QWindow>
#include <QtQml/QQmlExtensionPlugin>
#include <qqml.h>

#include <utility>

Q_IMPORT_QML_PLUGIN(DishKitFacePlugin)

namespace dish::qml {

namespace {

void registerQmlTypes() {
    qmlRegisterUncreatableType<SlotListModel>(
        "Dish.Chrome", 1, 0, "SlotListModel",
        QStringLiteral("SlotListModel is owned by ControllersViewModel"));
    qmlRegisterUncreatableType<ConnectionListModel>(
        "Dish.Chrome", 1, 0, "ConnectionListModel",
        QStringLiteral("ConnectionListModel is owned by ConnectionsViewModel"));
    qmlRegisterUncreatableType<AppLibraryModel>(
        "Dish.Chrome", 1, 0, "AppLibraryModel",
        QStringLiteral("AppLibraryModel is owned by AppLibraryViewModel"));
    qmlRegisterUncreatableType<ConnectionsViewModel>(
        "Dish.Chrome", 1, 0, "ConnectionsViewModel",
        QStringLiteral("ConnectionsViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<ControllersViewModel>(
        "Dish.Chrome", 1, 0, "ControllersViewModel",
        QStringLiteral("ControllersViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<BindingSetupViewModel>(
        "Dish.Chrome", 1, 0, "BindingSetupViewModel",
        QStringLiteral("BindingSetupViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<ApplyBindingViewModel>(
        "Dish.Chrome", 1, 0, "ApplyBindingViewModel",
        QStringLiteral("ApplyBindingViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<SettingsViewModel>(
        "Dish.Chrome", 1, 0, "SettingsViewModel",
        QStringLiteral("SettingsViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<StreamSettingsViewModel>(
        "Dish.Chrome", 1, 0, "StreamSettingsViewModel",
        QStringLiteral("StreamSettingsViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<AppLibraryViewModel>(
        "Dish.Chrome", 1, 0, "AppLibraryViewModel",
        QStringLiteral("AppLibraryViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<PlayViewModel>(
        "Dish.Chrome", 1, 0, "PlayViewModel",
        QStringLiteral("PlayViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<PlayTelemetryModel>(
        "Dish.Chrome", 1, 0, "PlayTelemetryModel",
        QStringLiteral("PlayTelemetryModel is owned by PlayViewModel"));
    qmlRegisterUncreatableType<PlayOverlayController>(
        "Dish.Chrome", 1, 0, "PlayOverlayController",
        QStringLiteral("PlayOverlayController is owned by PlayViewModel"));
    qmlRegisterUncreatableType<PlayInputViewModel>(
        "Dish.Chrome", 1, 0, "PlayInputViewModel",
        QStringLiteral("PlayInputViewModel is owned by PlayViewModel"));
    qmlRegisterUncreatableType<DiagnosticsViewModel>(
        "Dish.Chrome", 1, 0, "DiagnosticsViewModel",
        QStringLiteral("DiagnosticsViewModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<UpdateViewModel>(
        "Dish.Chrome", 1, 0, "UpdateViewModel",
        QStringLiteral("UpdateViewModel is owned by AppViewModel"));
    qmlRegisterType<ScreenVideoItem>("Dish.Chrome", 1, 0, "ScreenVideoItem");
}

void resolveStartupAppearance(dish::AppModel& model) {
    const auto mode = model.themeStore()->mode();
    const auto appearance = mode == dish::source::ThemeMode::Light ? dish::ui::Appearance::Light
                            : mode == dish::source::ThemeMode::Dark
                                ? dish::ui::Appearance::Dark
                                : dish::ui::detectSystemAppearance();
    dish::ui::setActiveAppearance(appearance, dish::ui::detectSystemHighContrast());
}

void registerChromeSingletons(dish::chrome::ThemeBridge& themeBridge,
                              dish::chrome::TokensBridge& tokensBridge) {
    QQmlEngine::setObjectOwnership(&themeBridge, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(&tokensBridge, QQmlEngine::CppOwnership);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Theme", &themeBridge);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "Tokens", &tokensBridge);
}

template <typename Fn> class ScopedExit {
  public:
    explicit ScopedExit(Fn fn) : fn_(std::move(fn)) {}
    ~ScopedExit() { fn_(); }

    ScopedExit(const ScopedExit&) = delete;
    ScopedExit& operator=(const ScopedExit&) = delete;

  private:
    Fn fn_;
};

template <typename Fn> ScopedExit<Fn> makeScopedExit(Fn fn) {
    return ScopedExit<Fn>(std::move(fn));
}

void registerAppSingleton(AppViewModel& appVm) {
    QQmlEngine::setObjectOwnership(&appVm, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.connections(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.connections()->connectionModel(),
                                   QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.controllers(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.controllers()->slotModel(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.controllers()->bindingModel(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.setup(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.apply(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.settings(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.streamSettings(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.library(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.library()->appLibraryModel(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.library()->appLaunchersModel(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.play(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.play()->telemetry(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.play()->overlay(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.play()->input(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.diagnostics(), QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(appVm.updates(), QQmlEngine::CppOwnership);
    dish::chrome::AppViewModelForeign::setInstance(&appVm);
    qmlRegisterSingletonInstance("Dish.Chrome", 1, 0, "App", &appVm);
}

void wireThemeRefresh(QQmlApplicationEngine& engine, dish::AppModel& model, AppViewModel& appVm,
                      dish::chrome::ThemeBridge& themeBridge) {
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreated, &appVm,
        [&appVm, &themeBridge](QObject* obj, const QUrl&) {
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
            themeBridge.refresh();
        },
        Qt::DirectConnection);
    appVm.setThemeAppliedSink([&themeBridge](bool) { themeBridge.refresh(); });
    QObject::connect(&themeBridge, &dish::chrome::ThemeBridge::systemAppearanceChanged, &appVm,
                     [&model, &themeBridge]() {
                         if (model.themeStore()->mode() == dish::source::ThemeMode::System) {
                             if (const auto pushed = themeBridge.lastSystemAppearance()) {
                                 dish::ui::setActiveAppearance(*pushed,
                                                               dish::ui::activeHighContrast());
                             } else {
                                 resolveStartupAppearance(model);
                             }
                             themeBridge.refresh();
                         }
                     });
}

} // namespace

int runQmlApp(dish::AppModel& model, const QmlLaunchOptions& options) {
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QGuiApplication::setQuitOnLastWindowClosed(false);

    registerQmlTypes();
    if (auto* screen = model.multiStream()) {
        ScreenVideoItem::setSharedExchange(screen->frameExchange());
        screen->media().setFrameWakeCallback([] { ScreenVideoItem::notifyActiveItems(); });
    }
    const auto resetMediaHooks = makeScopedExit([&model]() noexcept {
        if (auto* screen = model.multiStream()) { screen->media().setFrameWakeCallback({}); }
        ScreenVideoItem::setSharedExchange(nullptr);
    });

    AppViewModel appVm(&model);
    appVm.setStartInBackground(options.startInBackground);
    appVm.setCliHandheldMode(options.handheldMode);
    if (options.initialDeepLink.has_value()) { appVm.setInitialDeepLink(*options.initialDeepLink); }
    if (options.singleInstance != nullptr) {
        QObject::connect(options.singleInstance, &dish::source::SingleInstance::activateRequested,
                         &appVm, &AppViewModel::dispatchActivate);
        QObject::connect(options.singleInstance, &dish::source::SingleInstance::openUriRequested,
                         &appVm, &AppViewModel::dispatchDeepLinkUri);
        QObject::connect(options.singleInstance,
                         &dish::source::SingleInstance::activateActionRequested, &appVm,
                         &AppViewModel::dispatchDesktopAction);
    }

    resolveStartupAppearance(model);
    dish::chrome::ThemeBridge themeBridge;
    dish::chrome::TokensBridge tokensBridge;
    registerChromeSingletons(themeBridge, tokensBridge);
    registerAppSingleton(appVm);
    const auto resetAppHooks = makeScopedExit([&appVm]() {
        appVm.setThemeAppliedSink({});
        appVm.setExternalOpenSink({});
        dish::chrome::AppViewModelForeign::setInstance(nullptr);
    });
    tokensBridge.setUiScaleOverride(appVm.uiScale());
    QObject::connect(
        &appVm, &AppViewModel::uiScaleChanged, &tokensBridge,
        [&appVm, &tokensBridge]() { tokensBridge.setUiScaleOverride(appVm.uiScale()); });

    {
        const auto quick = model.multiStream() != nullptr
                               ? model.multiStream()->settings().quickSettings()
                               : dish::screen::StreamQuickSettings{};
        const bool wantHdr = quick.hdr != dish::screen::HdrPreference::Off;
        const bool allowTearing = quick.pacing == dish::screen::FramePacingMode::LowestLatency;
        if (appVm.singleWindowPlay() || wantHdr) {
            dish::source::screen::configureDefaultSingleWindowFormat(wantHdr, allowTearing);
        }
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("brand"), new BrandGlyphImageProvider);
    auto artCache = model.multiStream() != nullptr ? model.multiStream()->artCache() : nullptr;
    engine.addImageProvider(QStringLiteral("dishart"),
                            new AppArtImageProvider(std::move(artCache)));
    wireThemeRefresh(engine, model, appVm, themeBridge);
    appVm.setExternalOpenSink([](const QString& url) { return dish::ui::openExternalUrl(url); });

    engine.loadFromModule(QStringLiteral("Dish.Chrome"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) { return 1; }

    return QGuiApplication::exec();
}

} // namespace dish::qml
