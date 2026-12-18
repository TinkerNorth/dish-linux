// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Single-instance coordinator for Dish:
//   * Primary IPC: session D-Bus well-known name `com.tinkernorth.Dish` at
//     `/com/tinkernorth/Dish` implementing `org.freedesktop.Application`
//     (`Activate`, `Open`, `ActivateAction`) — requires zero extra Flatpak
//     manifest grants because Flatpak grants every app its own app-id.
//   * Fallback IPC: user-private QLocalServer/QLocalSocket (0600) at
//     `$XDG_RUNTIME_DIR/dish-single-instance.sock` with stale-socket recovery.
//
// Call acquireOrForward() in main() BEFORE AppModel::start() while the process
// is still single-threaded.

#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <memory>

class QLocalServer;
class QLockFile;

namespace dish::source {

struct SingleInstanceOptions {
    bool useDbus = true;
    QString dbusServiceName = QStringLiteral("com.tinkernorth.Dish");
    QString dbusObjectPath = QStringLiteral("/com/tinkernorth/Dish");
    QString socketPath;
};

enum class SingleInstanceRole : std::uint8_t {
    Primary,
    ForwardedToPrimary,
    Unavailable,
};

class SingleInstance final : public QObject {
    Q_OBJECT
  public:
    explicit SingleInstance(SingleInstanceOptions options = {}, QObject* parent = nullptr);
    ~SingleInstance() override;

    SingleInstanceRole acquireOrForward(const QString& uri = QString(),
                                        const QString& activationToken = QString());

    QString resolvedSocketPath() const;

    // Invoked by the D-Bus adaptor and local-socket handler.
    void handleActivate(const QVariantMap& platformData);
    void handleOpen(const QStringList& uris, const QVariantMap& platformData);
    void handleActivateAction(const QString& actionName, const QVariantList& parameter,
                              const QVariantMap& platformData);

  signals:
    void activateRequested(const QString& activationToken);
    void openUriRequested(const QString& uri, const QString& activationToken);
    void activateActionRequested(const QString& actionName, const QString& activationToken);

  private:
    bool tryForwardOverDbus(const QString& uri, const QString& activationToken) const;
    SingleInstanceRole acquireOrForwardSocket(const QString& uri, const QString& activationToken);
    bool tryForwardOverSocket(const QString& path, const QString& uri,
                              const QString& activationToken) const;
    void onLocalConnection();
    void handleSocketMessage(const QByteArray& raw);

    SingleInstanceOptions options_;
    QObject* dbusHost_ = nullptr;
    QLocalServer* localServer_ = nullptr;
    std::unique_ptr<QLockFile> lockFile_;
    bool dbusRegistered_ = false;
};

} // namespace dish::source
