// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/MultiStreamMaps.h"

#include "core/screen/ScreenDecisions.h"

#include <QCoreApplication>

#include <algorithm>

namespace dish::qml {

namespace {

bool isDesktopAppDto(const models::ScreenAppDto& app) {
    return app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
}

QString localizedAppName(const models::ScreenAppDto& app) {
    if (isDesktopAppDto(app)) {
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Desktop");
    }
    return !app.name.isEmpty() ? app.name : app.id;
}

QVariantMap emptyMultiStreamStateMap(bool supported) {
    QVariantMap out;
    out.insert(QStringLiteral("supported"), supported);
    out.insert(QStringLiteral("streams"), QVariantList{});
    out.insert(QStringLiteral("sessions"), QVariantList{});
    out.insert(QStringLiteral("displays"), QVariantList{});
    out.insert(QStringLiteral("unusedPhysicalDisplays"), QVariantList{});
    out.insert(QStringLiteral("roster"), QVariantList{});
    out.insert(QStringLiteral("isAdmin"), false);
    out.insert(QStringLiteral("panicMuted"), false);
    out.insert(QStringLiteral("panicMutedGuests"), false);
    out.insert(QStringLiteral("panicMuteGuests"), false);
    out.insert(QStringLiteral("virtualDisplayAvailable"), false);
    out.insert(QStringLiteral("canJoinActiveStream"), false);
    out.insert(QStringLiteral("canStartSeparateScreen"), false);
    out.insert(QStringLiteral("canCreateVirtualDisplay"), false);
    out.insert(QStringLiteral("hasUnusedPhysicalDisplay"), false);
    out.insert(QStringLiteral("hasOtherViewer"), false);
    out.insert(QStringLiteral("activeStreamId"), QString());
    out.insert(QStringLiteral("activeDisplayId"), QString());
    out.insert(QStringLiteral("activeViewerCount"), 0);
    out.insert(QStringLiteral("separateScreenReason"), QString());
    out.insert(QStringLiteral("virtualDisplayUnavailableReason"), QString());
    out.insert(QStringLiteral("primaryCta"), QStringLiteral("play"));
    out.insert(QStringLiteral("secondaryCta"), QStringLiteral("none"));
    return out;
}

QString labelForMultiStreamDisplay(const composer::PcRecordView& pc, const QString& displayId,
                                   const QString& kind) {
    for (const auto& d : pc.displays) {
        if (d.id == displayId && !d.label.isEmpty()) { return d.label; }
    }
    return kind == QLatin1String("virtual")
               ? QCoreApplication::translate("dish::qml::PlayViewModel", "Virtual screen")
               : QCoreApplication::translate("dish::qml::PlayViewModel", "Primary screen");
}

QVariantList buildMultiStreamViewers(const models::MultiStreamInfoDto& st, bool isOwn) {
    QVariantList streamViewers;
    if (!st.viewers.isEmpty()) {
        for (const auto& v : st.viewers) {
            QVariantMap vm;
            vm.insert(QStringLiteral("deviceId"), v.deviceId);
            vm.insert(QStringLiteral("deviceName"), v.deviceName);
            vm.insert(QStringLiteral("role"), v.role);
            vm.insert(QStringLiteral("inputPolicy"), v.inputPolicy);
            vm.insert(QStringLiteral("isSelf"), v.isSelf);
            vm.insert(QStringLiteral("isOwner"), v.isOwner);
            vm.insert(QStringLiteral("streamId"), v.streamId.isEmpty() ? st.streamId : v.streamId);
            vm.insert(QStringLiteral("displayId"),
                      v.displayId.isEmpty() ? st.displayId : v.displayId);
            streamViewers.push_back(vm);
        }
        return streamViewers;
    }

    QVariantMap vm;
    vm.insert(QStringLiteral("deviceId"), st.ownerDeviceId);
    vm.insert(
        QStringLiteral("deviceName"),
        !st.ownerDeviceName.isEmpty()
            ? st.ownerDeviceName
            : (isOwn ? QCoreApplication::translate("dish::qml::PlayViewModel", "This device")
                     : QCoreApplication::translate("dish::qml::PlayViewModel", "Another device")));
    vm.insert(QStringLiteral("role"), st.ownerRole);
    vm.insert(QStringLiteral("inputPolicy"), st.inputPolicy);
    vm.insert(QStringLiteral("isSelf"), isOwn);
    vm.insert(QStringLiteral("isOwner"), true);
    vm.insert(QStringLiteral("streamId"), st.streamId);
    vm.insert(QStringLiteral("displayId"), st.displayId);
    streamViewers.push_back(vm);
    return streamViewers;
}

QVariantList buildMultiStreamEntries(const composer::PcRecordView& pc, QString& ownPolicy) {
    QVariantList streamsList;
    for (const auto& st : pc.multiStreams) {
        const bool isOwn = st.isOwnStream || (!pc.activeMultiStreamId.isEmpty() &&
                                              st.streamId == pc.activeMultiStreamId);
        if (isOwn && !st.inputPolicy.isEmpty()) { ownPolicy = st.inputPolicy; }
        const QVariantList streamViewers = buildMultiStreamViewers(st, isOwn);

        QVariantMap m;
        m.insert(QStringLiteral("streamId"), st.streamId);
        m.insert(QStringLiteral("displayId"), st.displayId);
        m.insert(QStringLiteral("displayKind"), st.displayKind);
        m.insert(QStringLiteral("displayLabel"),
                 labelForMultiStreamDisplay(pc, st.displayId, st.displayKind));
        m.insert(QStringLiteral("appId"), st.appId);
        m.insert(QStringLiteral("appName"), st.appName);
        m.insert(QStringLiteral("ownerDeviceId"), st.ownerDeviceId);
        m.insert(QStringLiteral("ownerDeviceName"), st.ownerDeviceName);
        m.insert(QStringLiteral("inputPolicy"), st.inputPolicy);
        m.insert(QStringLiteral("audioRoute"), st.audioRoute);
        m.insert(QStringLiteral("viewerCount"),
                 std::max(st.viewerCount, static_cast<int>(streamViewers.size())));
        m.insert(QStringLiteral("viewers"), streamViewers);
        m.insert(QStringLiteral("isOwnStream"), isOwn);
        m.insert(QStringLiteral("canJoin"), st.canJoin);
        m.insert(QStringLiteral("canTakeOver"), st.canTakeOver || pc.isAdmin);
        streamsList.push_back(m);
    }
    return streamsList;
}

QVariantList buildMultiStreamSessions(const composer::PcRecordView& pc) {
    QVariantList sessionsList;
    for (const auto& s : pc.sessions) {
        QVariantMap sm;
        sm.insert(QStringLiteral("displayId"), s.displayId);
        sm.insert(QStringLiteral("displayLabel"),
                  !s.displayLabel.isEmpty()
                      ? s.displayLabel
                      : labelForMultiStreamDisplay(pc, s.displayId, s.displayKind));
        sm.insert(QStringLiteral("displayKind"), s.displayKind);
        sm.insert(QStringLiteral("appId"), s.appId);
        sm.insert(QStringLiteral("appName"), s.appName);
        sm.insert(QStringLiteral("appState"), s.appState);
        sm.insert(QStringLiteral("viewerCount"), s.viewerCount);
        sm.insert(QStringLiteral("joinable"), s.joinable);
        sm.insert(QStringLiteral("isOwn"), s.isOwn);
        sm.insert(QStringLiteral("hasAudio"), s.hasAudio);
        sm.insert(QStringLiteral("includesCast"), s.includesCast);
        sm.insert(QStringLiteral("castTargetName"), s.castTargetName);
        sessionsList.push_back(sm);
    }
    return sessionsList;
}

QVariantList buildMultiStreamDisplays(const composer::PcRecordView& pc,
                                      QVariantList& unusedPhysicalOut) {
    QVariantList displaysList;
    for (const auto& d : pc.displays) {
        QVariantMap dm;
        dm.insert(QStringLiteral("id"), d.id);
        dm.insert(QStringLiteral("label"), d.label);
        dm.insert(QStringLiteral("kind"), d.kind);
        dm.insert(QStringLiteral("width"), d.width);
        dm.insert(QStringLiteral("height"), d.height);
        dm.insert(QStringLiteral("refreshHz"), d.refreshHz);
        dm.insert(QStringLiteral("hdr10"), d.hdr10);
        dm.insert(QStringLiteral("primary"), d.primary);
        dm.insert(QStringLiteral("attachCount"), d.attachCount);
        dm.insert(QStringLiteral("inUse"), d.inUse);
        displaysList.push_back(dm);
        if (d.kind == QLatin1String("physical") && d.attachCount == 0 && !d.inUse) {
            unusedPhysicalOut.push_back(dm);
        }
    }
    return displaysList;
}

QVariantList buildMultiStreamRoster(const composer::PcRecordView& pc, QString& ownPolicy) {
    QVariantList rosterList;
    for (const auto& r : pc.roster) {
        if (r.isSelf) { ownPolicy = r.inputPolicy; }
        QVariantMap rm;
        rm.insert(QStringLiteral("deviceId"), r.deviceId);
        rm.insert(QStringLiteral("deviceName"), r.deviceName);
        rm.insert(QStringLiteral("role"), r.role);
        rm.insert(QStringLiteral("inputPolicy"), r.inputPolicy);
        rm.insert(QStringLiteral("isSelf"), r.isSelf);
        rm.insert(QStringLiteral("isOwner"), r.isOwner);
        rm.insert(QStringLiteral("streamId"), r.streamId);
        rm.insert(QStringLiteral("displayId"), r.displayId);
        rm.insert(QStringLiteral("platform"), r.platform);
        rosterList.push_back(rm);
    }
    return rosterList;
}

QVariantMap buildVddMap(const composer::PcRecordView& pc) {
    QVariantMap vddMap;
    vddMap.insert(QStringLiteral("id"), pc.vdd.id);
    vddMap.insert(QStringLiteral("installed"), pc.vdd.installed);
    vddMap.insert(QStringLiteral("version"), pc.vdd.version);
    vddMap.insert(QStringLiteral("bundledVersion"), pc.vdd.bundledVersion);
    vddMap.insert(QStringLiteral("versionState"), pc.vdd.versionState);
    vddMap.insert(QStringLiteral("ready"), reducer::isVirtualDisplayDriverReady(pc.msState.vdd));
    vddMap.insert(QStringLiteral("maxDisplays"), pc.vdd.maxDisplays);
    return vddMap;
}

void populateMultiStreamFlags(QVariantMap& out, const composer::PcRecordView& pc,
                              const QString& activeDisplayId, bool hasUnusedPhysical,
                              const QString& ownPolicy) {
    out.insert(QStringLiteral("isAdmin"), pc.isAdmin);
    out.insert(QStringLiteral("panicMuted"), pc.panicMuteGuests);
    out.insert(QStringLiteral("panicMutedGuests"), pc.panicMuteGuests);
    out.insert(QStringLiteral("panicMuteGuests"), pc.panicMuteGuests);
    out.insert(QStringLiteral("virtualDisplayAvailable"), pc.canCreateVirtualDisplay);
    out.insert(QStringLiteral("canJoinActiveStream"),
               pc.canJoinActiveStream || pc.hasOtherViewer || !activeDisplayId.isEmpty());
    out.insert(QStringLiteral("canStartSeparateScreen"),
               reducer::canStartSeparateScreenFor(pc.msState));
    out.insert(QStringLiteral("canCreateVirtualDisplay"), pc.canCreateVirtualDisplay);
    out.insert(QStringLiteral("hasUnusedPhysicalDisplay"),
               pc.hasUnusedPhysicalDisplay || hasUnusedPhysical);
    out.insert(QStringLiteral("maxVirtualDisplays"), pc.maxVirtualDisplays);
    out.insert(QStringLiteral("activeVirtualDisplays"), pc.activeVirtualDisplays);
    out.insert(QStringLiteral("activeViewerCount"), pc.activeViewerCount);
    out.insert(QStringLiteral("hasOtherViewer"), pc.hasOtherViewer);
    out.insert(QStringLiteral("activeStreamId"), pc.activeMultiStreamId);
    out.insert(QStringLiteral("activeDisplayId"), activeDisplayId);
    out.insert(QStringLiteral("separateScreenReason"), pc.separateScreenReason);
    out.insert(QStringLiteral("virtualDisplayUnavailableReason"),
               pc.virtualDisplayUnavailableReason);
    out.insert(QStringLiteral("ownInputPolicy"), ownPolicy);
}

} // namespace

QString multiStreamCtaToken(reducer::StreamCtaKind kind) {
    switch (kind) {
    case reducer::StreamCtaKind::Play:
        return QStringLiteral("play");
    case reducer::StreamCtaKind::JoinStream:
        return QStringLiteral("joinStream");
    case reducer::StreamCtaKind::StartNewScreen:
        return QStringLiteral("startNewScreen");
    case reducer::StreamCtaKind::ReturnToStream:
        return QStringLiteral("returnToStream");
    case reducer::StreamCtaKind::LeaveStream:
        return QStringLiteral("leaveStream");
    case reducer::StreamCtaKind::OpenRemote:
        return QStringLiteral("openRemote");
    case reducer::StreamCtaKind::PullHere:
        return QStringLiteral("pullHere");
    case reducer::StreamCtaKind::StopCasting:
        return QStringLiteral("stopCasting");
    case reducer::StreamCtaKind::None:
        break;
    }
    return QStringLiteral("none");
}

QVariantList projectActiveCastSessions(const std::vector<composer::PcRecordView>& pcs) {
    QVariantList out;
    for (const auto& pc : pcs) {
        if (pc.isMoonlight || !pc.hasScreenState ||
            pc.lastState.video.on != QLatin1String("cast")) {
            continue;
        }
        QVariantMap row;
        row.insert(QStringLiteral("connectionId"), pc.connectionId);
        row.insert(QStringLiteral("pcName"), pc.name);
        row.insert(QStringLiteral("tvName"), pc.lastState.video.name);
        row.insert(QStringLiteral("targetId"), pc.lastState.video.target);
        row.insert(QStringLiteral("sentBySelf"),
                   pc.lastState.video.sentBy == QLatin1String("self"));
        QString appName;
        if (pc.lastState.app.has_value()) {
            const QString aid = pc.lastState.app->id;
            for (const auto& a : pc.lastState.apps) {
                if (a.id == aid) {
                    appName = localizedAppName(a);
                    break;
                }
            }
            if (appName.isEmpty() && aid == QLatin1String("desktop")) {
                appName = QCoreApplication::translate("dish::qml::PlayViewModel", "Desktop");
            }
        }
        row.insert(QStringLiteral("appName"), appName);
        row.insert(QStringLiteral("overlayMode"), pc.castOverlayMode);
        row.insert(QStringLiteral("soundHereOn"),
                   pc.snapshot.audioRoute == dish::screen::AudioRoute::Device &&
                       dish::screen::effectiveAudioOn(pc.snapshot) == dish::screen::PlaceOn::Self);
        out.push_back(row);
    }
    return out;
}

QVariantMap projectMultiStreamState(bool supported,
                                    const std::optional<composer::PcRecordView>& pc) {
    if (!supported || !pc.has_value()) { return emptyMultiStreamStateMap(supported); }

    QString ownPolicy = QStringLiteral("interactive");
    QVariantList unusedPhysicalList;
    const QVariantList streamsList = buildMultiStreamEntries(*pc, ownPolicy);
    const QVariantList sessionsList = buildMultiStreamSessions(*pc);
    const QVariantList displaysList = buildMultiStreamDisplays(*pc, unusedPhysicalList);
    const QVariantList rosterList = buildMultiStreamRoster(*pc, ownPolicy);
    const QString activeDisplayId =
        QString::fromStdString(reducer::findPrimaryActiveDisplayId(pc->msState));

    QVariantMap out;
    out.insert(QStringLiteral("supported"), supported);
    out.insert(QStringLiteral("streams"), streamsList);
    out.insert(QStringLiteral("sessions"), sessionsList);
    out.insert(QStringLiteral("displays"), displaysList);
    out.insert(QStringLiteral("unusedPhysicalDisplays"), unusedPhysicalList);
    out.insert(QStringLiteral("roster"), rosterList);
    out.insert(QStringLiteral("vdd"), buildVddMap(*pc));
    populateMultiStreamFlags(out, *pc, activeDisplayId, !unusedPhysicalList.isEmpty(), ownPolicy);
    out.insert(QStringLiteral("primaryCta"), multiStreamCtaToken(pc->cta.primary));
    out.insert(QStringLiteral("secondaryCta"), multiStreamCtaToken(pc->cta.secondary));
    return out;
}

} // namespace dish::qml
