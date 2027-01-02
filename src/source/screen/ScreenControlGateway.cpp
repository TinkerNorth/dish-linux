// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenControlGateway.h"

#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "core/model/Protocol.h"

#include <QPointer>
#include <QSet>

#include <utility>

namespace dish::source::screen {

namespace {

template <typename Cb> auto receiverGuarded(QObject* receiver, Cb cb) {
    const bool hasReceiver = receiver != nullptr;
    return [guard = QPointer<QObject>(receiver), hasReceiver,
            cb = std::move(cb)](auto&&... args) mutable {
        if (!cb) { return; }
        if (hasReceiver && guard.isNull()) { return; }
        cb(std::forward<decltype(args)>(args)...);
    };
}

} // namespace

ScreenControlGateway::ScreenControlGateway(dish::net::WifiConnectionManager* wifi, QObject* parent)
    : IScreenControlTransport(parent), wifi_(wifi) {
    if (wifi_ != nullptr) {
        QObject::connect(wifi_, &net::WifiConnectionManager::poolChanged, this,
                         &IScreenControlTransport::poolChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenGrantChanged, this,
                         &IScreenControlTransport::screenGrantChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::screenEpochChanged, this,
                         &IScreenControlTransport::screenEpochChanged);
        QObject::connect(wifi_, &net::WifiConnectionManager::connectionIdMigrated, this,
                         &IScreenControlTransport::connectionIdMigrated);
    }
}

std::vector<KnownSatellitePc> ScreenControlGateway::knownPcs() const {
    std::vector<KnownSatellitePc> out;
    if (wifi_ == nullptr) { return out; }
    QSet<QString> seen;

    auto fillConn = [&](KnownSatellitePc& pc, const net::WifiConnection* conn) {
        if (conn != nullptr) {
            pc.live = conn->state() == net::SessionState::Live;
            pc.speaksV8 = proto::settledSpeaksV8(conn->settledProtocolVersion());
            pc.screenGrantAsked = conn->screenGrant().asked;
            pc.screenGrantedNow = conn->screenGrant().granted;
        }
        const auto remGrant = wifi_->rememberedScreenGrant(pc.id);
        pc.rememberedScreenGranted = remGrant.has_value() && remGrant->granted;
    };

    for (const auto& rem : wifi_->remembered()) {
        const QString id = rem.id;
        if (id.isEmpty() || seen.contains(id)) { continue; }
        seen.insert(id);
        const auto* conn = wifi_->get(id);
        KnownSatellitePc entry;
        entry.id = id;
        if (conn != nullptr) {
            entry.name = conn->server().name.isEmpty() ? rem.name : conn->server().name;
            entry.address = conn->server().ip.isEmpty() ? rem.ip : conn->server().ip;
        } else {
            entry.name = rem.name;
            entry.address = rem.ip;
        }
        if (entry.name.isEmpty()) { entry.name = entry.address; }
        fillConn(entry, conn);
        out.push_back(std::move(entry));
    }

    const auto& conns = wifi_->connections();
    for (auto it = conns.cbegin(); it != conns.cend(); ++it) {
        if (seen.contains(it.key()) || it.value() == nullptr) { continue; }
        seen.insert(it.key());
        const auto* conn = it.value();
        KnownSatellitePc entry;
        entry.id = it.key();
        entry.name = conn->server().name.isEmpty() ? conn->server().ip : conn->server().name;
        entry.address = conn->server().ip;
        fillConn(entry, conn);
        out.push_back(std::move(entry));
    }
    return out;
}

std::optional<KnownSatellitePc> ScreenControlGateway::knownPc(const QString& connectionId) const {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return std::nullopt; }
    for (const auto& pc : knownPcs()) {
        if (pc.id == connectionId) { return pc; }
    }
    return std::nullopt;
}

bool ScreenControlGateway::supportsMultiStream(const QString& connectionId) const {
    if (wifi_ == nullptr || connectionId.isEmpty()) { return false; }
    const auto* conn = wifi_->get(connectionId);
    return conn != nullptr && proto::settledSpeaksV8(conn->settledProtocolVersion());
}

QString ScreenControlGateway::macAddressFor(const QString& connectionId) const {
    return wifi_ != nullptr ? wifi_->macAddressFor(connectionId) : QString();
}

QString ScreenControlGateway::knownIpFor(const QString& connectionId) const {
    if (wifi_ == nullptr) { return {}; }
    if (const auto srv = wifi_->resolveKnownServer(connectionId)) { return srv->ip; }
    return {};
}

void ScreenControlGateway::connectIfKnown(const QString& connectionId) {
    if (wifi_ == nullptr) { return; }
    if (const auto srv = wifi_->resolveKnownServer(connectionId)) {
        wifi_->connectTo(*srv, net::ConnectIntent::UserInitiated);
    }
}

void ScreenControlGateway::connectSilentlyIfKnown(const QString& connectionId, bool releaseHold) {
    if (wifi_ == nullptr) { return; }
    if (releaseHold) { wifi_->releaseUserHold(connectionId); }
    if (const auto srv = wifi_->resolveKnownServer(connectionId)) {
        wifi_->connectTo(*srv, net::ConnectIntent::AutoReconnect);
    }
}

void ScreenControlGateway::updateClientScreenEpoch(const QString& connectionId,
                                                   std::uint32_t screenEpoch) {
    if (wifi_ != nullptr) { wifi_->updateClientScreenEpoch(connectionId, screenEpoch); }
}

bool ScreenControlGateway::fetchScreen(const QString& connectionId, const QString& acceptLanguage,
                                       QObject* receiver, ScreenCb cb) {
    return wifi_ != nullptr && wifi_->fetchScreen(connectionId, acceptLanguage,
                                                  receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::writeScreen(const QString& connectionId,
                                       const models::ScreenWriteRequest& request,
                                       const QString& acceptLanguage, QObject* receiver,
                                       ScreenCb cb) {
    return wifi_ != nullptr && wifi_->writeScreen(connectionId, request, acceptLanguage,
                                                  receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::closeScreenApp(const QString& connectionId, const QString& appId,
                                          const QString& acceptLanguage, bool force,
                                          QObject* receiver, ScreenCb cb) {
    return wifi_ != nullptr &&
           wifi_->closeScreenApp(connectionId, appId, acceptLanguage,
                                 receiverGuarded(receiver, std::move(cb)), force);
}

bool ScreenControlGateway::fetchScreenTargets(const QString& connectionId, QObject* receiver,
                                              ScreenTargetsCb cb) {
    return wifi_ != nullptr &&
           wifi_->fetchScreenTargets(connectionId, receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::fetchScreenLibrary(const QString& connectionId,
                                              const QString& acceptLanguage, const QString& etag,
                                              QObject* receiver, ScreenLibraryCb cb) {
    return wifi_ != nullptr && wifi_->fetchScreenLibrary(connectionId, acceptLanguage, etag,
                                                         receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::fetchScreenAppArtWithMeta(const QString& connectionId,
                                                     const QString& appId, const QString& variant,
                                                     const QString& etag, QObject* receiver,
                                                     ArtMetaCb cb) {
    return wifi_ != nullptr &&
           wifi_->fetchScreenAppArtWithMeta(connectionId, appId, variant, etag,
                                            receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::fetchScreenDisplays(const QString& connectionId, QObject* receiver,
                                               ScreenDisplaysCb cb) {
    return wifi_ != nullptr &&
           wifi_->fetchScreenDisplays(connectionId, receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::fetchScreenStreams(const QString& connectionId, QObject* receiver,
                                              MultiStreamListCb cb) {
    return wifi_ != nullptr &&
           wifi_->fetchScreenStreams(connectionId, receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::createScreenStream(const QString& connectionId,
                                              const models::MultiStreamCreateRequest& request,
                                              const QString& acceptLanguage, QObject* receiver,
                                              MultiStreamCb cb) {
    return wifi_ != nullptr && wifi_->createScreenStream(connectionId, request, acceptLanguage,
                                                         receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::patchScreenStream(const QString& connectionId, const QString& streamId,
                                             const models::MultiStreamPatchRequest& request,
                                             const QString& acceptLanguage, QObject* receiver,
                                             MultiStreamCb cb) {
    return wifi_ != nullptr &&
           wifi_->patchScreenStream(connectionId, streamId, request, acceptLanguage,
                                    receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::deleteScreenStream(const QString& connectionId, const QString& streamId,
                                              bool stopApp, QObject* receiver, AckCb cb) {
    return wifi_ != nullptr && wifi_->deleteScreenStream(connectionId, streamId, stopApp,
                                                         receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::setStreamInputPolicy(const QString& connectionId,
                                                const QString& streamId,
                                                const QString& targetDeviceId,
                                                const QString& policy, QObject* receiver,
                                                AckCb cb) {
    return wifi_ != nullptr &&
           wifi_->setStreamInputPolicy(connectionId, streamId, targetDeviceId, policy,
                                       receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::setRosterPanicMute(const QString& connectionId, bool muted,
                                              QObject* receiver, AckCb cb) {
    return wifi_ != nullptr &&
           wifi_->setRosterPanicMute(connectionId, muted, receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::setCastOverlay(const QString& connectionId,
                                          const models::CastOverlayRequest& request,
                                          QObject* receiver, AckCb cb) {
    return wifi_ != nullptr &&
           wifi_->setCastOverlay(connectionId, request, receiverGuarded(receiver, std::move(cb)));
}

bool ScreenControlGateway::putHostToSleep(const QString& connectionId, QObject* receiver,
                                          AckCb cb) {
    return wifi_ != nullptr &&
           wifi_->putHostToSleep(connectionId, receiverGuarded(receiver, std::move(cb)));
}

} // namespace dish::source::screen
