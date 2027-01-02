// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/PlayViewMaps.h"

#include "core/model/Protocol.h"
#include "qml/MultiStreamMaps.h"
#include "source/screen/AppArtCache.h"

#include <QCoreApplication>

#include <algorithm>
#include <atomic>

namespace dish::qml {

namespace {

QString statusToneString(dish::screen::PlayStatusTone tone) {
    switch (tone) {
    case dish::screen::PlayStatusTone::Success:
        return QStringLiteral("success");
    case dish::screen::PlayStatusTone::Primary:
        return QStringLiteral("primary");
    case dish::screen::PlayStatusTone::OnSurface:
        return QStringLiteral("onSurface");
    case dish::screen::PlayStatusTone::Warning:
        return QStringLiteral("warning");
    case dish::screen::PlayStatusTone::Error:
        return QStringLiteral("error");
    case dish::screen::PlayStatusTone::Muted:
        return QStringLiteral("muted");
    }
    return QStringLiteral("muted");
}

QString pillSoundActionString(dish::screen::PlayPillSoundAction a) {
    switch (a) {
    case dish::screen::PlayPillSoundAction::Mute:
        return QStringLiteral("mute");
    case dish::screen::PlayPillSoundAction::Unmute:
        return QStringLiteral("unmute");
    case dish::screen::PlayPillSoundAction::SoundWithScreen:
        return QStringLiteral("soundWithScreen");
    case dish::screen::PlayPillSoundAction::SoundHere:
        return QStringLiteral("soundHere");
    case dish::screen::PlayPillSoundAction::SoundNotSupported:
        return QStringLiteral("soundNotSupported");
    case dish::screen::PlayPillSoundAction::None:
        break;
    }
    return QStringLiteral("none");
}

QString pipelineDisplayToken(dish::screen::PipelineDisplayKind k) {
    switch (k) {
    case dish::screen::PipelineDisplayKind::VirtualDisplay:
        return QStringLiteral("virtualDisplay");
    case dish::screen::PipelineDisplayKind::PhysicalMonitor:
        return QStringLiteral("physicalMonitor");
    case dish::screen::PipelineDisplayKind::Unknown:
        break;
    }
    return {};
}

QString pipelineDynamicRangeToken(dish::screen::PipelineDynamicRange r) {
    switch (r) {
    case dish::screen::PipelineDynamicRange::Hdr10:
        return QStringLiteral("hdr10");
    case dish::screen::PipelineDynamicRange::Sdr:
        return QStringLiteral("sdr");
    case dish::screen::PipelineDynamicRange::Unknown:
        break;
    }
    return {};
}

QString pipelineSoundToken(dish::screen::PipelineSoundKind k) {
    switch (k) {
    case dish::screen::PipelineSoundKind::VirtualSound:
        return QStringLiteral("virtualSound");
    case dish::screen::PipelineSoundKind::SharedSpeakers:
        return QStringLiteral("sharedSpeakers");
    case dish::screen::PipelineSoundKind::Unknown:
        break;
    }
    return {};
}

QString appKindGlyph(const QString& kind, const QString& id) {
    if (kind == QLatin1String("desktop") || id == QLatin1String("desktop")) {
        return QStringLiteral("app-desktop");
    }
    if (kind == QLatin1String("steam") || id.startsWith(QLatin1String("steam"))) {
        return QStringLiteral("app-steam");
    }
    if (kind == QLatin1String("library") || kind == QLatin1String("playnite")) {
        return QStringLiteral("app-library");
    }
    return QStringLiteral("app");
}

bool isDesktopAppDto(const models::ScreenAppDto& app) {
    return app.kind == QLatin1String("desktop") || app.id == QLatin1String("desktop");
}

QString localizedAppName(const models::ScreenAppDto& app) {
    if (isDesktopAppDto(app)) {
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Desktop");
    }
    return !app.name.isEmpty() ? app.name : app.id;
}

QString localizedLibraryItemName(const composer::LibraryAppItem& item) {
    if (item.isDesktop) {
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Desktop");
    }
    return !item.name.isEmpty() ? item.name : item.appId;
}

QString channelLayoutLabel(int ch) {
    if (ch >= 8) { return QStringLiteral("7.1"); }
    if (ch >= 6) { return QStringLiteral("5.1"); }
    return QStringLiteral("2.0");
}

QVariantMap projectMoonlightPlayCard(const composer::MultiStreamController* controller,
                                     const composer::PcRecordView& pc, bool mlOpen,
                                     const QString& openConn, const QString& openApp) {
    const auto items = controller->sortedAppsFor(pc.connectionId);
    QVariantList tiles;
    constexpr int kMaxSlots = 3;
    const bool overflow = static_cast<int>(items.size()) > kMaxSlots;
    const int directCount = overflow ? (kMaxSlots - 1) : static_cast<int>(items.size());
    for (int i = 0; i < directCount; ++i) {
        const auto& item = items[static_cast<std::size_t>(i)];
        QVariantMap tile;
        tile.insert(QStringLiteral("appId"), item.appId);
        tile.insert(QStringLiteral("name"), localizedLibraryItemName(item));
        tile.insert(QStringLiteral("glyph"), appKindGlyph(item.kind, item.appId));
        tile.insert(QStringLiteral("running"), false);
        tile.insert(QStringLiteral("closing"), false);
        tile.insert(QStringLiteral("selected"),
                    mlOpen && openConn == pc.connectionId && openApp == item.appId);
        tile.insert(QStringLiteral("allApps"), false);
        tile.insert(QStringLiteral("hasArt"), item.hasArt);
        tile.insert(QStringLiteral("artUrl"), item.hasArt ? item.artUrl : QString());
        tiles.push_back(tile);
    }
    if (tiles.isEmpty()) {
        QVariantMap desktopTile;
        desktopTile.insert(QStringLiteral("appId"), pc.moonlightLastAppId.isEmpty()
                                                        ? QStringLiteral("1")
                                                        : pc.moonlightLastAppId);
        desktopTile.insert(QStringLiteral("name"),
                           pc.moonlightLastAppName.isEmpty()
                               ? QCoreApplication::translate("dish::qml::PlayViewModel", "Desktop")
                               : pc.moonlightLastAppName);
        desktopTile.insert(QStringLiteral("glyph"), QStringLiteral("app-desktop"));
        desktopTile.insert(QStringLiteral("running"), false);
        desktopTile.insert(QStringLiteral("closing"), false);
        desktopTile.insert(QStringLiteral("selected"), mlOpen && openConn == pc.connectionId);
        desktopTile.insert(QStringLiteral("allApps"), false);
        tiles.push_back(desktopTile);
    } else if (overflow) {
        QVariantMap allTile;
        allTile.insert(QStringLiteral("appId"), QStringLiteral("__all_apps__"));
        allTile.insert(QStringLiteral("name"),
                       QCoreApplication::translate("dish::qml::PlayViewModel", "All apps"));
        allTile.insert(QStringLiteral("glyph"), QStringLiteral("apps"));
        allTile.insert(QStringLiteral("running"), false);
        allTile.insert(QStringLiteral("closing"), false);
        allTile.insert(QStringLiteral("selected"), false);
        allTile.insert(QStringLiteral("allApps"), true);
        tiles.push_back(allTile);
    }

    const bool showingHere = mlOpen && openConn == pc.connectionId;
    const bool online = pc.live;
    const bool wakingOffline = !showingHere && !online && pc.waking;
    const bool wakeTimedOutOffline = !showingHere && !online && !pc.waking && pc.wakeTimedOut;
    QString statusText;
    if (wakingOffline) {
        statusText = pc.wakeStillWaiting ? QCoreApplication::translate("dish::qml::PlayViewModel",
                                                                       "Still waiting for the PC")
                                         : QCoreApplication::translate("PcDetailPage", "Waking…");
    } else if (wakeTimedOutOffline) {
        statusText = QCoreApplication::translate(
                         "dish::qml::PlayViewModel",
                         "%1 didn't wake up. Check Wake-on-LAN in BIOS or Windows network "
                         "settings.")
                         .arg(pc.name);
    } else if (showingHere) {
        statusText = QCoreApplication::translate("dish::qml::PlayViewModel", "Showing here");
    } else if (online) {
        statusText = QCoreApplication::translate("dish::qml::PlayViewModel", "Ready");
    } else {
        statusText = QCoreApplication::translate("dish::qml::PlayViewModel", "Saved");
    }
    const QString statusTone =
        wakingOffline ? QStringLiteral("muted")
                      : (wakeTimedOutOffline ? QStringLiteral("warning")
                                             : (showingHere ? QStringLiteral("primary")
                                                            : (online ? QStringLiteral("success")
                                                                      : QStringLiteral("muted"))));
    const QString fixText =
        wakingOffline ? QCoreApplication::translate("PcDetailPage", "Cancel")
                      : (wakeTimedOutOffline
                             ? QCoreApplication::translate("dish::qml::PlayViewModel", "Try again")
                             : QString());
    const QString fixAction = wakingOffline
                                  ? QStringLiteral("cancelWake")
                                  : (wakeTimedOutOffline ? QStringLiteral("wake") : QString());

    QVariantMap card;
    card.insert(QStringLiteral("connectionId"), pc.connectionId);
    card.insert(QStringLiteral("name"), pc.name);
    card.insert(QStringLiteral("kindLabel"), moonlightVendorDisplayLabel(pc.moonlightVendor));
    card.insert(QStringLiteral("address"), pc.address);
    card.insert(QStringLiteral("glyphName"), QStringLiteral("satellite"));
    card.insert(QStringLiteral("statusText"), statusText);
    card.insert(QStringLiteral("statusTone"), statusTone);
    card.insert(QStringLiteral("statusSpinner"), wakingOffline);
    card.insert(QStringLiteral("tilesEnabled"), !wakingOffline);
    card.insert(QStringLiteral("tiles"), tiles);
    card.insert(QStringLiteral("showSoundHere"), false);
    card.insert(QStringLiteral("soundHereOn"), false);
    card.insert(QStringLiteral("soundHereDisabled"), false);
    card.insert(QStringLiteral("soundOffEverywhere"), false);
    card.insert(QStringLiteral("showStop"), showingHere);
    card.insert(QStringLiteral("actionsEnabled"), showingHere);
    card.insert(QStringLiteral("fixText"), fixText);
    card.insert(QStringLiteral("fixAction"), fixAction);
    card.insert(QStringLiteral("fixFilled"), wakingOffline);
    card.insert(QStringLiteral("showingHere"), showingHere);
    card.insert(QStringLiteral("canShowHere"), false);
    card.insert(QStringLiteral("canSoundWithScreen"), false);
    card.insert(QStringLiteral("primaryCta"),
                showingHere ? QStringLiteral("returnToStream") : QStringLiteral("play"));
    card.insert(QStringLiteral("secondaryCta"),
                showingHere ? QStringLiteral("leaveStream") : QStringLiteral("none"));
    card.insert(QStringLiteral("canJoinStream"), false);
    card.insert(QStringLiteral("canStartNewScreen"), false);
    card.insert(QStringLiteral("canReturnToStream"), showingHere);
    card.insert(QStringLiteral("canLeaveStream"), showingHere);
    card.insert(QStringLiteral("hasOtherViewer"), false);
    card.insert(QStringLiteral("isMoonlight"), true);
    card.insert(QStringLiteral("canWake"), pc.canWake);
    card.insert(QStringLiteral("waking"), pc.waking);
    card.insert(QStringLiteral("wakeStillWaiting"), pc.wakeStillWaiting);
    card.insert(QStringLiteral("wakeTimedOut"), pc.wakeTimedOut);
    return card;
}

QVariantList buildSatelliteCardTiles(const composer::PcRecordView& pc,
                                     const std::shared_ptr<source::screen::AppArtCache>& artCache,
                                     const QString& currentAppId, bool showRunningDots) {
    const QList<models::ScreenAppDto>& apps =
        (pc.hasScreenState && !pc.lastState.apps.isEmpty()) ? pc.lastState.apps : pc.rememberedApps;
    QVariantList tiles;
    constexpr int kMaxSlots = 3;
    const bool overflow = apps.size() > kMaxSlots;
    const int directCount = overflow ? (kMaxSlots - 1) : static_cast<int>(apps.size());
    for (int i = 0; i < directCount; ++i) {
        const auto& app = apps[i];
        const bool isClosing = pc.closingAppId.has_value() && *pc.closingAppId == app.id;
        QVariantMap tile;
        tile.insert(QStringLiteral("appId"), app.id);
        tile.insert(QStringLiteral("name"), localizedAppName(app));
        tile.insert(QStringLiteral("glyph"), appKindGlyph(app.kind, app.id));
        tile.insert(QStringLiteral("running"),
                    showRunningDots && !isDesktopAppDto(app) && app.running);
        tile.insert(QStringLiteral("closing"), isClosing);
        tile.insert(QStringLiteral("selected"), !currentAppId.isEmpty() && currentAppId == app.id);
        tile.insert(QStringLiteral("allApps"), false);
        const bool cachedThumb =
            artCache != nullptr &&
            artCache->hasCachedArt(pc.connectionId, app.id, QStringLiteral("cover"));
        tile.insert(QStringLiteral("hasArt"), cachedThumb);
        tile.insert(QStringLiteral("artUrl"),
                    cachedThumb
                        ? artCache->imageUrl(pc.connectionId, app.id, QStringLiteral("cover"))
                        : QString());
        tiles.push_back(tile);
    }
    if (overflow) {
        bool hiddenRunning = false;
        bool hiddenSelected = false;
        for (int i = directCount; i < apps.size(); ++i) {
            if (showRunningDots && !isDesktopAppDto(apps[i]) && apps[i].running) {
                hiddenRunning = true;
            }
            if (!currentAppId.isEmpty() && currentAppId == apps[i].id) { hiddenSelected = true; }
        }
        QVariantMap allTile;
        allTile.insert(QStringLiteral("appId"), QStringLiteral("__all_apps__"));
        allTile.insert(QStringLiteral("name"),
                       QCoreApplication::translate("dish::qml::PlayViewModel", "All apps"));
        allTile.insert(QStringLiteral("glyph"), QStringLiteral("apps"));
        allTile.insert(QStringLiteral("running"), hiddenRunning);
        allTile.insert(QStringLiteral("closing"), false);
        allTile.insert(QStringLiteral("selected"), hiddenSelected);
        allTile.insert(QStringLiteral("allApps"), true);
        tiles.push_back(allTile);
    }
    return tiles;
}

QVariantMap projectSatellitePlayCard(const composer::PcRecordView& pc,
                                     const std::shared_ptr<source::screen::AppArtCache>& artCache,
                                     bool satOpen, const QString& openConn) {
    const auto videoPlace = dish::screen::effectiveVideoOn(pc.snapshot);
    const QString currentAppId = (pc.hasScreenState && pc.lastState.app.has_value() &&
                                  videoPlace != dish::screen::PlaceOn::None)
                                     ? pc.lastState.app->id
                                     : QString();
    const bool showRunningDots =
        pc.snapshot.connection == dish::screen::PcConnectionIssue::Connected ||
        pc.snapshot.connection == dish::screen::PcConnectionIssue::Faltering;
    const QVariantList tiles = buildSatelliteCardTiles(pc, artCache, currentAppId, showRunningDots);

    bool fixTonal = false;
    const bool wakingOffline = !pc.live && pc.waking;
    const bool wakeTimedOutOffline = !pc.live && !pc.waking && pc.wakeTimedOut;
    const QString fixText =
        wakingOffline ? QCoreApplication::translate("PcDetailPage", "Cancel")
                      : (wakeTimedOutOffline
                             ? QCoreApplication::translate("dish::qml::PlayViewModel", "Try again")
                             : formatPlayFixLabel(pc.playStatus.kind, fixTonal));
    const QString fixAction = wakingOffline
                                  ? QStringLiteral("cancelWake")
                                  : (wakeTimedOutOffline ? QStringLiteral("wake")
                                                         : formatPlayFixAction(pc.playStatus.kind));
    const QString statusText =
        wakingOffline
            ? (pc.wakeStillWaiting ? QCoreApplication::translate("dish::qml::PlayViewModel",
                                                                 "Still waiting for the PC")
                                   : QCoreApplication::translate("PcDetailPage", "Waking…"))
            : (wakeTimedOutOffline
                   ? QCoreApplication::translate(
                         "dish::qml::PlayViewModel",
                         "%1 didn't wake up. Check Wake-on-LAN in BIOS or Windows network "
                         "settings.")
                         .arg(pc.name)
                   : formatPlayStatusText(pc.playStatus));
    const QString statusTone =
        wakingOffline ? QStringLiteral("muted")
                      : (wakeTimedOutOffline ? QStringLiteral("warning")
                                             : statusToneString(pc.playStatus.markTone));
    const bool showingHere = satOpen && openConn == pc.connectionId;
    const bool otherOnly = videoPlace == dish::screen::PlaceOn::Other && !showingHere;
    const bool showStopBtn = pc.playActions.showStop && !otherOnly;
    const QString activeDisplayId =
        QString::fromStdString(reducer::findPrimaryActiveDisplayId(pc.msState));

    QVariantMap card;
    card.insert(QStringLiteral("connectionId"), pc.connectionId);
    card.insert(QStringLiteral("name"), pc.name);
    card.insert(QStringLiteral("kindLabel"),
                QCoreApplication::translate("dish::qml::PlayViewModel", "Satellite"));
    card.insert(QStringLiteral("address"), pc.address);
    card.insert(QStringLiteral("glyphName"),
                pc.live ? QStringLiteral("satellite-connected") : QStringLiteral("satellite"));
    card.insert(QStringLiteral("statusText"), statusText);
    card.insert(QStringLiteral("statusTone"), statusTone);
    card.insert(QStringLiteral("statusSpinner"),
                wakingOffline || (!wakeTimedOutOffline &&
                                  pc.playStatus.mark == dish::screen::PlayStatusMark::Spinner));
    card.insert(QStringLiteral("tilesEnabled"), !wakingOffline && pc.playStatus.tilesEnabled);
    card.insert(QStringLiteral("tiles"), tiles);
    card.insert(QStringLiteral("showSoundHere"), pc.playActions.showSoundHere);
    card.insert(QStringLiteral("soundHereOn"), pc.playActions.soundHereActive);
    card.insert(QStringLiteral("soundHereDisabled"), pc.playActions.soundNotSupported);
    card.insert(QStringLiteral("soundOffEverywhere"), pc.playActions.soundOffEverywhere);
    card.insert(QStringLiteral("showStop"), showStopBtn);
    card.insert(QStringLiteral("actionsEnabled"),
                (showStopBtn && pc.playActions.stopEnabled) || pc.playActions.soundHereEnabled);
    card.insert(QStringLiteral("fixText"), fixText);
    card.insert(QStringLiteral("fixAction"), fixAction);
    card.insert(QStringLiteral("fixFilled"), wakingOffline || (!wakeTimedOutOffline && fixTonal));
    card.insert(QStringLiteral("showingHere"), showingHere);
    card.insert(QStringLiteral("canShowHere"),
                pc.snapshot.connection == dish::screen::PcConnectionIssue::Connected &&
                    pc.snapshot.screenGranted &&
                    (videoPlace == dish::screen::PlaceOn::Other ||
                     videoPlace == dish::screen::PlaceOn::Cast));
    card.insert(QStringLiteral("canSoundWithScreen"),
                pc.snapshot.connection == dish::screen::PcConnectionIssue::Connected &&
                    pc.playActions.soundOffEverywhere && !pc.playActions.soundNotSupported);
    card.insert(QStringLiteral("videoOn"),
                pc.hasScreenState ? pc.lastState.video.on : QStringLiteral("none"));
    card.insert(QStringLiteral("castName"), QString::fromStdString(pc.snapshot.videoCastName));
    card.insert(QStringLiteral("castTargetId"),
                QString::fromStdString(pc.snapshot.videoCastTarget));
    card.insert(QStringLiteral("castSentBySelf"), pc.snapshot.videoCastSentBySelf);
    card.insert(QStringLiteral("castOverlayMode"), pc.castOverlayMode);
    card.insert(QStringLiteral("supportsMultiStream"), pc.supportsMultiStream);
    card.insert(QStringLiteral("activeStreamCount"), static_cast<int>(pc.multiStreams.size()));
    card.insert(QStringLiteral("activeViewerCount"), pc.activeViewerCount);
    card.insert(QStringLiteral("hasOtherViewer"), pc.hasOtherViewer);
    card.insert(QStringLiteral("activeDisplayId"), activeDisplayId);
    card.insert(QStringLiteral("primaryCta"), multiStreamCtaToken(pc.cta.primary));
    card.insert(QStringLiteral("secondaryCta"), multiStreamCtaToken(pc.cta.secondary));
    card.insert(QStringLiteral("canJoinStream"),
                pc.cta.primary == reducer::StreamCtaKind::JoinStream ||
                    pc.cta.secondary == reducer::StreamCtaKind::JoinStream);
    card.insert(QStringLiteral("canStartNewScreen"),
                pc.cta.secondary == reducer::StreamCtaKind::StartNewScreen);
    card.insert(QStringLiteral("canReturnToStream"),
                pc.cta.primary == reducer::StreamCtaKind::ReturnToStream);
    card.insert(QStringLiteral("canLeaveStream"),
                pc.cta.secondary == reducer::StreamCtaKind::LeaveStream);
    card.insert(QStringLiteral("isMoonlight"), false);
    card.insert(QStringLiteral("canWake"), pc.canWake);
    card.insert(QStringLiteral("waking"), pc.waking);
    card.insert(QStringLiteral("wakeStillWaiting"), pc.wakeStillWaiting);
    card.insert(QStringLiteral("wakeTimedOut"), pc.wakeTimedOut);
    return card;
}

QVariantList buildScreenSectionApps(const composer::PcRecordView& pc, bool allowed) {
    const QList<models::ScreenAppDto>& apps =
        (pc.hasScreenState && !pc.lastState.apps.isEmpty()) ? pc.lastState.apps : pc.rememberedApps;
    const auto videoOn = dish::screen::effectiveVideoOn(pc.snapshot);
    const QString currentAppId = (pc.hasScreenState && pc.lastState.app.has_value() &&
                                  videoOn != dish::screen::PlaceOn::None)
                                     ? pc.lastState.app->id
                                     : QString();
    const QString closingId = pc.closingAppId.value_or(QString());
    const QString stillRunningId = pc.stillRunningAppId.value_or(QString());

    QVariantList appRows;
    for (const auto& app : apps) {
        const bool desk = isDesktopAppDto(app);
        const bool isClosing = !closingId.isEmpty() && closingId == app.id;
        const bool isStillRunning =
            (!stillRunningId.isEmpty() && stillRunningId == app.id) ||
            (app.running && app.closeState == QLatin1String("stillRunning"));
        QVariantMap row;
        row.insert(QStringLiteral("appId"), app.id);
        row.insert(QStringLiteral("name"), localizedAppName(app));
        row.insert(QStringLiteral("glyph"), appKindGlyph(app.kind, app.id));
        row.insert(QStringLiteral("running"), allowed && !desk && app.running);
        row.insert(QStringLiteral("closing"), isClosing);
        row.insert(QStringLiteral("stillRunning"),
                   allowed && !desk && app.running && isStillRunning);
        row.insert(QStringLiteral("canClose"),
                   allowed && !desk && app.running && !isClosing && !isStillRunning);
        row.insert(QStringLiteral("canForceClose"),
                   allowed && !desk && app.running && isStillRunning);
        row.insert(QStringLiteral("selected"),
                   allowed && !currentAppId.isEmpty() && currentAppId == app.id);
        appRows.push_back(row);
    }
    return appRows;
}

QVariantList buildScreenSectionTargets(const composer::PcRecordView& pc) {
    QVariantList targetRows;
    for (const auto& t : pc.castTargets.targets) {
        if (t.isAudioOnly()) { continue; }
        QVariantMap trRow;
        trRow.insert(QStringLiteral("id"), t.id);
        trRow.insert(QStringLiteral("name"), t.name);
        trRow.insert(QStringLiteral("model"), t.model);
        trRow.insert(QStringLiteral("kind"), t.kind);
        trRow.insert(QStringLiteral("capabilityTier"), t.capabilityTier);
        if (t.nativeDish.has_value()) {
            trRow.insert(QStringLiteral("hasNativeDish"), true);
            trRow.insert(QStringLiteral("nativeDishDeviceId"), t.nativeDish->deviceId);
            trRow.insert(QStringLiteral("nativeDishName"), t.nativeDish->name);
            trRow.insert(QStringLiteral("nativeDishOnline"), t.nativeDish->online);
            trRow.insert(QStringLiteral("nativeDishPlatform"), t.nativeDish->platform);
        } else {
            trRow.insert(QStringLiteral("hasNativeDish"), false);
        }
        targetRows.push_back(trRow);
    }
    return targetRows;
}

void populateGrantWords(const composer::PcRecordView& pc, QString& screenWord, QString& screenHint,
                        bool& allowed) {
    allowed = false;
    switch (pc.grantVerdict) {
    case dish::screen::ScreenGrantVerdict::Allowed:
        screenWord = QCoreApplication::translate("dish::qml::PlayViewModel", "Allowed");
        allowed = true;
        break;
    case dish::screen::ScreenGrantVerdict::OffOnPc:
        screenWord =
            QCoreApplication::translate("dish::qml::PlayViewModel", "Screen off on the PC");
        screenHint = QCoreApplication::translate(
            "dish::qml::PlayViewModel", "Turn on “Allow screen and sound” in Satellite on the PC.");
        break;
    case dish::screen::ScreenGrantVerdict::NotSupported:
        screenWord =
            QCoreApplication::translate("dish::qml::PlayViewModel", "Screen not supported");
        screenHint = QCoreApplication::translate(
            "dish::qml::PlayViewModel", "Open Settings in Satellite on the PC to see why.");
        break;
    case dish::screen::ScreenGrantVerdict::NotAvailable:
        screenWord =
            QCoreApplication::translate("dish::qml::PlayViewModel", "Screen not available");
        screenHint = QCoreApplication::translate(
            "dish::qml::PlayViewModel", "Open Settings in Satellite on the PC to see why.");
        break;
    case dish::screen::ScreenGrantVerdict::NeedsUpdate:
        screenWord =
            QCoreApplication::translate("dish::qml::PlayViewModel", "Needs Satellite %1 or later")
                .arg(proto::kProtocolVersionScreen);
        break;
    case dish::screen::ScreenGrantVerdict::NotConnected:
        screenWord = pc.snapshot.hasPendingStart
                         ? QCoreApplication::translate("dish::qml::PlayViewModel", "Starting…")
                         : QCoreApplication::translate("dish::qml::PlayViewModel", "Not available");
        break;
    }
}

} // namespace

QString moonlightVendorDisplayLabel(const QString& vendor) {
    if (vendor == QLatin1String("apollo")) { return QStringLiteral("Apollo"); }
    if (vendor == QLatin1String("vibepollo")) { return QStringLiteral("Vibepollo"); }
    if (vendor == QLatin1String("sunshine")) { return QStringLiteral("Sunshine"); }
    if (vendor == QLatin1String("wolf")) { return QStringLiteral("Wolf"); }
    if (vendor == QLatin1String("punktfunk")) { return QStringLiteral("Punktfunk"); }
    return QCoreApplication::translate("dish::qml::PlayViewModel", "Moonlight host");
}

QString localizeReconfigureNotice(composer::ReconfigureNoticeKind kind) {
    switch (kind) {
    case composer::ReconfigureNoticeKind::AppliesOnNextLaunch:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Applies on next launch.");
    case composer::ReconfigureNoticeKind::RestartStreamToApply:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Restart stream to apply.");
    case composer::ReconfigureNoticeKind::None:
        break;
    }
    return {};
}

QString formatPlayStatusText(const dish::screen::PlayStatus& status) {
    switch (status.kind) {
    case dish::screen::PlayStatusKind::StoppedResponding:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Stopped responding");
    case dish::screen::PlayStatusKind::NotConnected:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Not connected");
    case dish::screen::PlayStatusKind::Connecting:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Connecting…");
    case dish::screen::PlayStatusKind::PcBusy:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "PC is busy");
    case dish::screen::PlayStatusKind::PcConnectionLost:
    case dish::screen::PlayStatusKind::StreamConnectionLost:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Connection lost");
    case dish::screen::PlayStatusKind::Offline:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Offline");
    case dish::screen::PlayStatusKind::NeedsPairing:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Needs pairing");
    case dish::screen::PlayStatusKind::IdentityChanged:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Security identity changed");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::UpdateDish:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Update needed");
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return QCoreApplication::translate("dish::qml::PlayViewModel",
                                           "Needs Satellite %1 or later")
            .arg(proto::kProtocolVersionScreen);
    case dish::screen::PlayStatusKind::ScreenOffOnPc:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Screen off on the PC");
    case dish::screen::PlayStatusKind::ScreenNotSupported:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Screen not supported");
    case dish::screen::PlayStatusKind::ScreenNotAvailable:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Screen not available");
    case dish::screen::PlayStatusKind::Starting:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Starting…");
    case dish::screen::PlayStatusKind::ShowingHere:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Showing here");
    case dish::screen::PlayStatusKind::OnCastTv:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "On %1")
            .arg(QString::fromStdString(status.castName));
    case dish::screen::PlayStatusKind::OnAnotherDevice:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "On another device");
    case dish::screen::PlayStatusKind::CouldNotStart:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Couldn’t start");
    case dish::screen::PlayStatusKind::CouldNotShow:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Couldn’t show the screen");
    case dish::screen::PlayStatusKind::Stopped:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Stopped");
    case dish::screen::PlayStatusKind::AdminStopped:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Stopped on PC");
    case dish::screen::PlayStatusKind::AppClosed:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "App closed");
    case dish::screen::PlayStatusKind::Ready:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Ready");
    }
    return QCoreApplication::translate("dish::qml::PlayViewModel", "Ready");
}

QString formatPlayFixLabel(dish::screen::PlayStatusKind kind, bool& tonal) {
    tonal = false;
    switch (kind) {
    case dish::screen::PlayStatusKind::PcBusy:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Try again");
    case dish::screen::PlayStatusKind::PcConnectionLost:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Reconnect now");
    case dish::screen::PlayStatusKind::NeedsPairing:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Pair again");
    case dish::screen::PlayStatusKind::IdentityChanged:
        tonal = true;
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Pair again");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "How to update");
    case dish::screen::PlayStatusKind::UpdateDish:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Update Dish");
    default:
        return {};
    }
}

QString formatPlayFixAction(dish::screen::PlayStatusKind kind) {
    switch (kind) {
    case dish::screen::PlayStatusKind::PcBusy:
    case dish::screen::PlayStatusKind::PcConnectionLost:
        return QStringLiteral("reconnect");
    case dish::screen::PlayStatusKind::NeedsPairing:
    case dish::screen::PlayStatusKind::IdentityChanged:
        return QStringLiteral("pair");
    case dish::screen::PlayStatusKind::UpdateSatellite:
    case dish::screen::PlayStatusKind::NeedsSatelliteUpdate:
        return QStringLiteral("updateSatellite");
    case dish::screen::PlayStatusKind::UpdateDish:
        return QStringLiteral("updateDish");
    default:
        return {};
    }
}

QString formatPlaySurfaceTitle(const composer::ActivePlayView& v) {
    if (!v.open) { return {}; }
    if (v.reconnecting) { return v.pcName; }
    const QString appLabel =
        v.appIsDesktop ? QCoreApplication::translate("dish::qml::PlayViewModel", "Desktop")
                       : v.appName;
    return !appLabel.isEmpty() ? QStringLiteral("%1 · %2").arg(appLabel, v.pcName) : v.pcName;
}

QString formatPlaySurfaceStatus(const composer::ActivePlayView& v) {
    if (!v.open) { return {}; }
    dish::screen::PlayPillInputs in;
    in.appStarting = v.appStarting;
    in.hasFirstFrame = v.hasFirstFrame;
    in.viewerStalled = v.viewerStalled;
    in.cannotCapture = v.cannotCapture;
    in.closingApp = v.closingApp;
    in.stillRunningTransient = v.stillRunningTransient;
    in.soundFailedTransient = v.soundFailedTransient;
    in.soundOffTransient = v.soundOffTransient;
    switch (dish::screen::playPillStatusFor(in)) {
    case dish::screen::PlayPillStatus::Starting:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Starting…");
    case dish::screen::PlayPillStatus::StoppedResponding:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Stopped responding");
    case dish::screen::PlayPillStatus::ScreenNotAvailable:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Screen not available");
    case dish::screen::PlayPillStatus::Closing:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Closing…");
    case dish::screen::PlayPillStatus::StillRunning:
        return !v.stillRunningAppName.isEmpty()
                   ? QCoreApplication::translate("dish::qml::PlayViewModel", "%1 is still running.")
                         .arg(v.stillRunningAppName)
                   : QCoreApplication::translate("dish::qml::PlayViewModel", "Still running");
    case dish::screen::PlayPillStatus::CouldNotPlaySound:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Couldn’t play the sound");
    case dish::screen::PlayPillStatus::SoundOff:
        return QCoreApplication::translate("dish::qml::PlayViewModel", "Sound off");
    case dish::screen::PlayPillStatus::Idle:
        return {};
    }
    return {};
}

QString formatPlaySurfaceStats(const composer::MultiStreamController* controller) {
    if (controller == nullptr || !controller->playSurfaceOpen()) { return {}; }
    const source::screen::PictureStats s = controller->frameExchange()->stats();
    if (s.width == 0U || s.height == 0U) { return {}; }
    const int roundedFps = static_cast<int>((s.fps10x + 5U) / 10U);
    std::uint32_t delayMs = s.delayMs;
    if (const auto* act = controller->media().activeStream();
        act != nullptr && act->counters != nullptr) {
        const std::uint64_t latUs = act->counters->latencyUs.load(std::memory_order_relaxed);
        if (latUs != dish::screen::kUnknownUs) {
            delayMs = static_cast<std::uint32_t>((latUs + 500ULL) / 1'000ULL);
        }
    }
    return QCoreApplication::translate("dish::qml::PlayViewModel", "%1 × %2 · %3 fps · %4 ms")
        .arg(s.width)
        .arg(s.height)
        .arg(roundedFps)
        .arg(delayMs);
}

QString formatResolvedAutoDisplaySummary(const dish::screen::DisplayProbeSnapshot& probe) {
    return QCoreApplication::translate("dish::qml::PlayViewModel", "Auto (%1)")
        .arg(QString::fromStdString(dish::screen::formatDisplayProbeSummary(probe)));
}

QVariantMap projectPlayTelemetryState(const composer::ActivePlayView& v) {
    QVariantMap out;
    if (!v.open) { return out; }

    const dish::screen::TelemetryHudLines lines =
        dish::screen::formatTelemetryHud(v.telemetryInput);
    const QString l1 = QString::fromStdString(lines.resolutionFps);
    const QString l2 = QString::fromStdString(lines.codecStrategy);
    const QString l3 = QString::fromStdString(lines.latency);
    const QString l4 = QString::fromStdString(lines.bitrateLossAudio);
    out.insert(QStringLiteral("line1"), l1);
    out.insert(QStringLiteral("line2"), l2);
    out.insert(QStringLiteral("line3"), l3);
    out.insert(QStringLiteral("line4"), l4);
    out.insert(QStringLiteral("telemetryLine1"), l1);
    out.insert(QStringLiteral("telemetryLine2"), l2);
    out.insert(QStringLiteral("telemetryLine3"), l3);
    out.insert(QStringLiteral("telemetryLine4"), l4);
    out.insert(QStringLiteral("hdrActive"), v.hdrActive);
    out.insert(QStringLiteral("soundPlaying"), v.soundPlaying);
    out.insert(QStringLiteral("soundBackend"), v.soundBackend);
    out.insert(QStringLiteral("soundChannels"), v.soundChannels);
    out.insert(QStringLiteral("soundCapturedChannels"), v.soundCapturedChannels);
    out.insert(QStringLiteral("soundBitrateKbps"), v.soundBitrateKbps);
    out.insert(QStringLiteral("soundStrategyActive"), v.soundStrategyActive);
    out.insert(QStringLiteral("soundOutputName"), v.soundOutputName);
    out.insert(QStringLiteral("soundWaitingFrames"), v.soundWaitingFrames);
    out.insert(QStringLiteral("soundWantedFrames"), v.soundWantedFrames);
    out.insert(QStringLiteral("soundUnderruns"), v.soundUnderruns);

    const QString chLbl = channelLayoutLabel(v.soundChannels > 0 ? v.soundChannels : 2);
    const QString chain = !v.soundOutputName.isEmpty()
                              ? QStringLiteral("%1 · %2 kbps · %3")
                                    .arg(chLbl)
                                    .arg(v.soundBitrateKbps)
                                    .arg(v.soundOutputName)
                              : QStringLiteral("%1 · %2 kbps").arg(chLbl).arg(v.soundBitrateKbps);
    out.insert(QStringLiteral("audioChain"), chain);
    return out;
}

QVariantMap projectPlayWindowState(const composer::ActivePlayView& v, const QString& pictureFigures,
                                   const QVariantList& switchApps) {
    QVariantMap out;
    out.insert(QStringLiteral("open"), v.open);
    if (!v.open) { return out; }

    const QString appLabel =
        v.appIsDesktop ? QCoreApplication::translate("dish::qml::PlayViewModel", "Desktop")
                       : v.appName;
    const QString title =
        !appLabel.isEmpty() ? QStringLiteral("%1 · %2").arg(appLabel, v.pcName) : v.pcName;
    const QVariantMap hud = projectPlayTelemetryState(v);

    out.insert(QStringLiteral("pcId"), v.connectionId);
    out.insert(QStringLiteral("pcLabel"), v.pcName);
    out.insert(QStringLiteral("appId"), v.appId);
    out.insert(QStringLiteral("appKind"), v.appKind);
    out.insert(QStringLiteral("appName"), appLabel);
    out.insert(QStringLiteral("title"), title);
    out.insert(QStringLiteral("reconnecting"), v.reconnecting);
    out.insert(QStringLiteral("isMoonlight"), v.isMoonlight);
    out.insert(QStringLiteral("inputMode"), v.inputMode);
    out.insert(QStringLiteral("hasFirstFrame"), v.hasFirstFrame);
    out.insert(QStringLiteral("appStarting"), v.appStarting);
    out.insert(QStringLiteral("viewerStalled"), v.viewerStalled);
    out.insert(QStringLiteral("cannotCapture"), v.cannotCapture);
    out.insert(QStringLiteral("closingApp"), v.closingApp);
    out.insert(QStringLiteral("appStillRunning"), v.appStillRunning);
    out.insert(QStringLiteral("stillRunningAppId"), v.stillRunningAppId);
    out.insert(QStringLiteral("stillRunningAppName"), v.stillRunningAppName);
    out.insert(QStringLiteral("stillRunningTransient"), v.stillRunningTransient);
    out.insert(QStringLiteral("soundFailedTransient"), v.soundFailedTransient);
    out.insert(QStringLiteral("soundOffTransient"), v.soundOffTransient);

    const bool soundElsewhere =
        v.pillSoundAction == dish::screen::PlayPillSoundAction::SoundWithScreen ||
        v.pillSoundAction == dish::screen::PlayPillSoundAction::SoundHere;
    out.insert(QStringLiteral("mutedLocally"), v.mutedLocally);
    out.insert(QStringLiteral("userLocalSoundMuted"), v.userLocalSoundMuted);
    out.insert(QStringLiteral("soundMuted"), v.mutedLocally);
    out.insert(QStringLiteral("soundElsewhere"), soundElsewhere);
    out.insert(QStringLiteral("hostSoundSupported"), v.hostSoundSupported);
    out.insert(QStringLiteral("audioReceiving"), v.audioReceiving);
    out.insert(QStringLiteral("soundPlaying"), v.soundPlaying);
    out.insert(QStringLiteral("soundBackend"), v.soundBackend);
    out.insert(QStringLiteral("soundChannels"), v.soundChannels);
    out.insert(QStringLiteral("soundCapturedChannels"), v.soundCapturedChannels);
    out.insert(QStringLiteral("soundBitrateKbps"), v.soundBitrateKbps);
    out.insert(QStringLiteral("soundStrategyActive"), v.soundStrategyActive);
    out.insert(QStringLiteral("soundStrategyLockedByHost"), v.soundStrategyLockedByHost);
    out.insert(QStringLiteral("soundRecovering"), v.soundRecovering);
    out.insert(QStringLiteral("hostSoundPeriodMs"), v.hostSoundPeriodMs);
    out.insert(QStringLiteral("soundOutputName"), v.soundOutputName);
    out.insert(QStringLiteral("soundMaxChannels"), v.soundMaxChannels);
    out.insert(QStringLiteral("soundWaitingFrames"), v.soundWaitingFrames);
    out.insert(QStringLiteral("soundWantedFrames"), v.soundWantedFrames);
    out.insert(QStringLiteral("soundUnderruns"), v.soundUnderruns);
    out.insert(QStringLiteral("audioPlace"), v.audioPlace);
    out.insert(QStringLiteral("audioCastName"), v.audioCastName);
    out.insert(QStringLiteral("audioRoute"), v.audioRoute);
    out.insert(QStringLiteral("soundAction"),
               v.reconnecting ? QStringLiteral("none") : QStringLiteral("audioStream"));
    out.insert(QStringLiteral("pillSoundAction"), pillSoundActionString(v.pillSoundAction));

    out.insert(QStringLiteral("pictureFigures"), pictureFigures);
    out.insert(QStringLiteral("codec"), v.codec);
    out.insert(QStringLiteral("captureStrategy"), v.captureStrategy);
    out.insert(QStringLiteral("hdrActive"), v.hdrActive);
    out.insert(QStringLiteral("hdrMaxLuminanceNits"), v.hdrMaxLuminanceNits);
    out.insert(QStringLiteral("hdrMinLuminanceTenThousandths"), v.hdrMinLuminanceTenThousandths);
    out.insert(QStringLiteral("hdrMaxCll"), v.hdrMaxCll);
    out.insert(QStringLiteral("hdrMaxFall"), v.hdrMaxFall);
    out.insert(QStringLiteral("cursorSeparate"), v.cursorSeparate);
    out.insert(QStringLiteral("supportsMultiStream"), v.supportsMultiStream);
    out.insert(QStringLiteral("activeMultiStreamId"), v.activeMultiStreamId);
    out.insert(QStringLiteral("viewerCount"), v.viewerCount);
    out.insert(QStringLiteral("isAdmin"), v.isAdmin);
    out.insert(QStringLiteral("panicMuteGuests"), v.panicMuteGuests);
    out.insert(QStringLiteral("showCloseApp"),
               !v.reconnecting && (v.isMoonlight || (!v.appId.isEmpty() && !v.appIsDesktop)));
    out.insert(QStringLiteral("reconfigureStatus"), v.reconfigureStatus);
    out.insert(QStringLiteral("reconfigureNotice"),
               localizeReconfigureNotice(v.reconfigureNoticeKind));
    out.insert(QStringLiteral("diagnosticKind"), v.diagnosticKind);
    out.insert(QStringLiteral("diagnosticToken"), v.diagnosticKind);
    out.insert(QStringLiteral("switchApps"), switchApps);
    out.insert(QStringLiteral("telemetryLine1"), hud.value(QStringLiteral("telemetryLine1")));
    out.insert(QStringLiteral("telemetryLine2"), hud.value(QStringLiteral("telemetryLine2")));
    out.insert(QStringLiteral("telemetryLine3"), hud.value(QStringLiteral("telemetryLine3")));
    out.insert(QStringLiteral("telemetryLine4"), hud.value(QStringLiteral("telemetryLine4")));
    return out;
}

QVariantList projectLibraryApps(const std::vector<composer::LibraryAppItem>& items) {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    for (const auto& item : items) {
        const QString locName = localizedLibraryItemName(item);
        QVariantMap row;
        row.insert(QStringLiteral("appId"), item.appId);
        row.insert(QStringLiteral("name"), locName);
        row.insert(QStringLiteral("sortTitle"),
                   item.sortTitle.isEmpty() ? locName : item.sortTitle);
        row.insert(QStringLiteral("kind"), item.kind);
        row.insert(QStringLiteral("category"), item.category);
        row.insert(QStringLiteral("source"), item.source);
        row.insert(QStringLiteral("glyph"), appKindGlyph(item.kind, item.appId));
        row.insert(QStringLiteral("installed"), item.installed);
        row.insert(QStringLiteral("running"), item.running);
        row.insert(QStringLiteral("closing"), item.closing);
        row.insert(QStringLiteral("stillRunning"), item.stillRunning);
        row.insert(QStringLiteral("closable"), item.closable);
        row.insert(QStringLiteral("lastPlayed"), static_cast<qint64>(item.lastPlayed));
        row.insert(QStringLiteral("playtimeMinutes"), item.playtimeMinutes);
        row.insert(QStringLiteral("sizeOnDiskBytes"), static_cast<quint64>(item.sizeOnDiskBytes));
        row.insert(QStringLiteral("releaseYear"), item.releaseYear);
        row.insert(QStringLiteral("genres"), item.genres);
        row.insert(QStringLiteral("favorite"), item.favorite);
        row.insert(QStringLiteral("hidden"), item.hidden);
        row.insert(QStringLiteral("hdrSupported"), item.hdrSupported);
        row.insert(QStringLiteral("hasCustomSettings"), item.hasCustomSettings);
        row.insert(QStringLiteral("monogram"), item.monogram);
        row.insert(QStringLiteral("fallbackPaletteIdx"), item.fallbackPaletteIdx);
        row.insert(QStringLiteral("hasArt"), item.hasArt);
        row.insert(QStringLiteral("artAvailable"), item.artAvailable);
        row.insert(QStringLiteral("artAspect"), item.artAspect);
        row.insert(QStringLiteral("artUrl"), item.artUrl);
        row.insert(QStringLiteral("hasHeroArt"), item.hasHeroArt);
        row.insert(QStringLiteral("heroArtAvailable"), item.heroArtAvailable);
        row.insert(QStringLiteral("heroArtUrl"), item.heroArtUrl);
        row.insert(QStringLiteral("hasLogoArt"), item.hasLogoArt);
        row.insert(QStringLiteral("logoArtAvailable"), item.logoArtAvailable);
        row.insert(QStringLiteral("logoArtUrl"), item.logoArtUrl);
        out.push_back(row);
    }
    return out;
}

QVariantList projectPlayCards(const composer::MultiStreamController* controller) {
    QVariantList cards;
    if (controller == nullptr) { return cards; }
    const auto artCache = controller->artCache();
    const bool satOpen = controller->isSatellitePlayOpen();
    const bool mlOpen = controller->isMoonlightPlayOpen();
    const QString openConn = controller->playSurfaceConnectionId();
    const QString openApp = controller->currentPlayAppId();

    for (const auto& pc : controller->knownPcViews()) {
        if (pc.isMoonlight) {
            cards.push_back(projectMoonlightPlayCard(controller, pc, mlOpen, openConn, openApp));
            continue;
        }
        if (!dish::screen::shouldShowPlayCard(pc.screenGrantedNow, pc.grantedThisRun,
                                              pc.rememberedGranted)) {
            continue;
        }
        cards.push_back(projectSatellitePlayCard(pc, artCache, satOpen, openConn));
    }
    return cards;
}

QVariantMap projectScreenSection(const composer::MultiStreamController* controller,
                                 const QString& connectionId) {
    QVariantMap out;
    if (controller == nullptr || connectionId.isEmpty()) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }
    const auto optPc = controller->pcViewFor(connectionId);
    if (!optPc.has_value()) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }
    const auto& pc = *optPc;
    out.insert(QStringLiteral("visible"), true);

    QString screenWord;
    QString screenHint;
    bool allowed = false;
    populateGrantWords(pc, screenWord, screenHint, allowed);
    out.insert(QStringLiteral("allowed"), allowed);
    out.insert(QStringLiteral("tilesEnabled"), pc.playStatus.tilesEnabled);
    out.insert(QStringLiteral("screenWord"), screenWord);
    out.insert(QStringLiteral("screenHint"), screenHint);

    const bool showExtraStatus =
        allowed && pc.playStatus.kind != dish::screen::PlayStatusKind::Ready;
    out.insert(QStringLiteral("statusText"),
               showExtraStatus ? formatPlayStatusText(pc.playStatus) : QString());
    out.insert(QStringLiteral("statusTone"), statusToneString(pc.playStatus.markTone));
    out.insert(QStringLiteral("apps"), buildScreenSectionApps(pc, allowed));

    const auto videoOn = dish::screen::effectiveVideoOn(pc.snapshot);
    QString currentShowOn = QStringLiteral("none");
    if (videoOn == dish::screen::PlaceOn::Self) {
        currentShowOn = QStringLiteral("self");
    } else if (videoOn == dish::screen::PlaceOn::Other) {
        currentShowOn = QStringLiteral("other");
    } else if (videoOn == dish::screen::PlaceOn::Cast && pc.hasScreenState) {
        currentShowOn = pc.lastState.video.target;
    }
    out.insert(QStringLiteral("currentShowOn"), currentShowOn);
    out.insert(QStringLiteral("castName"), QString::fromStdString(pc.snapshot.videoCastName));
    out.insert(QStringLiteral("castSentBySelf"), pc.snapshot.videoCastSentBySelf);
    out.insert(QStringLiteral("scanningTargets"), pc.scanningTargets);
    out.insert(QStringLiteral("targets"), buildScreenSectionTargets(pc));
    out.insert(QStringLiteral("castOverlayMode"), pc.castOverlayMode);
    out.insert(QStringLiteral("supportsMultiStream"), pc.supportsMultiStream);
    out.insert(QStringLiteral("multiStream"),
               projectMultiStreamState(controller->supportsMultiStream(connectionId), optPc));
    out.insert(QStringLiteral("primaryCta"), multiStreamCtaToken(pc.cta.primary));
    out.insert(QStringLiteral("secondaryCta"), multiStreamCtaToken(pc.cta.secondary));
    out.insert(QStringLiteral("hasOtherViewer"), pc.hasOtherViewer);

    const bool soundSupported = !pc.snapshot.hostSoundKnown || pc.snapshot.hostSoundSupported;
    out.insert(QStringLiteral("soundSupported"), soundSupported);
    QString currentSound = QStringLiteral("picture");
    if (pc.snapshot.audioRoute == dish::screen::AudioRoute::Off) {
        currentSound = QStringLiteral("none");
    } else if (pc.snapshot.audioRoute == dish::screen::AudioRoute::Device) {
        const auto aOn = dish::screen::effectiveAudioOn(pc.snapshot);
        if (aOn == dish::screen::PlaceOn::Self) {
            currentSound = QStringLiteral("self");
        } else if (aOn == dish::screen::PlaceOn::Other) {
            currentSound = QStringLiteral("other");
        }
    }
    out.insert(QStringLiteral("currentSound"), currentSound);
    out.insert(QStringLiteral("offerSoundHere"), videoOn != dish::screen::PlaceOn::Self);
    out.insert(QStringLiteral("offerSoundOff"), videoOn != dish::screen::PlaceOn::None);

    const bool showingHere =
        controller->isSatellitePlayOpen() && controller->playSurfaceConnectionId() == connectionId;
    out.insert(QStringLiteral("showingHere"), showingHere);
    out.insert(QStringLiteral("pictureStats"),
               showingHere ? formatPlaySurfaceStats(controller) : QString());

    const auto pipeDec = controller->hostPipelineFor(connectionId);
    out.insert(QStringLiteral("hostPipelineVisible"), pipeDec.visible);
    out.insert(QStringLiteral("hostPipelineDisplay"), pipelineDisplayToken(pipeDec.displayKind));
    out.insert(QStringLiteral("hostPipelineHdr"), pipelineDynamicRangeToken(pipeDec.dynamicRange));
    out.insert(QStringLiteral("hostPipelineSound"), pipelineSoundToken(pipeDec.soundKind));
    out.insert(QStringLiteral("hostPipelineSoftwareEncoder"), pipeDec.softwareEncoder);
    return out;
}

} // namespace dish::qml
