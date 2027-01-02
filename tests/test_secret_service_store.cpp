// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Exercises SecretServiceStore end-to-end across a private per-test dbus-daemon inside the
// hermetic runtime folder. Every D-Bus wire type — including the hand-written (oayays)
// SecretValue struct, a{ss} attributes, Properties.Get, Unlock, and Prompt::Completed — travels
// over a real D-Bus Unix socket without ever touching a developer's desktop session bus or
// keyring.

#include "HermeticProcess.h"
#include "source/system/SecretServiceStore.h"

#include <catch2/catch_test_macros.hpp>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QFile>
#include <QMap>
#include <QMetaObject>
#include <QProcess>
#include <QStandardPaths>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <QVariantMap>

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <vector>

using namespace dish::source;

namespace {

using StringMap = QMap<QString, QString>;

struct WireSecret {
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString contentType;
};

QDBusArgument& operator<<(QDBusArgument& arg, const WireSecret& s) {
    arg.beginStructure();
    arg << s.session << s.parameters << s.value << s.contentType;
    arg.endStructure();
    return arg;
}

const QDBusArgument& operator>>(const QDBusArgument& arg, WireSecret& s) {
    arg.beginStructure();
    arg >> s.session >> s.parameters >> s.value >> s.contentType;
    arg.endStructure();
    return arg;
}

void registerWireTypes() {
    static std::once_flag once;
    std::call_once(once, [] {
        qDBusRegisterMetaType<WireSecret>();
        qDBusRegisterMetaType<StringMap>();
    });
}

// In-process stand-in for org.freedesktop.secrets living on its own QThread so synchronous
// QDBus::Block calls from SecretServiceStore never deadlock the event loop.
class FakeSecretService final : public QDBusVirtualObject {
  public:
    explicit FakeSecretService(QObject* parent = nullptr) : QDBusVirtualObject(parent) {}

    void setLocked(bool locked) noexcept { locked_.store(locked, std::memory_order_release); }
    void setDismissPrompt(bool dismiss) noexcept {
        dismissPrompt_.store(dismiss, std::memory_order_release);
    }

    QString introspect(const QString&) const override { return {}; }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override {
        const QString path = message.path();
        const QString iface = message.interface();
        const QString member = message.member();

        if (path == QLatin1String("/org/freedesktop/secrets") &&
            iface == QLatin1String("org.freedesktop.Secret.Service")) {
            if (member == QLatin1String("OpenSession")) {
                return handleOpenSession(message, connection);
            }
            if (member == QLatin1String("SearchItems")) {
                return handleSearchItems(message, connection);
            }
            if (member == QLatin1String("Unlock")) { return handleUnlock(message, connection); }
        }

        if (path == QLatin1String("/org/freedesktop/secrets/aliases/default") &&
            iface == QLatin1String("org.freedesktop.Secret.Collection") &&
            member == QLatin1String("CreateItem")) {
            return handleCreateItem(message, connection);
        }

        if (path.startsWith(QLatin1String("/org/freedesktop/secrets/item/"))) {
            if (iface == QLatin1String("org.freedesktop.Secret.Item") &&
                member == QLatin1String("GetSecret")) {
                return handleGetSecret(message, connection);
            }
            if (iface == QLatin1String("org.freedesktop.Secret.Item") &&
                member == QLatin1String("Delete")) {
                return handleDelete(message, connection);
            }
            if (iface == QLatin1String("org.freedesktop.DBus.Properties") &&
                member == QLatin1String("Get")) {
                return handlePropertiesGet(message, connection);
            }
        }

        if (path == QLatin1String("/org/freedesktop/secrets/prompt/1") &&
            iface == QLatin1String("org.freedesktop.Secret.Prompt") &&
            member == QLatin1String("Prompt")) {
            return handlePrompt(message, connection);
        }

        return false;
    }

  private:
    struct StoredItem {
        QString path;
        StringMap attributes;
        QByteArray secretValue;
        QString contentType;
    };

    bool handleOpenSession(const QDBusMessage& message, const QDBusConnection& connection) {
        if (message.arguments().isEmpty() ||
            message.arguments().at(0).toString() != QLatin1String("plain")) {
            connection.send(message.createErrorReply(QDBusError::NotSupported,
                                                     QStringLiteral("only plain is supported")));
            return true;
        }
        auto reply = message.createReply({QVariant::fromValue(QDBusVariant(QString())),
                                          QVariant::fromValue(QDBusObjectPath(sessionPath_))});
        connection.send(reply);
        return true;
    }

    bool handleCreateItem(const QDBusMessage& message, const QDBusConnection& connection) {
        if (message.arguments().size() < 3) { return false; }
        const auto props = qdbus_cast<QVariantMap>(message.arguments().at(0));
        const auto attrs = qdbus_cast<StringMap>(
            props.value(QStringLiteral("org.freedesktop.Secret.Item.Attributes")));

        WireSecret wire;
        const auto arg = message.arguments().at(1).value<QDBusArgument>();
        arg >> wire;
        if (wire.session.path() != sessionPath_ ||
            wire.contentType != QLatin1String("text/plain")) {
            connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                     QStringLiteral("unexpected secret struct")));
            return true;
        }

        const bool replace = message.arguments().at(2).toBool();
        if (replace) {
            std::erase_if(items_, [&](const StoredItem& item) { return item.attributes == attrs; });
        }

        const QString itemPath =
            QStringLiteral("/org/freedesktop/secrets/item/%1").arg(++nextItemId_);
        items_.push_back(StoredItem{itemPath, attrs, wire.value, wire.contentType});

        auto reply =
            message.createReply({QVariant::fromValue(QDBusObjectPath(itemPath)),
                                 QVariant::fromValue(QDBusObjectPath(QStringLiteral("/")))});
        connection.send(reply);
        return true;
    }

    bool handleSearchItems(const QDBusMessage& message, const QDBusConnection& connection) {
        if (message.arguments().isEmpty()) { return false; }
        const auto needle = qdbus_cast<StringMap>(message.arguments().at(0));

        QList<QDBusObjectPath> unlocked;
        QList<QDBusObjectPath> locked;
        const bool isLocked = locked_.load(std::memory_order_acquire);

        for (const StoredItem& item : items_) {
            bool matches = true;
            for (auto it = needle.constBegin(); it != needle.constEnd(); ++it) {
                if (item.attributes.value(it.key()) != it.value()) {
                    matches = false;
                    break;
                }
            }
            if (!matches) { continue; }
            if (isLocked) {
                locked.append(QDBusObjectPath(item.path));
            } else {
                unlocked.append(QDBusObjectPath(item.path));
            }
        }

        auto reply =
            message.createReply({QVariant::fromValue(unlocked), QVariant::fromValue(locked)});
        connection.send(reply);
        return true;
    }

    bool handleUnlock(const QDBusMessage& message, const QDBusConnection& connection) {
        if (message.arguments().isEmpty()) { return false; }
        pendingUnlock_ = qdbus_cast<QList<QDBusObjectPath>>(message.arguments().at(0));
        auto reply = message.createReply({QVariant::fromValue(QList<QDBusObjectPath>{}),
                                          QVariant::fromValue(QDBusObjectPath(QStringLiteral(
                                              "/org/freedesktop/secrets/prompt/1")))});
        connection.send(reply);
        return true;
    }

    bool handlePrompt(const QDBusMessage& message, const QDBusConnection& connection) {
        connection.send(message.createReply());
        const bool dismiss = dismissPrompt_.load(std::memory_order_acquire);
        const QList<QDBusObjectPath> paths = dismiss ? QList<QDBusObjectPath>{} : pendingUnlock_;
        if (!dismiss) { locked_.store(false, std::memory_order_release); }
        QDBusConnection connCopy = connection;
        QTimer::singleShot(5, this, [connCopy, dismiss, paths] {
            QDBusMessage signal = QDBusMessage::createSignal(
                QStringLiteral("/org/freedesktop/secrets/prompt/1"),
                QStringLiteral("org.freedesktop.Secret.Prompt"), QStringLiteral("Completed"));
            signal.setArguments(
                {dismiss, QVariant::fromValue(QDBusVariant(QVariant::fromValue(paths)))});
            connCopy.send(signal);
        });
        return true;
    }

    bool handleGetSecret(const QDBusMessage& message, const QDBusConnection& connection) {
        if (message.arguments().isEmpty()) { return false; }
        const auto session = qdbus_cast<QDBusObjectPath>(message.arguments().at(0));
        if (session.path() != sessionPath_) {
            connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                     QStringLiteral("unknown session")));
            return true;
        }
        const auto it = std::ranges::find_if(
            items_, [&](const StoredItem& item) { return item.path == message.path(); });
        if (it == items_.end()) {
            connection.send(message.createErrorReply(QDBusError::UnknownObject,
                                                     QStringLiteral("no such item")));
            return true;
        }
        WireSecret wire{QDBusObjectPath(sessionPath_), QByteArray(), it->secretValue,
                        it->contentType};
        connection.send(message.createReply({QVariant::fromValue(wire)}));
        return true;
    }

    bool handleDelete(const QDBusMessage& message, const QDBusConnection& connection) {
        std::erase_if(items_, [&](const StoredItem& item) { return item.path == message.path(); });
        connection.send(
            message.createReply({QVariant::fromValue(QDBusObjectPath(QStringLiteral("/")))}));
        return true;
    }

    bool handlePropertiesGet(const QDBusMessage& message, const QDBusConnection& connection) {
        if (message.arguments().size() < 2) { return false; }
        if (message.arguments().at(0).toString() != QLatin1String("org.freedesktop.Secret.Item") ||
            message.arguments().at(1).toString() != QLatin1String("Attributes")) {
            return false;
        }
        const auto it = std::ranges::find_if(
            items_, [&](const StoredItem& item) { return item.path == message.path(); });
        if (it == items_.end()) {
            connection.send(message.createErrorReply(QDBusError::UnknownObject,
                                                     QStringLiteral("no such item")));
            return true;
        }
        connection.send(message.createReply(
            {QVariant::fromValue(QDBusVariant(QVariant::fromValue(it->attributes)))}));
        return true;
    }

    QString sessionPath_ = QStringLiteral("/org/freedesktop/secrets/session/1");
    int nextItemId_ = 0;
    std::vector<StoredItem> items_;
    QList<QDBusObjectPath> pendingUnlock_;
    std::atomic<bool> locked_{false};
    std::atomic<bool> dismissPrompt_{false};
};

class ServiceThread final : public QThread {
  public:
    ServiceThread(QString address, QString connName)
        : address_(std::move(address)), connName_(std::move(connName)) {}

    ~ServiceThread() override { stopAndJoin(); }

    bool startAndWaitReady() {
        started_ = true;
        start();
        return ready_.get_future().get();
    }

    void setLocked(bool locked) {
        if (auto* svc = service_.load(std::memory_order_acquire)) { svc->setLocked(locked); }
    }

    void setDismissPrompt(bool dismiss) {
        if (auto* svc = service_.load(std::memory_order_acquire)) {
            svc->setDismissPrompt(dismiss);
        }
    }

    void stopAndJoin() {
        if (!started_) { return; }
        quit();
        // QThread::wait() lives in uninstrumented libQt6Core; synchronize explicitly
        // with the final instruction of run() before deleting ServiceThread.
        done_.get_future().wait();
        wait();
        started_ = false;
    }

  protected:
    void run() override {
        QDBusConnection bus = QDBusConnection::connectToBus(address_, connName_);
        FakeSecretService service;
        const bool ok = bus.isConnected() &&
                        bus.registerVirtualObject(QStringLiteral("/org/freedesktop/secrets"),
                                                  &service, QDBusConnection::SubPath) &&
                        bus.registerService(QStringLiteral("org.freedesktop.secrets"));
        service_.store(ok ? &service : nullptr, std::memory_order_release);
        ready_.set_value(ok);
        if (ok) { exec(); }
        service_.store(nullptr, std::memory_order_release);
        if (bus.isConnected()) {
            bus.unregisterService(QStringLiteral("org.freedesktop.secrets"));
            bus.unregisterObject(QStringLiteral("/org/freedesktop/secrets"));
        }
        bus = QDBusConnection(QString());
        QDBusConnection::disconnectFromBus(connName_);
        done_.set_value();
    }

  private:
    QString address_;
    QString connName_;
    bool started_ = false;
    std::promise<bool> ready_;
    std::promise<void> done_;
    std::atomic<FakeSecretService*> service_{nullptr};
};

struct PrivateSecretBus {
    QProcess daemon;
    QString socketPath;
    QString address;
    QString clientConnName;
    QDBusConnection clientBus{QString()};
    std::unique_ptr<ServiceThread> serverThread;

    PrivateSecretBus() = default;

    // Startup lives outside the constructor so any Catch2 REQUIRE failure unwinds cleanly through
    // ~PrivateSecretBus(), stopping ServiceThread and terminating/reaping dbus-daemon.
    void start() {
        registerWireTypes();
        static std::atomic<int> seq{0};
        const int id = seq.fetch_add(1, std::memory_order_relaxed);
        const auto runDir = dish::test::hermeticProcessRoot() / "run";
        socketPath = QString::fromStdString(
            (runDir / ("sb-" + std::to_string(::getpid()) + "-" + std::to_string(id) + ".sock"))
                .string());
        QFile::remove(socketPath);

        const QString dbusDaemon = QStandardPaths::findExecutable(QStringLiteral("dbus-daemon"));
        REQUIRE_FALSE(dbusDaemon.isEmpty());

        daemon.start(dbusDaemon, {QStringLiteral("--session"),
                                  QStringLiteral("--address=unix:path=%1").arg(socketPath),
                                  QStringLiteral("--print-address=1"), QStringLiteral("--nofork"),
                                  QStringLiteral("--nopidfile")});
        REQUIRE(daemon.waitForStarted(5000));

        QByteArray out;
        while (!out.contains('\n') && daemon.waitForReadyRead(5000)) {
            out.append(daemon.readAllStandardOutput());
        }
        address = QString::fromUtf8(out).trimmed();
        REQUIRE_FALSE(address.isEmpty());

        const QString serverConnName = QStringLiteral("dish-test-secret-server-%1").arg(id);
        serverThread = std::make_unique<ServiceThread>(address, serverConnName);
        REQUIRE(serverThread->startAndWaitReady());

        clientConnName = QStringLiteral("dish-test-secret-client-%1").arg(id);
        clientBus = QDBusConnection::connectToBus(address, clientConnName);
        REQUIRE(clientBus.isConnected());
    }

    ~PrivateSecretBus() {
        clientBus = QDBusConnection(QString());
        if (!clientConnName.isEmpty()) { QDBusConnection::disconnectFromBus(clientConnName); }
        if (serverThread != nullptr) { serverThread->stopAndJoin(); }
        if (daemon.state() != QProcess::NotRunning) {
            daemon.terminate();
            if (!daemon.waitForFinished(3000)) {
                daemon.kill();
                daemon.waitForFinished(2000);
            }
        }
        if (!socketPath.isEmpty()) { QFile::remove(socketPath); }
    }

    PrivateSecretBus(const PrivateSecretBus&) = delete;
    PrivateSecretBus& operator=(const PrivateSecretBus&) = delete;
};

const QString kRoundTripId = QStringLiteral("dish-selftest:do-not-use:round-trip");
const QString kReplaceId = QStringLiteral("dish-selftest:do-not-use:replace");
const QString kLockedId = QStringLiteral("dish-selftest:do-not-use:locked");
const QString kSecret = QStringLiteral("00112233445566778899aabbccddeeff"
                                       "00112233445566778899aabbccddeeff");

} // namespace

TEST_CASE("default SecretServiceStore stays disconnected inside the hermetic test process",
          "[secret]") {
    const SecretServiceStore store;
    REQUIRE_FALSE(store.available());
    REQUIRE_FALSE(store.read(kRoundTripId).has_value());
    REQUIRE(store.ids().empty());
}

TEST_CASE("a pairing key round-trips through a private Secret Service bus", "[secret]") {
    PrivateSecretBus bus;
    bus.start();
    SecretServiceStore store(bus.clientBus);
    REQUIRE(store.available());

    REQUIRE_FALSE(store.read(kRoundTripId).has_value());
    REQUIRE(store.write(kRoundTripId, kSecret));

    const auto readBack = store.read(kRoundTripId);
    REQUIRE(readBack.has_value());
    REQUIRE(*readBack == kSecret);

    const auto allIds = store.ids();
    REQUIRE(allIds.size() == 1U);
    REQUIRE(allIds.front() == kRoundTripId);

    REQUIRE(store.erase(kRoundTripId));
    REQUIRE_FALSE(store.read(kRoundTripId).has_value());
    REQUIRE(store.ids().empty());
}

TEST_CASE("writing the same id twice replaces rather than duplicates", "[secret]") {
    PrivateSecretBus bus;
    bus.start();
    SecretServiceStore store(bus.clientBus);
    REQUIRE(store.available());

    REQUIRE(store.write(kReplaceId, kSecret));
    const QString rotated = QStringLiteral("ffffffffffffffffffffffffffffffff"
                                           "ffffffffffffffffffffffffffffffff");
    REQUIRE(store.write(kReplaceId, rotated));

    const auto readBack = store.read(kReplaceId);
    REQUIRE(readBack.has_value());
    REQUIRE(*readBack == rotated);
    REQUIRE(store.ids().size() == 1U);
}

TEST_CASE("an absent id reads as nullopt, and erasing it still succeeds", "[secret]") {
    PrivateSecretBus bus;
    bus.start();
    SecretServiceStore store(bus.clientBus);
    REQUIRE(store.available());

    const QString absent = QStringLiteral("dish-selftest:never-written:0000");
    REQUIRE_FALSE(store.read(absent).has_value());
    REQUIRE(store.erase(absent));
}

TEST_CASE("a locked keyring item unlocks through Prompt::Completed or fails when dismissed",
          "[secret]") {
    PrivateSecretBus bus;
    bus.start();
    SecretServiceStore store(bus.clientBus);
    REQUIRE(store.available());

    REQUIRE(store.write(kLockedId, kSecret));

    // Dismissing the unlock prompt must return nullopt rather than reading a locked item.
    bus.serverThread->setLocked(true);
    bus.serverThread->setDismissPrompt(true);
    REQUIRE_FALSE(store.read(kLockedId).has_value());

    // Accepting the unlock prompt unlocks the item and returns its secret.
    bus.serverThread->setDismissPrompt(false);
    const auto unlocked = store.read(kLockedId);
    REQUIRE(unlocked.has_value());
    REQUIRE(*unlocked == kSecret);
}
