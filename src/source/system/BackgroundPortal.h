// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Async org.freedesktop.portal.Background integration:
//   * SetStatus(message) reports live streaming / background status to GNOME
//     48+ Background Apps while the window is hidden (capped at 96 UTF-8 bytes).
//   * RequestBackground(autostart) toggles login autostart via the portal when
//     available (Flatpak and portal-capable desktops), with an XDG autostart
//     desktop entry fallback ($XDG_CONFIG_HOME/autostart/com.tinkernorth.Dish.desktop)
//     on native non-portal installs.

#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

namespace dish::source {

class BackgroundPortal : public QObject {
    Q_OBJECT
  public:
    explicit BackgroundPortal(QObject* parent = nullptr);
    ~BackgroundPortal() override;

    // Publishes a background status line (capped at 96 UTF-8 bytes) via
    // org.freedesktop.portal.Background::SetStatus. Idempotent and async.
    virtual void setStatus(const QString& message);
    virtual void clearStatus();

    // Requests autostart enable/disable via org.freedesktop.portal.Background,
    // falling back to an XDG autostart .desktop file on non-portal native installs.
    virtual void requestAutostart(bool enabled, const QString& reason);

    static QString autostartDesktopPath(const QString& xdgConfigHome, const QString& homeDir);
    static QString autostartDesktopContents(const QString& appImagePath = {});
    static QStringList autostartCommandLine(const QString& appImagePath = {});
    static bool applyNativeAutostart(const QString& filePath, bool enabled);
    static bool nativeAutostartExists(const QString& filePath);
    // DESK-EDGE-24: restrict org.freedesktop.portal.Background autostart to
    // Flatpak; AppImage & native packages write ~/.config/autostart directly.
    static constexpr bool shouldUseBackgroundPortalForAutostart(bool runningInFlatpak) noexcept {
        return runningInFlatpak;
    }

  signals:
    void autostartResolved(bool enabled);

  private slots:
    void onPortalRequestResponse(uint response, const QVariantMap& results);

  private:
    void disconnectPendingRequest();
    void applyNativeFallback(bool enabled);

    QString lastStatus_;
    QString activeRequestPath_;
    bool pendingAutostart_ = false;
    bool previousAutostart_ = false;
    unsigned int requestCounter_ = 0;
};

} // namespace dish::source
