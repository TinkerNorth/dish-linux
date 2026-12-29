// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/CastSessionCoordinator.h"

#include "core/screen/ScreenDecisions.h"

#include <QPointer>

namespace dish::composer {

CastSessionCoordinator::CastSessionCoordinator(source::screen::IScreenControlTransport* transport,
                                               ScreenSessionRegistry* registry, QObject* parent)
    : QObject(parent), transport_(transport), registry_(registry) {}

QString CastSessionCoordinator::castTvNameFor(const QString& connectionId) const {
    if (registry_ == nullptr) { return {}; }
    const ScreenPcRecord* rec = registry_->find(connectionId);
    if (rec == nullptr || !rec->hasScreenState) { return {}; }
    return rec->lastState.video.on == QLatin1String("cast") ? rec->lastState.video.name : QString();
}

bool CastSessionCoordinator::castSentBySelfFor(const QString& connectionId) const {
    if (registry_ == nullptr) { return false; }
    const ScreenPcRecord* rec = registry_->find(connectionId);
    if (rec == nullptr || !rec->hasScreenState) { return false; }
    return rec->lastState.video.on == QLatin1String("cast") &&
           rec->lastState.video.sentBy == QLatin1String("self");
}

QString CastSessionCoordinator::castOverlayModeFor(const QString& connectionId) const {
    if (registry_ != nullptr) {
        if (const ScreenPcRecord* rec = registry_->find(connectionId);
            rec != nullptr && !rec->castOverlayMode.isEmpty()) {
            return rec->castOverlayMode;
        }
    }
    return QStringLiteral("intro");
}

void CastSessionCoordinator::refreshTargets(const QString& connectionId) {
    if (transport_ == nullptr || registry_ == nullptr || connectionId.isEmpty()) { return; }
    ScreenPcRecord& rec = registry_->ensure(connectionId);
    if (rec.targetFetchInFlight) { return; }
    rec.targetFetchInFlight = true;
    if (!rec.hasCastTargets || rec.castTargets.searching) {
        rec.scanningTargets = true;
        Q_EMIT stateChanged();
    }

    const bool sent =
        transport_->fetchScreenTargets(connectionId, this,
                                       [self = QPointer<CastSessionCoordinator>(this),
                                        connectionId](const models::CastTargetsResponse& resp) {
                                           auto* const s = self.data();
                                           if (s == nullptr || s->registry_ == nullptr) { return; }
                                           ScreenPcRecord& entry =
                                               s->registry_->ensure(connectionId);
                                           entry.targetFetchInFlight = false;
                                           if (resp.ok()) {
                                               entry.hasCastTargets = true;
                                               entry.castTargets = *resp.data;
                                               entry.scanningTargets = entry.castTargets.searching;
                                           } else {
                                               entry.scanningTargets = false;
                                           }
                                           Q_EMIT s->stateChanged();
                                       });
    if (!sent) {
        rec.targetFetchInFlight = false;
        rec.scanningTargets = false;
    }
}

void CastSessionCoordinator::setCastOverlay(const QString& connectionId, const QString& mode) {
    if (transport_ == nullptr || registry_ == nullptr || connectionId.isEmpty()) { return; }
    const auto wire = dish::screen::castOverlayWireToken(mode.toStdString());
    const QString norm = QString::fromUtf8(wire.data(), static_cast<qsizetype>(wire.size()));
    registry_->ensure(connectionId).castOverlayMode = norm;
    Q_EMIT stateChanged();
    transport_->setCastOverlay(connectionId, models::CastOverlayRequest{norm}, this,
                               [](int, bool, const QString&) {});
}

void CastSessionCoordinator::recordRequestedCastTarget(const QString& connectionId,
                                                       const QString& targetId) {
    if (registry_ == nullptr || connectionId.isEmpty()) { return; }
    ScreenPcRecord& rec = registry_->ensure(connectionId);
    rec.lastRequestedCastTargetId = targetId;
    rec.lastRequestedCastTargetName.clear();
    for (const auto& t : rec.castTargets.targets) {
        if (t.id == targetId) {
            rec.lastRequestedCastTargetName = t.name;
            break;
        }
    }
}

} // namespace dish::composer
