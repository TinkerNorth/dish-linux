// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/system/SingleInstance.h"

#include <QDBusAbstractAdaptor>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QLoggingCategory>
#include <QStandardPaths>

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <memory>
#include <thread>
#include <utility>

namespace dish::source {

namespace {

Q_LOGGING_CATEGORY(lcDishInstance, "dish.instance")

constexpr auto kFdoAppInterface = "org.freedesktop.Application";
constexpr int kForwardTimeoutMs = 1500;
constexpr int kLockRetryAttempts = 12;
constexpr int kLockRetryStepMs = 25;
constexpr qint64 kMaxSocketMessageBytes = 8192;

QString extractToken(const QVariantMap& platformData) {
    const QString activation = platformData.value(QStringLiteral("activation-token")).toString();
    if (!activation.isEmpty()) { return activation; }
    return platformData.value(QStringLiteral("desktop-startup-id")).toString();
}

QVariantMap makePlatformData(const QString& activationToken) {
    QVariantMap data;
    if (!activationToken.isEmpty()) {
        data.insert(QStringLiteral("activation-token"), activationToken);
    }
    return data;
}

QByteArray encodeSocketPayload(const QString& uri, const QString& activationToken) {
    QJsonObject obj;
    if (!uri.isEmpty()) {
        obj.insert(QStringLiteral("kind"), QStringLiteral("open"));
        obj.insert(QStringLiteral("uris"), QJsonArray{uri});
    } else {
        obj.insert(QStringLiteral("kind"), QStringLiteral("activate"));
    }
    if (!activationToken.isEmpty()) { obj.insert(QStringLiteral("token"), activationToken); }
    QByteArray out = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    out.append('\n');
    return out;
}

} // namespace

class FreedesktopApplicationAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Application")
  public:
    FreedesktopApplicationAdaptor(QObject* host, SingleInstance* owner)
        : QDBusAbstractAdaptor(host), owner_(owner) {}

  public slots:
    void Activate(const QVariantMap& platformData) { owner_->handleActivate(platformData); }
    void Open(const QStringList& uris, const QVariantMap& platformData) {
        owner_->handleOpen(uris, platformData);
    }
    void ActivateAction(const QString& actionName, const QVariantList& parameter,
                        const QVariantMap& platformData) {
        owner_->handleActivateAction(actionName, parameter, platformData);
    }

  private:
    SingleInstance* owner_;
};

SingleInstance::SingleInstance(SingleInstanceOptions options, QObject* parent)
    : QObject(parent), options_(std::move(options)) {}

SingleInstance::~SingleInstance() {
    if (dbusRegistered_) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (bus.isConnected()) {
            bus.unregisterObject(options_.dbusObjectPath);
            bus.unregisterService(options_.dbusServiceName);
        }
        dbusRegistered_ = false;
    }
    if (localServer_ != nullptr) {
        localServer_->close();
        delete localServer_;
        localServer_ = nullptr;
    }
    if (lockFile_ != nullptr) {
        lockFile_->unlock();
        lockFile_.reset();
    }
}

QString SingleInstance::resolvedSocketPath() const {
    if (!options_.socketPath.isEmpty()) { return options_.socketPath; }
    QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR").trimmed();
    if (runtimeDir.isEmpty()) {
        runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    }
    if (!runtimeDir.isEmpty()) {
        return QDir(runtimeDir).filePath(QStringLiteral("dish-single-instance.sock"));
    }
    return QDir::temp().filePath(
        QStringLiteral("dish-%1-single-instance.sock").arg(static_cast<qulonglong>(::geteuid())));
}

SingleInstanceRole SingleInstance::acquireOrForward(const QString& uri,
                                                    const QString& activationToken) {
    if (options_.useDbus) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (bus.isConnected()) {
            if (bus.registerService(options_.dbusServiceName)) {
                if (dbusHost_ == nullptr) {
                    dbusHost_ = new QObject(this);
                    new FreedesktopApplicationAdaptor(dbusHost_, this);
                }
                const bool objOk = bus.registerObject(options_.dbusObjectPath, dbusHost_,
                                                      QDBusConnection::ExportAdaptors);
                if (objOk) {
                    dbusRegistered_ = true;
                    return SingleInstanceRole::Primary;
                }
                bus.unregisterService(options_.dbusServiceName);
            } else {
                QDBusConnectionInterface* iface = bus.interface();
                if (iface != nullptr &&
                    iface->isServiceRegistered(options_.dbusServiceName).value()) {
                    if (tryForwardOverDbus(uri, activationToken)) {
                        return SingleInstanceRole::ForwardedToPrimary;
                    }
                }
            }
        }
    }
    return acquireOrForwardSocket(uri, activationToken);
}

bool SingleInstance::tryForwardOverDbus(const QString& uri, const QString& activationToken) const {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) { return false; }
    const QVariantMap platformData = makePlatformData(activationToken);
    QDBusMessage call;
    if (!uri.isEmpty()) {
        call =
            QDBusMessage::createMethodCall(options_.dbusServiceName, options_.dbusObjectPath,
                                           QLatin1String(kFdoAppInterface), QStringLiteral("Open"));
        call << QStringList{uri} << platformData;
    } else {
        call = QDBusMessage::createMethodCall(options_.dbusServiceName, options_.dbusObjectPath,
                                              QLatin1String(kFdoAppInterface),
                                              QStringLiteral("Activate"));
        call << platformData;
    }
    const QDBusMessage reply = bus.call(call, QDBus::Block, kForwardTimeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        qCDebug(lcDishInstance) << "D-Bus forward failed:" << reply.errorMessage();
        return false;
    }
    return true;
}

SingleInstanceRole SingleInstance::acquireOrForwardSocket(const QString& uri,
                                                          const QString& activationToken) {
    const QString path = resolvedSocketPath();
    const QFileInfo info(path);
    if (!info.dir().exists()) { static_cast<void>(info.dir().mkpath(QStringLiteral("."))); }

    // Fast path: if a live primary is already listening on `path`, forward directly
    // without touching the socket file. (With QLocalServer::UserAccessOption on
    // Unix, QLocalServer::listen() renames a temporary socket over `path`, which
    // would overwrite a live socket rather than failing with EADDRINUSE.)
    if (QFileInfo::exists(path) && tryForwardOverSocket(path, uri, activationToken)) {
        return SingleInstanceRole::ForwardedToPrimary;
    }

    auto lock = std::make_unique<QLockFile>(path + QStringLiteral(".lock"));
    lock->setStaleLockTime(std::chrono::milliseconds::zero());
    if (!lock->tryLock(std::chrono::milliseconds::zero())) {
        // Another live primary holds the lock (or is mid-startup creating the socket).
        for (int attempt = 0; attempt < kLockRetryAttempts; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kLockRetryStepMs));
            if (tryForwardOverSocket(path, uri, activationToken)) {
                return SingleInstanceRole::ForwardedToPrimary;
            }
        }
        qCWarning(lcDishInstance) << "single-instance lock held but socket unreachable:" << path;
        return SingleInstanceRole::Unavailable;
    }

    // We hold the exclusive primary lock, so any existing file at `path` is stale.
    QLocalServer::removeServer(path);

    auto* server = new QLocalServer(this);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server->listen(path)) {
        qCWarning(lcDishInstance) << "single-instance socket listen failed:"
                                  << server->errorString();
        delete server;
        lock->unlock();
        return SingleInstanceRole::Unavailable;
    }
    const QByteArray encoded = QFile::encodeName(path);
    if (::chmod(encoded.constData(), static_cast<mode_t>(0600)) != 0) {
        qCWarning(lcDishInstance) << "chmod 0600 failed on" << path;
    }

    lockFile_ = std::move(lock);
    localServer_ = server;
    connect(localServer_, &QLocalServer::newConnection, this, &SingleInstance::onLocalConnection);
    return SingleInstanceRole::Primary;
}

bool SingleInstance::tryForwardOverSocket(const QString& path, const QString& uri,
                                          const QString& activationToken) const {
    QLocalSocket socket;
    socket.connectToServer(path);
    if (!socket.waitForConnected(kForwardTimeoutMs)) { return false; }
    const QByteArray payload = encodeSocketPayload(uri, activationToken);
    if (socket.write(payload) != payload.size()) { return false; }
    socket.flush();
    while (socket.bytesToWrite() > 0) {
        if (!socket.waitForBytesWritten(kForwardTimeoutMs)) { return false; }
    }
    socket.disconnectFromServer();
    return true;
}

void SingleInstance::onLocalConnection() {
    while (localServer_ != nullptr && localServer_->hasPendingConnections()) {
        QLocalSocket* client = localServer_->nextPendingConnection();
        if (client == nullptr) { continue; }
        auto buffer = std::make_shared<QByteArray>();
        auto handled = std::make_shared<bool>(false);
        auto drainClient = [this, client, buffer, handled](bool flushPartial) {
            if (*handled) { return; }
            if (buffer->size() < kMaxSocketMessageBytes && client->bytesAvailable() > 0) {
                const qint64 remaining = kMaxSocketMessageBytes - buffer->size();
                buffer->append(client->read(remaining));
            }
            const qsizetype newline = buffer->indexOf('\n');
            if (newline >= 0) {
                *handled = true;
                handleSocketMessage(buffer->left(newline));
                buffer->clear();
                client->disconnectFromServer();
            } else if (flushPartial && !buffer->isEmpty()) {
                *handled = true;
                handleSocketMessage(*buffer);
                buffer->clear();
            }
        };
        connect(client, &QLocalSocket::readyRead, this,
                [drainClient]() { drainClient(/*flushPartial=*/false); });
        connect(client, &QLocalSocket::disconnected, this, [client, drainClient]() {
            drainClient(/*flushPartial=*/true);
            client->deleteLater();
        });
        if (client->bytesAvailable() > 0) { drainClient(/*flushPartial=*/false); }
    }
}

void SingleInstance::handleSocketMessage(const QByteArray& raw) {
    const QJsonDocument doc = QJsonDocument::fromJson(raw.trimmed());
    if (!doc.isObject()) { return; }
    const QJsonObject obj = doc.object();
    const QString kind = obj.value(QStringLiteral("kind")).toString();
    const QString token = obj.value(QStringLiteral("token")).toString();
    const QVariantMap platformData = makePlatformData(token);
    if (kind == QLatin1String("open")) {
        QStringList uris;
        const QJsonArray arr = obj.value(QStringLiteral("uris")).toArray();
        for (const auto& v : arr) {
            if (v.isString()) { uris.append(v.toString()); }
        }
        handleOpen(uris, platformData);
        return;
    }
    if (kind == QLatin1String("action")) {
        const QString action = obj.value(QStringLiteral("action")).toString();
        handleActivateAction(action, {}, platformData);
        return;
    }
    handleActivate(platformData);
}

void SingleInstance::handleActivate(const QVariantMap& platformData) {
    const QString token = extractToken(platformData);
    QMetaObject::invokeMethod(
        this, [this, token]() { emit activateRequested(token); }, Qt::QueuedConnection);
}

void SingleInstance::handleOpen(const QStringList& uris, const QVariantMap& platformData) {
    const QString token = extractToken(platformData);
    if (uris.isEmpty()) {
        handleActivate(platformData);
        return;
    }
    const QString firstUri = uris.first();
    QMetaObject::invokeMethod(
        this, [this, firstUri, token]() { emit openUriRequested(firstUri, token); },
        Qt::QueuedConnection);
}

void SingleInstance::handleActivateAction(const QString& actionName,
                                          const QVariantList& /*parameter*/,
                                          const QVariantMap& platformData) {
    const QString token = extractToken(platformData);
    QMetaObject::invokeMethod(
        this, [this, actionName, token]() { emit activateActionRequested(actionName, token); },
        Qt::QueuedConnection);
}

} // namespace dish::source

#include "SingleInstance.moc"
