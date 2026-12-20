// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Isolated single-instance IPC tests using per-test QTemporaryDir sockets so
// parallel ctest runs never collide or touch the real session bus.

#include "source/system/SingleInstance.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>
#include <QVariantMap>

#include <functional>

using dish::source::SingleInstance;
using dish::source::SingleInstanceOptions;
using dish::source::SingleInstanceRole;

namespace {

bool spinUntil(const std::function<bool()>& done, int timeoutMs = 1500) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

SingleInstanceOptions isolatedOptions(const QTemporaryDir& dir, const QString& name) {
    SingleInstanceOptions opts;
    opts.useDbus = false;
    opts.socketPath = dir.filePath(name);
    return opts;
}

} // namespace

TEST_CASE("SingleInstance: acquires primary socket with 0600 permissions and forwards secondaries",
          "[system][single-instance]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const SingleInstanceOptions opts = isolatedOptions(dir, QStringLiteral("dish-test.sock"));

    SingleInstance primary(opts);
    REQUIRE(primary.acquireOrForward() == SingleInstanceRole::Primary);

    const QFileInfo sockInfo(opts.socketPath);
    REQUIRE(sockInfo.exists());
    const QFile::Permissions perms = sockInfo.permissions();
    CHECK(perms.testFlag(QFileDevice::ReadOwner));
    CHECK(perms.testFlag(QFileDevice::WriteOwner));
    CHECK_FALSE(perms.testFlag(QFileDevice::ReadGroup));
    CHECK_FALSE(perms.testFlag(QFileDevice::WriteGroup));
    CHECK_FALSE(perms.testFlag(QFileDevice::ReadOther));
    CHECK_FALSE(perms.testFlag(QFileDevice::WriteOther));

    QString activatedToken;
    int activateCount = 0;
    QString openedUri;
    QString openedToken;
    int openCount = 0;
    QObject::connect(&primary, &SingleInstance::activateRequested, [&](const QString& token) {
        ++activateCount;
        activatedToken = token;
    });
    QObject::connect(&primary, &SingleInstance::openUriRequested,
                     [&](const QString& uri, const QString& token) {
                         ++openCount;
                         openedUri = uri;
                         openedToken = token;
                     });

    // Secondary without URI forwards Activate + activation token.
    SingleInstance secondaryActivate(opts);
    REQUIRE(secondaryActivate.acquireOrForward(QString(), QStringLiteral("tok-activate")) ==
            SingleInstanceRole::ForwardedToPrimary);
    REQUIRE(spinUntil([&] { return activateCount == 1; }));
    CHECK(activatedToken == QStringLiteral("tok-activate"));

    // Secondary with dish:// URI forwards Open + activation token.
    SingleInstance secondaryUri(opts);
    REQUIRE(secondaryUri.acquireOrForward(QStringLiteral("dish://connections"),
                                          QStringLiteral("tok-open")) ==
            SingleInstanceRole::ForwardedToPrimary);
    REQUIRE(spinUntil([&] { return openCount == 1; }));
    CHECK(openedUri == QStringLiteral("dish://connections"));
    CHECK(openedToken == QStringLiteral("tok-open"));
}

TEST_CASE("SingleInstance: cleans up and recovers from a stale socket file",
          "[system][single-instance]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const SingleInstanceOptions opts = isolatedOptions(dir, QStringLiteral("dish-stale.sock"));

    // Simulate a dead socket file left behind after a crash.
    {
        QFile stale(opts.socketPath);
        REQUIRE(stale.open(QIODevice::WriteOnly));
        stale.close();
    }
    REQUIRE(QFileInfo::exists(opts.socketPath));

    SingleInstance recovered(opts);
    REQUIRE(recovered.acquireOrForward() == SingleInstanceRole::Primary);
}

TEST_CASE("SingleInstance: freedesktop Application handlers extract activation tokens",
          "[system][single-instance]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    SingleInstance instance(isolatedOptions(dir, QStringLiteral("dish-api.sock")));

    QString lastAction;
    QString lastActionToken;
    QString lastUri;
    QString lastUriToken;
    QObject::connect(&instance, &SingleInstance::activateActionRequested,
                     [&](const QString& action, const QString& token) {
                         lastAction = action;
                         lastActionToken = token;
                     });
    QObject::connect(&instance, &SingleInstance::openUriRequested,
                     [&](const QString& uri, const QString& token) {
                         lastUri = uri;
                         lastUriToken = token;
                     });

    QVariantMap platform;
    platform.insert(QStringLiteral("activation-token"), QStringLiteral("wayland-tok-9"));
    instance.handleActivateAction(QStringLiteral("scan"), {}, platform);
    REQUIRE(spinUntil([&] { return !lastAction.isEmpty(); }));
    CHECK(lastAction == QStringLiteral("scan"));
    CHECK(lastActionToken == QStringLiteral("wayland-tok-9"));

    QVariantMap startupPlatform;
    startupPlatform.insert(QStringLiteral("desktop-startup-id"), QStringLiteral("startup-tok-4"));
    instance.handleOpen({QStringLiteral("dish://settings")}, startupPlatform);
    REQUIRE(spinUntil([&] { return !lastUri.isEmpty(); }));
    CHECK(lastUri == QStringLiteral("dish://settings"));
    CHECK(lastUriToken == QStringLiteral("startup-tok-4"));
}
