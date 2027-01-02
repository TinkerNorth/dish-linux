// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure QtCore-only Screen/Multi-Stream/Power control-plane transport seam.
// Every async method binds callback delivery to `QObject* receiver`:
// destroying `receiver` unconditionally suppresses callback delivery (H2).

#pragma once

#include "Models/Models.h"
#include "Models/ScreenModels.h"

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace dish::source::screen {

struct KnownSatellitePc {
    QString id;
    QString name;
    QString address;
    bool live = false;
    bool speaksV8 = false;
    bool screenGrantAsked = false;
    bool screenGrantedNow = false;
    bool rememberedScreenGranted = false;
};

class IScreenControlTransport : public QObject {
    Q_OBJECT

  public:
    explicit IScreenControlTransport(QObject* parent = nullptr) : QObject(parent) {}
    ~IScreenControlTransport() override = default;

    using ScreenCb = std::function<void(const models::ScreenResponse&)>;
    using ScreenTargetsCb = std::function<void(const models::CastTargetsResponse&)>;
    using ScreenLibraryCb = std::function<void(const models::ScreenLibraryResponse&)>;
    using ArtMetaCb =
        std::function<void(int httpStatus, const QByteArray& bytes, const QString& etag,
                           const QString& servedVariant, const QString& servedAspect)>;
    using ScreenDisplaysCb = std::function<void(const models::ScreenDisplaysResponseDto&)>;
    using MultiStreamListCb = std::function<void(const models::MultiStreamListResponseDto&)>;
    using MultiStreamCb = std::function<void(const models::MultiStreamResponseDto&)>;
    using AckCb = std::function<void(int httpStatus, bool reachable, const QString& code)>;

    // Synchronous read queries over connection pool / remembered state.
    virtual std::vector<KnownSatellitePc> knownPcs() const = 0;
    virtual std::optional<KnownSatellitePc> knownPc(const QString& connectionId) const = 0;
    virtual bool supportsMultiStream(const QString& connectionId) const = 0;
    virtual QString macAddressFor(const QString& connectionId) const = 0;
    virtual QString knownIpFor(const QString& connectionId) const = 0;
    virtual void connectIfKnown(const QString& connectionId) = 0;
    // Background/silent reconnect (ConnectIntent::AutoReconnect) for Wake-on-LAN
    // polling so boot-time connection failures never emit user error toasts.
    virtual void connectSilentlyIfKnown(const QString& connectionId, bool releaseHold = false) = 0;
    virtual void updateClientScreenEpoch(const QString& connectionId,
                                         std::uint32_t screenEpoch) = 0;

    // Receiver-scoped Protocol 6 / 7 / 8 async REST operations (H2-safe).
    virtual bool fetchScreen(const QString& connectionId, const QString& acceptLanguage,
                             QObject* receiver, ScreenCb cb) = 0;
    virtual bool writeScreen(const QString& connectionId, const models::ScreenWriteRequest& request,
                             const QString& acceptLanguage, QObject* receiver, ScreenCb cb) = 0;
    virtual bool closeScreenApp(const QString& connectionId, const QString& appId,
                                const QString& acceptLanguage, bool force, QObject* receiver,
                                ScreenCb cb) = 0;
    virtual bool fetchScreenTargets(const QString& connectionId, QObject* receiver,
                                    ScreenTargetsCb cb) = 0;
    virtual bool fetchScreenLibrary(const QString& connectionId, const QString& acceptLanguage,
                                    const QString& etag, QObject* receiver, ScreenLibraryCb cb) = 0;
    virtual bool fetchScreenAppArtWithMeta(const QString& connectionId, const QString& appId,
                                           const QString& variant, const QString& etag,
                                           QObject* receiver, ArtMetaCb cb) = 0;
    virtual bool fetchScreenDisplays(const QString& connectionId, QObject* receiver,
                                     ScreenDisplaysCb cb) = 0;
    virtual bool fetchScreenStreams(const QString& connectionId, QObject* receiver,
                                    MultiStreamListCb cb) = 0;
    virtual bool createScreenStream(const QString& connectionId,
                                    const models::MultiStreamCreateRequest& request,
                                    const QString& acceptLanguage, QObject* receiver,
                                    MultiStreamCb cb) = 0;
    virtual bool patchScreenStream(const QString& connectionId, const QString& streamId,
                                   const models::MultiStreamPatchRequest& request,
                                   const QString& acceptLanguage, QObject* receiver,
                                   MultiStreamCb cb) = 0;
    virtual bool deleteScreenStream(const QString& connectionId, const QString& streamId,
                                    bool stopApp, QObject* receiver, AckCb cb) = 0;
    virtual bool setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                                      const QString& targetDeviceId, const QString& policy,
                                      QObject* receiver, AckCb cb) = 0;
    virtual bool setRosterPanicMute(const QString& connectionId, bool muted, QObject* receiver,
                                    AckCb cb) = 0;
    virtual bool setCastOverlay(const QString& connectionId,
                                const models::CastOverlayRequest& request, QObject* receiver,
                                AckCb cb) = 0;
    virtual bool putHostToSleep(const QString& connectionId, QObject* receiver, AckCb cb) = 0;

  Q_SIGNALS:
    void poolChanged();
    void screenGrantChanged(const QString& connectionId);
    void screenEpochChanged(const QString& connectionId, std::uint32_t epoch);
    void connectionIdMigrated(const QString& oldId, const QString& newId);
};

} // namespace dish::source::screen
