// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/StreamSettingsViewModel.h"

#include "qml/PlayViewMaps.h"
#include "qml/StreamSettingsMaps.h"

#include <utility>

namespace dish::qml {

StreamSettingsViewModel::StreamSettingsViewModel(Deps deps, QObject* parent)
    : QObject(parent), deps_(std::move(deps)) {
    if (deps_.multiStream != nullptr) {
        QObject::connect(deps_.multiStream,
                         &composer::MultiStreamController::displayCapabilitiesChanged, this,
                         &StreamSettingsViewModel::displayCapabilitiesChanged);
        QObject::connect(deps_.multiStream, &composer::MultiStreamController::streamSettingsChanged,
                         this, &StreamSettingsViewModel::streamSettingsChanged);
    }
}

dish::screen::DisplayProbeSnapshot StreamSettingsViewModel::currentDisplay() const {
    if (testDisplayProbe_.has_value()) { return *testDisplayProbe_; }
    return deps_.multiStream != nullptr ? deps_.multiStream->settings().currentDisplayProbe()
                                        : dish::screen::DisplayProbeSnapshot{};
}

QVariantMap StreamSettingsViewModel::hostCapsMapFor(const QString& pcId) const {
    if (deps_.multiStream == nullptr) {
        return QVariantMap{{QStringLiteral("known"), false},
                           {QStringLiteral("liveReconfigureSupported"), true}};
    }
    return hostStreamCapabilitiesToMap(
        deps_.multiStream->settings().hostStreamCapabilitiesFor(pcId));
}

QString StreamSettingsViewModel::resolvedAutoDisplaySummary() const {
    return formatResolvedAutoDisplaySummary(currentDisplay());
}

QVariantMap StreamSettingsViewModel::displayCapabilities() const {
    return displayCapabilitiesToMap(currentDisplay(), resolvedAutoDisplaySummary());
}

QVariantMap StreamSettingsViewModel::globalStreamSettings() const {
    const auto display = currentDisplay();
    const auto global =
        deps_.store != nullptr ? deps_.store->global() : dish::screen::StreamQuickSettings{};
    const auto resolved = dish::screen::resolveStreamSettings(display, global);
    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"), false);
    return m;
}

QVariantMap StreamSettingsViewModel::liveStreamSettings() const {
    const QVariantMap ws = deps_.playWindowState ? deps_.playWindowState() : QVariantMap{};
    const QString pcId = ws.value(QStringLiteral("pcId")).toString();
    const QString appId = ws.value(QStringLiteral("appId")).toString();
    if (deps_.multiStream == nullptr) {
        const auto display = currentDisplay();
        const auto global =
            deps_.store != nullptr ? deps_.store->global() : dish::screen::StreamQuickSettings{};
        const auto pcOv = deps_.store != nullptr ? deps_.store->pcOverride(pcId) : std::nullopt;
        const auto gameOv =
            deps_.store != nullptr ? deps_.store->gameOverride(pcId, appId) : std::nullopt;
        const auto inherited = dish::screen::resolveStreamSettings(display, global, pcOv, gameOv);
        const auto resolved = dish::screen::resolveStreamSettings(display, global, pcOv, gameOv,
                                                                  fallbackLiveOverride_);
        QVariantMap m = streamSettingsToVariantMap(resolved.effective);
        attachResolvedBitrateMeta(m, resolved);
        m.insert(QStringLiteral("isMoonlight"), ws.value(QStringLiteral("isMoonlight")).toBool());
        m.insert(QStringLiteral("sources"), provenanceToVariantMap(resolved.source));
        m.insert(QStringLiteral("inherited"), streamSettingsToVariantMap(inherited.effective));
        m.insert(QStringLiteral("customFields"), overrideCustomFieldsMap(fallbackLiveOverride_));
        m.insert(QStringLiteral("hasLiveOverrides"),
                 fallbackLiveOverride_.has_value() && !fallbackLiveOverride_->isEmpty());
        m.insert(QStringLiteral("overrideCount"),
                 fallbackLiveOverride_.has_value() ? fallbackLiveOverride_->overrideCount() : 0);
        m.insert(QStringLiteral("pcId"), pcId);
        m.insert(QStringLiteral("appId"), appId);
        m.insert(QStringLiteral("canSaveForGame"), !pcId.isEmpty() && !appId.isEmpty());
        m.insert(QStringLiteral("canSaveForPc"), !pcId.isEmpty());
        m.insert(QStringLiteral("autoSummary"), resolvedAutoDisplaySummary());
        const QVariantMap hostCaps = hostCapsMapFor(pcId);
        m.insert(QStringLiteral("hostCapabilities"), hostCaps);
        m.insert(QStringLiteral("allowedOptions"),
                 allowedStreamOptionsMap(resolved.display, hostCaps,
                                         resolved.effective.displayStrategy));
        return m;
    }
    auto& settings = deps_.multiStream->settings();
    const auto resolved = settings.resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/true);
    const auto inherited = settings.resolvedStreamSettingsFor(pcId, appId, /*includeLive=*/false);
    const auto liveOv = settings.liveSessionOverride();

    const bool hasLiveVideoOv =
        liveOv.has_value() &&
        (liveOv->hasResolutionOverride() || liveOv->maxFps.has_value() || liveOv->hdr.has_value() ||
         liveOv->maxBitrateKbps.has_value() || liveOv->pacing.has_value() ||
         liveOv->codec.has_value() || liveOv->chroma.has_value() ||
         liveOv->displayStrategy.has_value() || liveOv->sessionMode.has_value());
    const bool hasLiveAudioOv = liveOv.has_value() && (liveOv->audioChannels.has_value() ||
                                                       liveOv->soundStrategy.has_value());

    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"), ws.value(QStringLiteral("isMoonlight")).toBool());
    m.insert(QStringLiteral("sources"), provenanceToVariantMap(resolved.source));
    m.insert(QStringLiteral("inherited"), streamSettingsToVariantMap(inherited.effective));
    m.insert(QStringLiteral("customFields"), overrideCustomFieldsMap(liveOv));
    m.insert(QStringLiteral("hasLiveOverrides"), liveOv.has_value() && !liveOv->isEmpty());
    m.insert(QStringLiteral("hasLiveVideoOverrides"), hasLiveVideoOv);
    m.insert(QStringLiteral("hasLiveAudioOverrides"), hasLiveAudioOv);
    m.insert(QStringLiteral("overrideCount"), liveOv.has_value() ? liveOv->overrideCount() : 0);
    m.insert(QStringLiteral("pcId"), pcId);
    m.insert(QStringLiteral("appId"), appId);
    m.insert(QStringLiteral("canSaveForGame"), !pcId.isEmpty() && !appId.isEmpty());
    m.insert(QStringLiteral("canSaveForPc"), !pcId.isEmpty());
    m.insert(QStringLiteral("autoSummary"), resolvedAutoDisplaySummary());
    const QVariantMap hostCaps = hostCapsMapFor(pcId);
    m.insert(QStringLiteral("hostCapabilities"), hostCaps);
    m.insert(
        QStringLiteral("allowedOptions"),
        allowedStreamOptionsMap(resolved.display, hostCaps, resolved.effective.displayStrategy));
    return m;
}

QVariantMap StreamSettingsViewModel::streamQuickSettings() const {
    if (deps_.multiStream != nullptr && deps_.multiStream->playSurfaceOpen()) {
        return liveStreamSettings();
    }
    return globalStreamSettings();
}

void StreamSettingsViewModel::setGlobalStreamSettings(const QVariantMap& map) {
    dish::screen::StreamQuickSettings s =
        deps_.store != nullptr ? deps_.store->global() : dish::screen::StreamQuickSettings{};
    applyMapToGlobalSettings(s, map);
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->settings().setQuickSettings(
            s, deps_.multiStream->playSurfaceConnectionId(), deps_.multiStream->currentPlayAppId());
    } else if (deps_.store != nullptr) {
        deps_.store->update(s);
    }
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::resetGlobalStreamSettings() {
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->settings().setQuickSettings(dish::screen::StreamQuickSettings{},
                                                       deps_.multiStream->playSurfaceConnectionId(),
                                                       deps_.multiStream->currentPlayAppId());
    } else if (deps_.store != nullptr) {
        deps_.store->resetToAuto();
    }
    Q_EMIT streamSettingsChanged();
}

QVariantMap StreamSettingsViewModel::pcStreamSettings(const QString& pcId) const {
    const auto display = currentDisplay();
    const auto global =
        deps_.store != nullptr ? deps_.store->global() : dish::screen::StreamQuickSettings{};
    const auto pcOv = deps_.store != nullptr ? deps_.store->pcOverride(pcId) : std::nullopt;
    const auto inherited = dish::screen::resolveStreamSettings(display, global);
    const auto resolved = dish::screen::resolveStreamSettings(display, global, pcOv);

    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"),
             deps_.isMoonlightHost ? deps_.isMoonlightHost(pcId) : false);
    m.insert(QStringLiteral("sources"), provenanceToVariantMap(resolved.source));
    m.insert(QStringLiteral("inherited"), streamSettingsToVariantMap(inherited.effective));
    m.insert(QStringLiteral("customFields"), overrideCustomFieldsMap(pcOv));
    m.insert(QStringLiteral("hasOverrides"), pcOv.has_value() && !pcOv->isEmpty());
    m.insert(QStringLiteral("overrideCount"), pcOv.has_value() ? pcOv->overrideCount() : 0);
    m.insert(QStringLiteral("autoSummary"), resolvedAutoDisplaySummary());
    QVariantMap hostCaps;
    if (deps_.multiStream != nullptr) {
        hostCaps = hostCapsMapFor(pcId);
        m.insert(QStringLiteral("hostCapabilities"), hostCaps);
    }
    m.insert(QStringLiteral("allowedOptions"),
             allowedStreamOptionsMap(display, hostCaps, resolved.effective.displayStrategy));
    return m;
}

void StreamSettingsViewModel::setPcStreamSettings(const QString& pcId, const QVariantMap& patch) {
    if (pcId.isEmpty() || deps_.store == nullptr) { return; }
    const auto existing =
        deps_.store->pcOverride(pcId).value_or(dish::screen::StreamSettingsOverride{});
    const auto updated = applyPatchToOverride(existing, patch);
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->settings().setPcStreamOverride(pcId, updated);
    } else {
        deps_.store->setPcOverride(pcId, updated);
    }
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::resetPcStreamSettings(const QString& pcId) {
    if (pcId.isEmpty() || deps_.store == nullptr) { return; }
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->settings().resetPcStreamOverride(pcId);
    } else {
        deps_.store->resetPcOverride(pcId);
    }
    Q_EMIT streamSettingsChanged();
}

bool StreamSettingsViewModel::hasPcStreamOverrides(const QString& pcId) const {
    return deps_.store != nullptr && deps_.store->hasPcOverride(pcId);
}

QVariantMap StreamSettingsViewModel::gameStreamSettings(const QString& pcId,
                                                        const QString& appId) const {
    const auto display = currentDisplay();
    const auto global =
        deps_.store != nullptr ? deps_.store->global() : dish::screen::StreamQuickSettings{};
    const auto pcOv = deps_.store != nullptr ? deps_.store->pcOverride(pcId) : std::nullopt;
    const auto gameOv =
        deps_.store != nullptr ? deps_.store->gameOverride(pcId, appId) : std::nullopt;
    const auto inherited = dish::screen::resolveStreamSettings(display, global, pcOv);
    const auto resolved = dish::screen::resolveStreamSettings(display, global, pcOv, gameOv);

    QVariantMap m = streamSettingsToVariantMap(resolved.effective);
    attachResolvedBitrateMeta(m, resolved);
    m.insert(QStringLiteral("isMoonlight"),
             deps_.isMoonlightHost ? deps_.isMoonlightHost(pcId) : false);
    m.insert(QStringLiteral("sources"), provenanceToVariantMap(resolved.source));
    m.insert(QStringLiteral("inherited"), streamSettingsToVariantMap(inherited.effective));
    m.insert(QStringLiteral("customFields"), overrideCustomFieldsMap(gameOv));
    m.insert(QStringLiteral("hasOverrides"), gameOv.has_value() && !gameOv->isEmpty());
    m.insert(QStringLiteral("overrideCount"), gameOv.has_value() ? gameOv->overrideCount() : 0);
    m.insert(QStringLiteral("autoSummary"), resolvedAutoDisplaySummary());
    QVariantMap hostCaps;
    if (deps_.multiStream != nullptr) {
        hostCaps = hostCapsMapFor(pcId);
        m.insert(QStringLiteral("hostCapabilities"), hostCaps);
    }
    m.insert(QStringLiteral("allowedOptions"),
             allowedStreamOptionsMap(display, hostCaps, resolved.effective.displayStrategy));
    return m;
}

void StreamSettingsViewModel::setGameStreamSettings(const QString& pcId, const QString& appId,
                                                    const QVariantMap& patch) {
    if (pcId.isEmpty() || appId.isEmpty() || deps_.store == nullptr) { return; }
    const auto existing =
        deps_.store->gameOverride(pcId, appId).value_or(dish::screen::StreamSettingsOverride{});
    const auto updated = applyPatchToOverride(existing, patch);
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->settings().setGameStreamOverride(pcId, appId, updated);
    } else {
        deps_.store->setGameOverride(pcId, appId, updated);
    }
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::resetGameStreamSettings(const QString& pcId, const QString& appId) {
    if (pcId.isEmpty() || appId.isEmpty() || deps_.store == nullptr) { return; }
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->settings().resetGameStreamOverride(pcId, appId);
    } else {
        deps_.store->resetGameOverride(pcId, appId);
    }
    Q_EMIT streamSettingsChanged();
}

bool StreamSettingsViewModel::hasGameStreamOverrides(const QString& pcId,
                                                     const QString& appId) const {
    return deps_.store != nullptr && deps_.store->hasGameOverride(pcId, appId);
}

void StreamSettingsViewModel::setLiveStreamSettings(const QVariantMap& patch) {
    if (deps_.multiStream == nullptr) {
        const auto next = applyPatchToOverride(
            fallbackLiveOverride_.value_or(dish::screen::StreamSettingsOverride{}), patch);
        fallbackLiveOverride_ = next.isEmpty() ? std::nullopt : std::optional{next};
        Q_EMIT streamSettingsChanged();
        return;
    }
    const auto patchOv = applyPatchToOverride(dish::screen::StreamSettingsOverride{}, patch);
    deps_.multiStream->settings().applyLiveStreamSettings(
        patchOv, deps_.multiStream->playSurfaceConnectionId(),
        deps_.multiStream->currentPlayAppId());
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::setLiveVideoSettings(const QVariantMap& patch) {
    if (deps_.multiStream == nullptr) { return; }
    const auto patchOv = applyPatchToOverride(dish::screen::StreamSettingsOverride{}, patch);
    deps_.multiStream->settings().applyLiveVideoSettings(
        patchOv, deps_.multiStream->playSurfaceConnectionId(),
        deps_.multiStream->currentPlayAppId());
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::setLiveAudioSettings(const QVariantMap& patch) {
    if (deps_.multiStream == nullptr) { return; }
    const auto patchOv = applyPatchToOverride(dish::screen::StreamSettingsOverride{}, patch);
    deps_.multiStream->settings().applyLiveAudioSettings(
        patchOv, deps_.multiStream->playSurfaceConnectionId(),
        deps_.multiStream->currentPlayAppId());
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::resetLiveStreamSettings() {
    if (deps_.multiStream == nullptr) { return; }
    deps_.multiStream->settings().resetLiveStreamSettings(
        deps_.multiStream->playSurfaceConnectionId(), deps_.multiStream->currentPlayAppId());
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::resetLiveVideoSettings() {
    if (deps_.multiStream == nullptr) { return; }
    deps_.multiStream->settings().resetLiveVideoSettings(
        deps_.multiStream->playSurfaceConnectionId(), deps_.multiStream->currentPlayAppId());
    Q_EMIT streamSettingsChanged();
}

void StreamSettingsViewModel::resetLiveAudioSettings() {
    if (deps_.multiStream == nullptr) { return; }
    deps_.multiStream->settings().resetLiveAudioSettings(
        deps_.multiStream->playSurfaceConnectionId(), deps_.multiStream->currentPlayAppId());
    Q_EMIT streamSettingsChanged();
}

bool StreamSettingsViewModel::saveLiveSettingsForGame() {
    if (deps_.multiStream == nullptr) {
        const QVariantMap ws = deps_.playWindowState ? deps_.playWindowState() : QVariantMap{};
        const QString pcId = ws.value(QStringLiteral("pcId")).toString();
        const QString appId = ws.value(QStringLiteral("appId")).toString();
        if (deps_.store != nullptr && !pcId.isEmpty() && !appId.isEmpty() &&
            fallbackLiveOverride_.has_value()) {
            deps_.store->setGameOverride(pcId, appId, *fallbackLiveOverride_);
        }
        if (testSaveForGameHook_) { testSaveForGameHook_(); }
        Q_EMIT streamSettingsChanged();
        return true;
    }
    const bool ok = deps_.multiStream->settings().saveLiveSettingsForGame(
        deps_.multiStream->playSurfaceConnectionId(), deps_.multiStream->currentPlayAppId());
    if (ok) { Q_EMIT streamSettingsChanged(); }
    return ok;
}

bool StreamSettingsViewModel::saveLiveSettingsForPc() {
    if (deps_.multiStream == nullptr) { return false; }
    const bool ok = deps_.multiStream->settings().saveLiveSettingsForPc(
        deps_.multiStream->playSurfaceConnectionId());
    if (ok) { Q_EMIT streamSettingsChanged(); }
    return ok;
}

bool StreamSettingsViewModel::saveLiveVideoForGame() {
    if (deps_.multiStream == nullptr) { return false; }
    const bool ok = deps_.multiStream->settings().saveLiveVideoForGame(
        deps_.multiStream->playSurfaceConnectionId(), deps_.multiStream->currentPlayAppId());
    if (ok) { Q_EMIT streamSettingsChanged(); }
    return ok;
}

bool StreamSettingsViewModel::saveLiveVideoForPc() {
    if (deps_.multiStream == nullptr) { return false; }
    const bool ok = deps_.multiStream->settings().saveLiveVideoForPc(
        deps_.multiStream->playSurfaceConnectionId());
    if (ok) { Q_EMIT streamSettingsChanged(); }
    return ok;
}

bool StreamSettingsViewModel::saveLiveAudioForGame() {
    if (deps_.multiStream == nullptr) { return false; }
    const bool ok = deps_.multiStream->settings().saveLiveAudioForGame(
        deps_.multiStream->playSurfaceConnectionId(), deps_.multiStream->currentPlayAppId());
    if (ok) { Q_EMIT streamSettingsChanged(); }
    return ok;
}

bool StreamSettingsViewModel::saveLiveAudioForPc() {
    if (deps_.multiStream == nullptr) { return false; }
    const bool ok = deps_.multiStream->settings().saveLiveAudioForPc(
        deps_.multiStream->playSurfaceConnectionId());
    if (ok) { Q_EMIT streamSettingsChanged(); }
    return ok;
}

void StreamSettingsViewModel::lowerBitrateForCongestion() {
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->lowerBitrateForCongestion();
        Q_EMIT streamSettingsChanged();
    }
}

void StreamSettingsViewModel::switchCodecToH264() {
    if (deps_.multiStream != nullptr) {
        deps_.multiStream->switchCodecToH264();
        Q_EMIT streamSettingsChanged();
    }
}

} // namespace dish::qml
