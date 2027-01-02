// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticProcess.cpp from the inside: every static object and every test stays in its own
// process folder and never touches the developer's HOME, XDG_*, D-Bus session, or Sentry DSN.

#include "HermeticProcess.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStandardPaths>
#include <QString>

#include <pwd.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Stands for a QSettings or a store at namespace scope in any test file: made before main, and
// gone after it.
struct StaticObject {
    const bool madeIsolated = dish::test::hermeticProcessReady();
    const fs::path rootAtConstruction = dish::test::hermeticProcessRoot();
    ~StaticObject() {
        if (dish::test::hermeticProcessReady() &&
            dish::test::hermeticProcessRoot() == rootAtConstruction) {
            return;
        }
        std::fputs("a static object outlived HermeticProcess\n", stderr);
        std::_Exit(EXIT_FAILURE);
    }
};
const StaticObject kStaticObject;

fs::path folderOf(const std::string& whom) {
    const fs::path folder =
        fs::temp_directory_path() / ("dish-tests-" + whom + std::to_string(::getpid()));
    fs::create_directories(folder / "home");
    return folder;
}

} // namespace

TEST_CASE("A static object in a test file sees the private hermetic folder", "[hermetic]") {
    CHECK(kStaticObject.madeIsolated);
    CHECK_FALSE(kStaticObject.rootAtConstruction.empty());
    CHECK(fs::exists(kStaticObject.rootAtConstruction));
}

TEST_CASE("What the code under test saves lands inside the hermetic folder", "[hermetic]") {
    const fs::path root = dish::test::hermeticProcessRoot();
    REQUIRE_FALSE(root.empty());

    const QString rootStr = QString::fromStdString(root.string());
    for (const char* var : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME",
                            "XDG_CACHE_HOME", "XDG_RUNTIME_DIR", "QML_DISK_CACHE_PATH", "TMPDIR"}) {
        CAPTURE(var);
        const QString val = qEnvironmentVariable(var);
        CHECK(val.startsWith(rootStr));
    }
    CHECK(qEnvironmentVariable("DBUS_SESSION_BUS_ADDRESS").contains(rootStr));
    CHECK(qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS").contains(rootStr));
    CHECK(qEnvironmentVariable("SENTRY_DSN").isEmpty());
    CHECK(qEnvironmentVariable("DISH_SENTRY_DSN").isEmpty());
    CHECK(QStandardPaths::isTestModeEnabled());

    // QSettings writes inside XDG_CONFIG_HOME (our private root), never outside.
    for (const QString& org : {QStringLiteral("Dish"), QStringLiteral("TinkerNorth")}) {
        QSettings s(org, QStringLiteral("Dish"));
        s.setValue(QStringLiteral("probe"), 1);
        s.sync();
        CHECK(s.fileName().startsWith(rootStr));
    }

    // getpwuid_r also reports our private home directory.
    struct passwd pwd {};
    struct passwd* res = nullptr;
    std::vector<char> buf(4096);
    REQUIRE(::getpwuid_r(::geteuid(), &pwd, buf.data(), buf.size(), &res) == 0);
    REQUIRE(res != nullptr);
    CHECK(QString::fromLocal8Bit(pwd.pw_dir).startsWith(rootStr));
}

TEST_CASE("The next test process clears away what dead ones left", "[hermetic]") {
    const fs::path killed = folderOf("killed-");
    std::ofstream(killed / "alive.lock").put('x'); // unlocked -> dead process
    const fs::path halfCleared = folderOf("half-cleared-");
    fs::last_write_time(halfCleared, fs::file_time_type::clock::now() - std::chrono::minutes(2));
    const fs::path starting = folderOf("starting-"); // fresh, no lock yet -> keep

    REQUIRE(QProcess::execute(QCoreApplication::applicationFilePath(),
                              {QStringLiteral("--libidentify")}) == 0);

    CHECK_FALSE(fs::exists(killed));
    CHECK_FALSE(fs::exists(halfCleared));
    CHECK(fs::exists(starting));
    CHECK(fs::exists(dish::test::hermeticProcessRoot())); // this process is still alive
    for (const fs::path& folder : {killed, halfCleared, starting}) {
        std::error_code ec;
        fs::remove_all(folder, ec);
    }
}

TEST_CASE("A test process that gets no folder of its own never reaches main", "[hermetic]") {
    const QString own = QString::fromStdString(dish::test::hermeticProcessRoot().string());
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("TMPDIR"), own + QStringLiteral("/nowhere"));

    QProcess next;
    next.setProcessEnvironment(env);
    next.setWorkingDirectory(own);
    next.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--libidentify")});
    REQUIRE(next.waitForFinished());

    CHECK(next.exitCode() == EXIT_FAILURE);
    CHECK(next.readAllStandardError().contains(
        "finding the temporary folder failed; refusing to test on the real settings"));
    CHECK(next.readAllStandardOutput().isEmpty());
}
