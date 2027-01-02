// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "source/screen/IScreenControlTransport.h"

#include <QHash>
#include <QPointer>

#include <utility>
#include <vector>

namespace dish::test {

class FakeScreenControlTransport final : public source::screen::IScreenControlTransport {
  public:
    explicit FakeScreenControlTransport(QObject* parent = nullptr)
        : IScreenControlTransport(parent) {}

    struct PendingScreen {
        QString connectionId;
        QString acceptLanguage;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        ScreenCb cb;
    };
    struct PendingWrite {
        QString connectionId;
        models::ScreenWriteRequest request;
        QString acceptLanguage;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        ScreenCb cb;
    };
    struct PendingClose {
        QString connectionId;
        QString appId;
        bool force = false;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        ScreenCb cb;
    };
    struct PendingTargets {
        QString connectionId;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        ScreenTargetsCb cb;
    };
    struct PendingLibrary {
        QString connectionId;
        QString acceptLanguage;
        QString etag;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        ScreenLibraryCb cb;
    };
    struct PendingArt {
        QString connectionId;
        QString appId;
        QString variant;
        QString etag;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        ArtMetaCb cb;
    };
    struct PendingDisplays {
        QString connectionId;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        ScreenDisplaysCb cb;
    };
    struct PendingStreams {
        QString connectionId;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        MultiStreamListCb cb;
    };
    struct PendingCreate {
        QString connectionId;
        models::MultiStreamCreateRequest request;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        MultiStreamCb cb;
    };
    struct PendingPatch {
        QString connectionId;
        QString streamId;
        models::MultiStreamPatchRequest request;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        MultiStreamCb cb;
    };
    struct PendingDelete {
        QString connectionId;
        QString streamId;
        bool stopApp = false;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        AckCb cb;
    };
    struct PendingAck {
        QString kind;
        QString connectionId;
        QString detail;
        bool flag = false;
        bool hasReceiver = false;
        QPointer<QObject> receiver;
        AckCb cb;
    };

    std::vector<source::screen::KnownSatellitePc> pcs;
    QHash<QString, QString> macById;
    QHash<QString, QString> ipById;
    QHash<QString, std::uint32_t> clientEpochById;
    QStringList connectRequests;
    QStringList silentConnectRequests;
    QStringList silentConnectReleaseHolds;

    std::vector<PendingScreen> screenFetches;
    std::vector<PendingWrite> screenWrites;
    std::vector<PendingClose> closeApps;
    std::vector<PendingTargets> targetFetches;
    std::vector<PendingLibrary> libraryFetches;
    std::vector<PendingArt> artFetches;
    std::vector<PendingDisplays> displayFetches;
    std::vector<PendingStreams> streamListFetches;
    std::vector<PendingCreate> streamCreates;
    std::vector<PendingPatch> streamPatches;
    std::vector<PendingDelete> streamDeletes;
    std::vector<PendingAck> acks;

    bool acceptWrites = true;

    std::vector<source::screen::KnownSatellitePc> knownPcs() const override { return pcs; }
    std::optional<source::screen::KnownSatellitePc>
    knownPc(const QString& connectionId) const override {
        for (const auto& pc : pcs) {
            if (pc.id == connectionId) { return pc; }
        }
        return std::nullopt;
    }
    bool supportsMultiStream(const QString& connectionId) const override {
        const auto pc = knownPc(connectionId);
        return pc.has_value() && pc->speaksV8;
    }
    QString macAddressFor(const QString& connectionId) const override {
        return macById.value(connectionId);
    }
    QString knownIpFor(const QString& connectionId) const override {
        if (ipById.contains(connectionId)) { return ipById.value(connectionId); }
        const auto pc = knownPc(connectionId);
        return pc.has_value() ? pc->address : QString();
    }
    void connectIfKnown(const QString& connectionId) override {
        connectRequests.append(connectionId);
    }
    void connectSilentlyIfKnown(const QString& connectionId, bool releaseHold = false) override {
        silentConnectRequests.append(connectionId);
        if (releaseHold) { silentConnectReleaseHolds.append(connectionId); }
    }
    void updateClientScreenEpoch(const QString& connectionId, std::uint32_t epoch) override {
        clientEpochById.insert(connectionId, epoch);
    }

    bool fetchScreen(const QString& connectionId, const QString& acceptLanguage, QObject* receiver,
                     ScreenCb cb) override {
        if (!acceptWrites) { return false; }
        screenFetches.push_back(
            {connectionId, acceptLanguage, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool writeScreen(const QString& connectionId, const models::ScreenWriteRequest& request,
                     const QString& acceptLanguage, QObject* receiver, ScreenCb cb) override {
        if (!acceptWrites) { return false; }
        screenWrites.push_back(
            {connectionId, request, acceptLanguage, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool closeScreenApp(const QString& connectionId, const QString& appId, const QString&,
                        bool force, QObject* receiver, ScreenCb cb) override {
        if (!acceptWrites) { return false; }
        closeApps.push_back(
            {connectionId, appId, force, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool fetchScreenTargets(const QString& connectionId, QObject* receiver,
                            ScreenTargetsCb cb) override {
        if (!acceptWrites) { return false; }
        targetFetches.push_back({connectionId, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool fetchScreenLibrary(const QString& connectionId, const QString& acceptLanguage,
                            const QString& etag, QObject* receiver, ScreenLibraryCb cb) override {
        if (!acceptWrites) { return false; }
        libraryFetches.push_back(
            {connectionId, acceptLanguage, etag, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool fetchScreenAppArtWithMeta(const QString& connectionId, const QString& appId,
                                   const QString& variant, const QString& etag, QObject* receiver,
                                   ArtMetaCb cb) override {
        if (!acceptWrites) { return false; }
        artFetches.push_back(
            {connectionId, appId, variant, etag, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool fetchScreenDisplays(const QString& connectionId, QObject* receiver,
                             ScreenDisplaysCb cb) override {
        if (!acceptWrites) { return false; }
        displayFetches.push_back({connectionId, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool fetchScreenStreams(const QString& connectionId, QObject* receiver,
                            MultiStreamListCb cb) override {
        if (!acceptWrites) { return false; }
        streamListFetches.push_back({connectionId, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool createScreenStream(const QString& connectionId,
                            const models::MultiStreamCreateRequest& request, const QString&,
                            QObject* receiver, MultiStreamCb cb) override {
        if (!acceptWrites) { return false; }
        streamCreates.push_back(
            {connectionId, request, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool patchScreenStream(const QString& connectionId, const QString& streamId,
                           const models::MultiStreamPatchRequest& request, const QString&,
                           QObject* receiver, MultiStreamCb cb) override {
        if (!acceptWrites) { return false; }
        streamPatches.push_back(
            {connectionId, streamId, request, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool deleteScreenStream(const QString& connectionId, const QString& streamId, bool stopApp,
                            QObject* receiver, AckCb cb) override {
        if (!acceptWrites) { return false; }
        streamDeletes.push_back(
            {connectionId, streamId, stopApp, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool setStreamInputPolicy(const QString& connectionId, const QString& streamId,
                              const QString& targetDeviceId, const QString& policy,
                              QObject* receiver, AckCb cb) override {
        if (!acceptWrites) { return false; }
        acks.push_back({QStringLiteral("inputPolicy"), connectionId,
                        streamId + QLatin1Char(':') + targetDeviceId + QLatin1Char(':') + policy,
                        false, receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool setRosterPanicMute(const QString& connectionId, bool muted, QObject* receiver,
                            AckCb cb) override {
        if (!acceptWrites) { return false; }
        acks.push_back({QStringLiteral("panicMute"), connectionId, QString(), muted,
                        receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool setCastOverlay(const QString& connectionId, const models::CastOverlayRequest& request,
                        QObject* receiver, AckCb cb) override {
        if (!acceptWrites) { return false; }
        acks.push_back({QStringLiteral("castOverlay"), connectionId, request.mode, false,
                        receiver != nullptr, receiver, std::move(cb)});
        return true;
    }
    bool putHostToSleep(const QString& connectionId, QObject* receiver, AckCb cb) override {
        if (!acceptWrites) { return false; }
        acks.push_back({QStringLiteral("sleep"), connectionId, QString(), false,
                        receiver != nullptr, receiver, std::move(cb)});
        return true;
    }

    template <typename Pending, typename... Args>
    static bool deliverGuarded(Pending& pending, Args&&... args) {
        if (!pending.cb) { return false; }
        if (pending.hasReceiver && pending.receiver.isNull()) { return false; }
        auto cb = std::move(pending.cb);
        cb(std::forward<Args>(args)...);
        return true;
    }

    void emitPoolChanged() { Q_EMIT poolChanged(); }
    void emitScreenGrantChanged(const QString& id) { Q_EMIT screenGrantChanged(id); }
    void emitScreenEpochChanged(const QString& id, std::uint32_t epoch) {
        Q_EMIT screenEpochChanged(id, epoch);
    }
    void emitConnectionIdMigrated(const QString& oldId, const QString& newId) {
        Q_EMIT connectionIdMigrated(oldId, newId);
    }
};

} // namespace dish::test
