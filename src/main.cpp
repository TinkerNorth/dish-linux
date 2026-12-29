// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "app/AppModel.h"
#include "UI/CrashHandler.h"
#include "UI/DesktopShellCopy.h"
#include "UI/DishTokens.h"
#include "UI/Theme.h"
#include "Util/Localization.h"
#include "Util/UnixSignalWatcher.h"
#include "core/reducer/DeepLink.h"
#include "architecture/TrackedMutex.h"
#include "qml/QmlEntryPoint.h"
#include "source/system/SingleInstance.h"

#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QLocale>
#include <QString>
#include <QTranslator>

#include <sodium.h>

#include <csignal>
#include <iostream>
#include <string>
#include <vector>

namespace {

// What Qt keys the settings store and the per-user data directory on, and the desktop file the
// compositor matches the window to. Set before anything reads a QSettings, or the first reader
// creates the store under a different name.
void applyApplicationIdentity() {
    QCoreApplication::setOrganizationName(QStringLiteral("TinkerNorth"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("tinkernorth.com"));
    QCoreApplication::setApplicationName(QStringLiteral("Dish"));
    QGuiApplication::setDesktopFileName(QStringLiteral("com.tinkernorth.Dish"));
}

// loadCatalog walks QLocale::uiLanguages(), so the desktop's preferred UI language wins over the
// regional format setting - two settings that routinely disagree. English is a real catalogue
// rather than the untranslated fallback, because %n plural forms have to come from somewhere and a
// source string can only carry one of them.
//
// The `static` is QCoreApplication's to demand: it holds the translator by pointer for as long as
// it lives, so the translator has to outlive the call that installs it.
void installUiTranslator() {
    static QTranslator translator;
    if (dish::i18n::loadCatalog(translator, QLocale::system())) {
        QCoreApplication::installTranslator(&translator);
    }
}

// The icon and the font ladder.
void applyUiAppearance(QGuiApplication& app) {
    // Wayland takes the window icon from the .desktop file, but X11 and the Alt-Tab switchers on
    // several compositors still read the window's own.
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/dish.svg")));

    // Follow the desktop's UI font (D-0, D-76) rather than shipping a bundled face.
    QFont uiFont = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    uiFont.setPixelSize(DishTokens::Text::body.size);
    app.setFont(uiFont);
}

QString readActivationToken() {
    QString token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
    if (token.isEmpty()) { token = qEnvironmentVariable("DESKTOP_STARTUP_ID"); }
    return token;
}

} // namespace

int main(int argc, char* argv[]) {
    // FIRST, before any other subsystem can fault, so a crash still leaves a backtrace behind.
    dish::crash::install();
    dish::thread::setThreadRole(dish::thread::ThreadRole::Gui);

    if (sodium_init() < 0) {
        // Before any logger exists, so stderr is the only channel; the exit code is the report.
        std::cerr << "dish: libsodium initialisation failed\n";
        return 1;
    }

    // Parse CLI and read Wayland/X11 activation token before any threads exist.
    std::vector<std::string> rawArgs;
    rawArgs.reserve(argc > 0 ? static_cast<std::size_t>(argc) : 0u);
    for (int i = 0; i < argc; ++i) { rawArgs.emplace_back(argv[i] != nullptr ? argv[i] : ""); }
    const dish::reducer::LaunchOptions launch = dish::reducer::parseLaunchArgs(rawArgs);
    const QString activationToken = readActivationToken();

    // QGuiApplication, not QApplication: no QWidget is ever constructed, so the widgets module
    // stays out of the process.
    QGuiApplication app(argc, argv);
    applyApplicationIdentity();

    // Single-instance check BEFORE AppModel construction/start so a secondary
    // launch forwards activation or dish:// URI and exits cleanly while still
    // single-threaded (no SDL/hidraw/ENet workers spawned).
    dish::source::SingleInstance singleInstance;
    const auto role =
        singleInstance.acquireOrForward(QString::fromStdString(launch.rawUri), activationToken);
    if (role == dish::source::SingleInstanceRole::ForwardedToPrimary) { return 0; }

    installUiTranslator();
    dish::util::setCopyResolver(&dish::ui::DesktopShellCopy::resolveCopy);
    applyUiAppearance(app);

    // Logout and shutdown arrive as SIGTERM, whose default disposition kills the process where it
    // stands: ~AppModel never runs, so the input thread is not stopped and QSettings never flushes
    // what the session changed. Quit the loop instead and let main unwind normally. The watcher is
    // held in main's own scope, which is its lifetime.
    const auto quitSignals = dish::util::installSignalWatcher({SIGINT, SIGTERM, SIGHUP});
    if (quitSignals) {
        QObject::connect(quitSignals.get(), &dish::util::UnixSignalWatcher::signalled, &app,
                         [](int) { QCoreApplication::quit(); });
    }

    // runQmlApp owns the engine and exposes the model to QML as the `App` singleton.
    dish::AppModel::PlatformHooks hooks;
    hooks.detectSystemAppearance = [] { return dish::ui::detectSystemAppearance(); };
    hooks.applyAppearance = [](dish::ui::Appearance appearance) {
        dish::ui::setActiveAppearance(appearance);
    };
    hooks.backgroundCopy = dish::composer::BackgroundCopy{
        dish::ui::DesktopShellCopy::backgroundAutostartReason,
        dish::ui::DesktopShellCopy::backgroundPortalStatus,
        dish::ui::DesktopShellCopy::backgroundStillRunningNotice,
    };
    dish::AppModel model(nullptr, std::move(hooks));
    model.start();
    dish::qml::QmlLaunchOptions qmlLaunch;
    qmlLaunch.startInBackground = launch.startInBackground;
    qmlLaunch.handheldMode = launch.handheldMode;
    qmlLaunch.initialDeepLink = launch.deepLink;
    qmlLaunch.singleInstance = &singleInstance;
    return dish::qml::runQmlApp(model, qmlLaunch);
}
