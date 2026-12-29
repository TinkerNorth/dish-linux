// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/QmlEntryPoint.h"

#include "app/AppModel.h"
#include "qml/AppLibraryModel.h"
#include "qml/AppViewModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/PlayUiController.h"
#include "qml/ScreenVideoItem.h"
#include "qml/SlotListModel.h"
#include "qml/chrome/ForeignTypes.h"
#include "qml/chrome/ThemeBridge.h"
#include "qml/chrome/TokensBridge.h"
#include "source/screen/AppArtCache.h"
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
#include <QQuickAsyncImageProvider>
#include <QQuickImageProvider>
#include <QQuickImageResponse>
#include <QQuickStyle>
#include <QQuickTextureFactory>
#include <QQuickWindow>
#include <QRect>
#include <QRegularExpression>
#include <QRunnable>
#include <QScreen>
#include <QSvgRenderer>
#include <QThreadPool>
#include <QWindow>
#include <QtQml/QQmlExtensionPlugin>
#include <qqml.h>

#include <atomic>
#include <memory>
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

// Non-blocking QQuickAsyncImageProvider backed by mutex-protected AppArtCache
// (RAM QCache + disk cache in $XDG_CACHE_HOME/com.tinkernorth.Dish/art/).
// Decodes scaled images off the GUI and SceneGraph threads via QThreadPool and
// handles revisioned URLs (`image://dishart/<connId>/<appId>/<variant>?v=<rev>`).
class AsyncAppArtResponse final : public QQuickImageResponse {
  public:
    AsyncAppArtResponse(std::shared_ptr<dish::source::screen::AppArtCache> cache,
                        const QString& requestId, const QSize& requestedSize)
        : state_(
              std::make_shared<ResponseState>(this, std::move(cache), requestId, requestedSize)) {
        // Defer launching the thread-pool task onto this response's event loop
        // so finished() can NEVER fire before requestImageResponse() returns.
        QMetaObject::invokeMethod(
            this,
            [state = state_]() {
                if (state->cancelled.load(std::memory_order_acquire)) {
                    state->deliverFinished();
                    return;
                }
                auto* job = new LoadTask(state);
                job->setAutoDelete(true);
                QThreadPool::globalInstance()->start(job);
            },
            Qt::QueuedConnection);
    }

    ~AsyncAppArtResponse() override {
        state_->cancelled.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->owner = nullptr;
    }

    QQuickTextureFactory* textureFactory() const override {
        QImage img;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            img = state_->image;
        }
        return img.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(img);
    }

    void cancel() override { state_->cancelled.store(true, std::memory_order_release); }

  private:
    struct ResponseState final : std::enable_shared_from_this<ResponseState> {
        ResponseState(AsyncAppArtResponse* o, std::shared_ptr<dish::source::screen::AppArtCache> c,
                      QString id, QSize sz)
            : owner(o), cache(std::move(c)), requestId(std::move(id)), requestedSize(sz) {}

        void deliverFinished() {
            std::lock_guard<std::mutex> lock(mutex);
            if (owner == nullptr) { return; }
            auto self = shared_from_this();
            QMetaObject::invokeMethod(
                owner,
                [self = std::move(self)]() {
                    AsyncAppArtResponse* liveOwner = nullptr;
                    {
                        std::lock_guard<std::mutex> innerLock(self->mutex);
                        liveOwner = self->owner;
                    }
                    if (liveOwner != nullptr) { Q_EMIT liveOwner->finished(); }
                },
                Qt::QueuedConnection);
        }

        mutable std::mutex mutex;
        AsyncAppArtResponse* owner = nullptr; // Guarded by mutex; nulled in ~AsyncAppArtResponse()
        std::shared_ptr<dish::source::screen::AppArtCache> cache;
        QString requestId;
        QSize requestedSize;
        QImage image; // Guarded by mutex
        std::atomic<bool> cancelled{false};
    };

    class LoadTask final : public QRunnable {
      public:
        explicit LoadTask(std::shared_ptr<ResponseState> state) : state_(std::move(state)) {}

        void run() override {
            if (!state_->cancelled.load(std::memory_order_acquire) && state_->cache != nullptr) {
                const auto parsed =
                    dish::source::screen::AppArtCache::parseRequestId(state_->requestId);
                if (parsed.valid) {
                    QImage decoded = state_->cache->loadImage(
                        parsed.connectionId, parsed.appId, parsed.variant, state_->requestedSize);
                    if (!state_->cancelled.load(std::memory_order_acquire)) {
                        std::lock_guard<std::mutex> lock(state_->mutex);
                        state_->image = std::move(decoded);
                    }
                }
            }
            state_->deliverFinished();
        }

      private:
        std::shared_ptr<ResponseState> state_;
    };

    std::shared_ptr<ResponseState> state_;
};

class AppArtImageProvider final : public QQuickAsyncImageProvider {
  public:
    explicit AppArtImageProvider(std::shared_ptr<dish::source::screen::AppArtCache> cache)
        : cache_(std::move(cache)) {}

    QQuickImageResponse* requestImageResponse(const QString& id,
                                              const QSize& requestedSize) override {
        return new AsyncAppArtResponse(cache_, id, requestedSize);
    }

  private:
    std::shared_ptr<dish::source::screen::AppArtCache> cache_;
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
    qmlRegisterUncreatableType<dish::qml::AppLibraryModel>(
        "Dish.Chrome", 1, 0, "AppLibraryModel",
        QStringLiteral("AppLibraryModel is owned by AppViewModel"));
    qmlRegisterUncreatableType<dish::qml::PlayUiController>(
        "Dish.Chrome", 1, 0, "PlayUiController",
        QStringLiteral("PlayUiController is owned by AppViewModel"));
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
// link-time optimization strips the generated QQmlModuleRegistration initializer. Stack-allocated
// inside runQmlApp() after appVm and before engine so they outlive the engine and die cleanly
// before appVm/model (H4); CppOwnership so QML never deletes them.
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
// (D-80 Law 5). Connected with &appVm as receiver (never qApp) so signals auto-disconnect when
// runQmlApp() exits (H4).
void wireThemeRefresh(QQmlApplicationEngine& engine, dish::AppModel& model,
                      dish::qml::AppViewModel& appVm, dish::chrome::ThemeBridge& themeBridge) {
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
    // Every kit control is custom-painted from Theme tokens, so the platform styles would only
    // fight them.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // Closing the window is allowed to mean "keep streaming", so the process must outlive it.
    // Main.qml's approveClose() is the one real quit path.
    QGuiApplication::setQuitOnLastWindowClosed(false);

    registerListModelTypes();
    if (auto* screen = model.multiStream()) {
        dish::qml::ScreenVideoItem::setSharedExchange(screen->frameExchange());
        screen->media().setFrameWakeCallback(
            [] { dish::qml::ScreenVideoItem::notifyActiveItems(); });
    }
    const auto resetMediaHooks = makeScopedExit([&model]() noexcept {
        if (auto* screen = model.multiStream()) { screen->media().setFrameWakeCallback({}); }
        dish::qml::ScreenVideoItem::setSharedExchange(nullptr);
    });

    // Declared before bridges and engine so appVm outlives both (H4).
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
        &appVm, &dish::qml::AppViewModel::uiScaleChanged, &tokensBridge,
        [&appVm, &tokensBridge]() { tokensBridge.setUiScaleOverride(appVm.uiScale()); });

    // DESK-EDGE-17 / DIV-LIN-05: pre-request 10-bit PQ surface format BEFORE
    // QPlatformWindow creation so live HDR10 <-> SDR toggles switch color
    // metadata strictly in-place without ever recreating the native window.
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
    // A false return falls through to App.errorMessage (the QML toast channel).
    appVm.setExternalOpenSink([](const QString& url) { return dish::ui::openExternalUrl(url); });

    engine.loadFromModule(QStringLiteral("Dish.Chrome"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty()) { return 1; }

    return QGuiApplication::exec();
}

} // namespace dish::qml
