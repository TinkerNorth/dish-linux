// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Production IScreenControlTransport adapter backed by WifiConnectionManager.
// Wraps every async callback with a QPointer<QObject> guard tied to `receiver`
// so destroying a composer coordinator cancels pending callback delivery.

#pragma once

#include "source/screen/IScreenControlTransport.h"

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::screen {

class ScreenControlGateway final : public IScreenControlTransport {
    Q_OBJECT

  public:
    explicit ScreenControlGateway(dish::net::WifiConnectionManager* wifi,
                                  QObject* parent = nullptr);
    ~ScreenControlGateway() override = default;

    std::vector<KnownSatellitePc> knownPcs() const override;
    std::optional<KnownSatellitePc> knownPc(const QString& connectionId) const override;
    bool supportsMultiStream(const QString& connectionId) const override;
    QString macAddressFor(const QString& connectionId) const override;
    QString knownIpFor(const QString& connectionId) const override;
    void connectIfKnown(const QString& connectionId) override;
    void connectSilentlyIfKnown(const QString& connectionId, bool releaseHold = false) override;
    void updateClientScreenEpoch(const QString& connectionId, std::uint32_t screenEpoch) override;

    bool fetchScreen(const QString& connectionId, const QString& acceptLanguage, QObject* receiver,
                     ScreenCb cb) override;
    bool writeScreen(const QString& connectionId, const models::ScreenWriteRequest& request,
                     const QString& acceptLanguage, QObject* receiver, ScreenCb cb) override;
    bool closeScreenApp(const QString& connectionId, const QString& appId,
                        const QString& acceptLanguage, bool force, QObject* receiver,
                        ScreenCb cb) override;
    bool fetchScreenTargets(const QString& connectionId, QObject* receiver,
                            ScreenTargetsCb cb) override;
    bool fetchScreenLibrary(const QString& connectionId, const QString& acceptLanguage,
                            const QString& etag, QObject* receiver, ScreenLibraryCb cb) override;
    bool fetchScreenAppArtWithMeta(const QString& connectionId, const QString& appId,
                                   const QString& variant, const QString& etag, QObject* receiver,
                                   ArtMetaCb cb) override;
    bool fetchScreenDisplays(const QString& connectionId, QObject* receiver,
                             ScreenDisplaysCb cb) override;
    bool fetchScreenStreams(const QString& connectionId, QObject* receiver,
                            MultiStreamListCb cb) override;
    bool createScreenStream(const QString& connectionId,
                            const models::MultiStreamCreateRequest& request,
                            const QString& acceptLanguage, QObject* receiver,
                            MultiStreamCb cb) override;
    bool patchScreenStream(const QString& connectionId, const QString& streamId,
                           const models::MultiStreamPatchRequest& request,
                           const QString& acceptLanguage, QObject* receiver,
                           MultiStreamCb cb) override;
    bool deleteScreenStream(const QString& connectionId, const QString& streamId, bool stopApp,
                            QObject* receiver, AckCb cb) override;
    bool setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                              const QString& targetDeviceId, const QString& policy,
                              QObject* receiver, AckCb cb) override;
    bool setRosterPanicMute(const QString& connectionId, bool muted, QObject* receiver,
                            AckCb cb) override;
    bool setCastOverlay(const QString& connectionId, const models::CastOverlayRequest& request,
                        QObject* receiver, AckCb cb) override;
    bool putHostToSleep(const QString& connectionId, QObject* receiver, AckCb cb) override;

  private:
    dish::net::WifiConnectionManager* wifi_ = nullptr;
};

} // namespace dish::source::screen
