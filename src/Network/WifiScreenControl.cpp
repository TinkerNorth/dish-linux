// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "Network/WifiConnectionManager.h"

#include "Network/WifiConnectionHelpers.h"

#include <QPointer>
#include <QString>

#include <utility>

namespace dish::net {

bool WifiConnectionManager::fetchScreen(const QString& id, const QString& acceptLanguage,
                                        HTTPClient::ScreenCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->getScreen(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                     [this, id, client, cb = std::move(cb)](const models::ScreenResponse& resp) {
                         if (resp.unauthorized()) {
                             auto* const current = connections_.value(id, nullptr);
                             if (current != nullptr && current->client() == client) {
                                 onTerminalAuthFailure(current, id, ConnectIntent::RetryAfterDeath);
                             }
                         }
                         if (cb) { cb(resp); }
                     });
    return true;
}

bool WifiConnectionManager::writeScreen(const QString& id,
                                        const models::ScreenWriteRequest& request,
                                        const QString& acceptLanguage, HTTPClient::ScreenCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    if (request.isEmpty()) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->postScreen(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage, request,
                      [this, id, client, cb = std::move(cb)](const models::ScreenResponse& resp) {
                          if (resp.unauthorized()) {
                              auto* const current = connections_.value(id, nullptr);
                              if (current != nullptr && current->client() == client) {
                                  onTerminalAuthFailure(current, id,
                                                        ConnectIntent::RetryAfterDeath);
                              }
                          }
                          if (cb) { cb(resp); }
                      });
    return true;
}

bool WifiConnectionManager::closeScreenApp(const QString& id, const QString& appId,
                                           const QString& acceptLanguage, HTTPClient::ScreenCb cb,
                                           bool force) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted() || appId.isEmpty()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->deleteScreenApp(
        server.ip, server.httpPort, appId, deviceId_, creds->proof, acceptLanguage,
        [this, id, client, cb = std::move(cb)](const models::ScreenResponse& resp) {
            if (resp.unauthorized()) {
                auto* const current = connections_.value(id, nullptr);
                if (current != nullptr && current->client() == client) {
                    onTerminalAuthFailure(current, id, ConnectIntent::RetryAfterDeath);
                }
            }
            if (cb) { cb(resp); }
        },
        force);
    return true;
}

bool WifiConnectionManager::fetchScreenTargets(const QString& id, HTTPClient::ScreenTargetsCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    const auto client = conn->client();
    http_->getScreenTargets(
        server.ip, server.httpPort, deviceId_, creds->proof,
        [this, id, client, cb = std::move(cb)](const models::CastTargetsResponse& resp) {
            if (resp.unauthorized()) {
                auto* const current = connections_.value(id, nullptr);
                if (current != nullptr && current->client() == client) {
                    onTerminalAuthFailure(current, id, ConnectIntent::RetryAfterDeath);
                }
            }
            if (cb) { cb(resp); }
        });
    return true;
}

void WifiConnectionManager::updateClientScreenEpoch(const QString& id, std::uint32_t screenEpoch) {
    if (auto* conn = connections_.value(id, nullptr)) { conn->setClientScreenEpoch(screenEpoch); }
}

bool WifiConnectionManager::fetchScreenLibrary(const QString& id, const QString& acceptLanguage,
                                               const QString& etag,
                                               HTTPClient::ScreenLibraryCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenLibrary(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                            etag, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenAppArt(const QString& id, const QString& appId,
                                              const QString& variant, const QString& etag,
                                              HTTPClient::ArtCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenAppArt(server.ip, server.httpPort, appId, variant, deviceId_, creds->proof,
                           etag, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenAppArtWithMeta(const QString& id, const QString& appId,
                                                      const QString& variant, const QString& etag,
                                                      HTTPClient::ArtMetaCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenAppArtWithMeta(server.ip, server.httpPort, appId, variant, deviceId_,
                                   creds->proof, etag, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenDisplays(const QString& id,
                                                HTTPClient::ScreenDisplaysCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenDisplays(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::fetchScreenStreams(const QString& id,
                                               HTTPClient::MultiStreamListCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getScreenStreams(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::createScreenStream(const QString& id,
                                               const models::MultiStreamCreateRequest& request,
                                               const QString& acceptLanguage,
                                               HTTPClient::MultiStreamCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->createScreenStream(server.ip, server.httpPort, deviceId_, creds->proof, acceptLanguage,
                              request, std::move(cb));
    return true;
}

bool WifiConnectionManager::patchScreenStream(const QString& id, const QString& streamId,
                                              const models::MultiStreamPatchRequest& request,
                                              const QString& acceptLanguage,
                                              HTTPClient::MultiStreamCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->patchScreenStream(server.ip, server.httpPort, streamId, deviceId_, creds->proof,
                             acceptLanguage, request, std::move(cb));
    return true;
}

bool WifiConnectionManager::deleteScreenStream(const QString& id, const QString& streamId,
                                               bool stopApp, HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->deleteScreenStream(server.ip, server.httpPort, streamId, deviceId_, creds->proof,
                              stopApp, std::move(cb));
    return true;
}

bool WifiConnectionManager::setStreamInputPolicy(const QString& id, const QString& streamId,
                                                 const QString& targetDeviceId,
                                                 const QString& policy, HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->setStreamInputPolicy(server.ip, server.httpPort, streamId, targetDeviceId, policy,
                                deviceId_, creds->proof, std::move(cb));
    return true;
}

bool WifiConnectionManager::setRosterPanicMute(const QString& id, bool muted,
                                               HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->setRosterPanicMute(server.ip, server.httpPort, muted, deviceId_, creds->proof,
                              std::move(cb));
    return true;
}

bool WifiConnectionManager::setCastOverlay(const QString& id,
                                           const models::CastOverlayRequest& request,
                                           HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr || !conn->screenGranted()) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->setCastOverlay(server.ip, server.httpPort, request, deviceId_, creds->proof,
                          std::move(cb));
    return true;
}

bool WifiConnectionManager::putHostToSleep(const QString& id, HTTPClient::AckCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return false; }
    if (conn->state() != SessionState::Live && conn->state() != SessionState::Faltering) {
        return false;
    }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->postHostSleep(server.ip, server.httpPort, deviceId_, creds->proof, std::move(cb));
    return true;
}

QString WifiConnectionManager::macAddressFor(const QString& id) const {
    if (const auto* conn = connections_.value(id, nullptr)) {
        if (!conn->server().macAddress.isEmpty()) { return conn->server().macAddress; }
        if (const auto& caps = conn->lastCapabilities();
            caps.has_value() && !caps->macAddress.isEmpty()) {
            return caps->macAddress;
        }
    }
    for (const auto& r : store_->remembered()) {
        if (r.id == id && !r.macAddress.isEmpty()) { return r.macAddress; }
    }
    for (const auto& d : discovered_) {
        if (d.id() == id && !d.macAddress.isEmpty()) { return d.macAddress; }
    }
    return {};
}

void WifiConnectionManager::rememberMacAddress(const QString& id, const QString& macAddress) {
    const QString trimmed = macAddress.trimmed();
    if (id.isEmpty() || trimmed.isEmpty()) { return; }
    if (auto* conn = connections_.value(id, nullptr)) {
        auto srv = conn->server();
        if (srv.macAddress != trimmed) {
            srv.macAddress = trimmed;
            conn->updateServer(srv);
            if (isRemembered(id)) { store_->remember(srv); }
        }
    } else if (auto srv = resolveKnownServer(id); srv.has_value() && srv->macAddress != trimmed) {
        srv->macAddress = trimmed;
        if (isRemembered(id)) { store_->remember(*srv); }
    }
}

std::optional<std::array<std::uint8_t, 32>>
WifiConnectionManager::sessionPairingKey(const QString& id) const {
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return std::nullopt; }
    return creds->pairingKey;
}

std::optional<models::RememberedScreenGrant>
WifiConnectionManager::rememberedScreenGrant(const QString& id) const {
    return store_->facade().screenGrants().get(id);
}

bool WifiConnectionManager::fetchConnectionDiagnostics(const QString& id, int timeoutMs,
                                                       HTTPClient::RawCb cb) {
    const WifiConnection* conn = connections_.value(id, nullptr);
    if (conn == nullptr) { return false; }
    const bool live =
        conn->state() == SessionState::Live || conn->state() == SessionState::Faltering;
    const auto connId = conn->connectionId();
    if (!live || !connId.has_value()) { return false; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return false; }
    const models::DiscoveredServer server = conn->server();
    http_->getConnectionDiagnostics(server.ip, server.httpPort, *connId, deviceId_, creds->proof,
                                    timeoutMs, std::move(cb));
    return true;
}

void WifiConnectionManager::clearSessionRequests(const QString& id) {
    reconcileInFlight_.remove(id);
    pendingCapabilities_.remove(id);
    latestSlotRequests_.remove(id);
}

WifiConnectionManager::SlotRequest
WifiConnectionManager::beginSlotRequest(const WifiConnection& conn, const QString& connectionId,
                                        const QString& slotId, const int index) {
    const std::uint64_t generation = ++nextRequestGeneration_;
    latestSlotRequests_[conn.id()].insert(index, generation);
    return {conn.id(), connectionId, slotId, index, generation, conn.client()};
}

WifiConnection* WifiConnectionManager::currentSlotTarget(const SlotRequest& request) const {
    const auto latest = latestSlotRequests_.value(request.id).value(request.index);
    if (latest != request.generation) { return nullptr; }
    auto* const conn = connections_.value(request.id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return nullptr; }
    if (conn->client() != request.client || conn->connectionId() != request.connectionId) {
        return nullptr;
    }
    if (conn->slotIdForIndex(request.index) != request.slotId) { return nullptr; }
    return conn;
}

void WifiConnectionManager::syncSlot(const QString& id, const QString& slotId) {
    const auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    const auto descriptor = conn->descriptorFor(slotId);
    if (!descriptor.has_value()) { return; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const auto request = beginSlotRequest(*conn, *connId, slotId, descriptor->ctrlIdx);
    const models::DiscoveredServer server = conn->server();
    http_->putController(server.ip, server.httpPort, *connId, deviceId_, creds->proof, *descriptor,
                         [this, request](const models::ControllerPutResponse& resp) {
                             onSlotSynced(request, resp);
                         });
}

namespace {

const models::ControllerApplyDto* slotReplyFor(const models::ControllerPutResponse& resp,
                                               const int index) {
    if (!resp.reachable || resp.httpStatus < 200 || resp.httpStatus > 299) { return nullptr; }
    if (resp.error.has_value() || !resp.controller.has_value()) { return nullptr; }
    if (resp.controller->ctrlIdx != index || resp.controller->result.isEmpty()) { return nullptr; }
    return &*resp.controller;
}

models::ControllerApplyDto unreadableSlotResult(const int index) {
    models::ControllerApplyDto failed;
    failed.ctrlIdx = index;
    failed.resultCode = proto::kApplyUnknown;
    const auto name = proto::applyResultName(failed.resultCode);
    failed.result = QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size()));
    return failed;
}

} // namespace

void WifiConnectionManager::onSlotSynced(const SlotRequest& request,
                                         const models::ControllerPutResponse& resp) {
    auto* const conn = currentSlotTarget(request);
    if (conn == nullptr) { return; }
    if (resp.unauthorized()) {
        onTerminalAuthFailure(conn, request.id, ConnectIntent::RetryAfterDeath);
        return;
    }
    const auto* const result = slotReplyFor(resp, request.index);
    if (result == nullptr) {
        conn->applyResults({unreadableSlotResult(request.index)});
        return;
    }
    const bool wasUnavailable = conn->capabilitiesBackendAvailable() == std::optional<bool>(false);
    const bool preApplyProbe = pendingCapabilities_.contains(request.id);
    const bool failed = result->resultCode == proto::kApplyBackendUnavailable;
    const bool refresh = result->slotIsLive() && (wasUnavailable || preApplyProbe);
    conn->adoptEpoch(resp.epoch);
    conn->applyResults({*result});
    if (failed || refresh) { probeHostCapabilities(request.id, conn->server()); }
    // Only a session PUT computes the mouse grant.
    if (conn->wantsMouseControl() != conn->mouseControlGranted()) {
        reconcile(conn, conn->server());
    }
}

void WifiConnectionManager::deleteSlot(const QString& id, const int ctrlIdx) {
    const auto* const conn = connections_.value(id, nullptr);
    if (conn == nullptr || conn->state() != SessionState::Live) { return; }
    const auto connId = conn->connectionId();
    if (!connId.has_value()) { return; }
    const auto creds = credentialsFor(id);
    if (!creds.has_value()) { return; }
    const auto request = beginSlotRequest(*conn, *connId, {}, ctrlIdx);
    const models::DiscoveredServer server = conn->server();
    http_->deleteController(server.ip, server.httpPort, *connId, ctrlIdx, deviceId_, creds->proof,
                            [this, request](const models::ControllerPutResponse& resp) {
                                onSlotDeleted(request, resp);
                            });
}

void WifiConnectionManager::onSlotDeleted(const SlotRequest& request,
                                          const models::ControllerPutResponse& resp) {
    auto* const conn = currentSlotTarget(request);
    if (conn == nullptr || resp.error.has_value()) { return; }
    conn->adoptEpoch(resp.epoch);
}

} // namespace dish::net
