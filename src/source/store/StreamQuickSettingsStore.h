// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Persists the 3-tier D-103 Stream Settings cascade in dish.conf via
// dish::repository::makeSettings():
//   Tier 1: Global defaults       (`stream_quick_settings_v1`)
//   Tier 2: Per-PC sparse map     (`stream_pc_overrides_v1`, keyed by pcId)
//   Tier 3: Per-Game sparse map   (`stream_game_overrides_v1`, keyed by pcId/appId)
//
// Auto by default everywhere; backward compatible with D-101 6-knob payloads.

#pragma once

#include "architecture/StateSource.h"
#include "core/screen/StreamQuickSettings.h"
#include "repository/AppSettings.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QString>

#include <memory>
#include <optional>

namespace dish::source {

class StreamQuickSettingsStore : public arch::StateSource<dish::screen::StreamQuickSettings> {
  public:
    static constexpr const char* kSettingsKey = "stream_quick_settings_v1";
    static constexpr const char* kPcOverridesKey = "stream_pc_overrides_v1";
    static constexpr const char* kGameOverridesKey = "stream_game_overrides_v1";

    StreamQuickSettingsStore() : StreamQuickSettingsStore(repository::makeSettings()) {}

    explicit StreamQuickSettingsStore(std::unique_ptr<QSettings> settings)
        : StreamQuickSettingsStore(loadAll(std::move(settings))) {}

    // ── Tier 1: Global defaults ──────────────────────────────────────────────
    dish::screen::StreamQuickSettings current() const { return state().value(); }
    dish::screen::StreamQuickSettings global() const { return state().value(); }

    void update(dish::screen::StreamQuickSettings next) {
        next.clamp();
        if (next == state().value()) { return; }
        if (settings_->status() == QSettings::NoError && !globalCorrupt_) {
            settings_->setValue(
                QLatin1String(kSettingsKey),
                QJsonDocument(serializeGlobal(next)).toJson(QJsonDocument::Compact));
            settings_->sync();
        }
        setState(next);
    }

    void resetToAuto() { update(dish::screen::StreamQuickSettings{}); }

    // ── Tier 2: Per-PC sparse overrides ──────────────────────────────────────
    std::optional<dish::screen::StreamSettingsOverride> pcOverride(const QString& pcId) const {
        if (pcId.isEmpty()) { return std::nullopt; }
        const auto it = pcOverrides_.constFind(pcId);
        if (it == pcOverrides_.constEnd() || it->isEmpty()) { return std::nullopt; }
        return *it;
    }

    bool hasPcOverride(const QString& pcId) const { return pcOverride(pcId).has_value(); }

    void setPcOverride(const QString& pcId, dish::screen::StreamSettingsOverride next) {
        if (pcId.isEmpty()) { return; }
        next.clamp();
        if (next.isEmpty()) {
            resetPcOverride(pcId);
            return;
        }
        const auto it = pcOverrides_.constFind(pcId);
        if (it != pcOverrides_.constEnd() && *it == next) { return; }
        pcOverrides_.insert(pcId, next);
        persistOverrideMap(kPcOverridesKey, pcOverridesCorrupt_, pcOverrides_);
        ++overrideRevision_;
    }

    void resetPcOverride(const QString& pcId) {
        if (pcId.isEmpty() || !pcOverrides_.remove(pcId)) { return; }
        persistOverrideMap(kPcOverridesKey, pcOverridesCorrupt_, pcOverrides_);
        ++overrideRevision_;
    }

    // ── Tier 3: Per-Game sparse overrides ────────────────────────────────────
    static QString gameKey(const QString& pcId, const QString& appId) {
        return pcId + QLatin1Char('\x1f') + appId;
    }

    std::optional<dish::screen::StreamSettingsOverride> gameOverride(const QString& pcId,
                                                                     const QString& appId) const {
        if (pcId.isEmpty() || appId.isEmpty()) { return std::nullopt; }
        const auto it = gameOverrides_.constFind(gameKey(pcId, appId));
        if (it == gameOverrides_.constEnd() || it->isEmpty()) { return std::nullopt; }
        return *it;
    }

    bool hasGameOverride(const QString& pcId, const QString& appId) const {
        return gameOverride(pcId, appId).has_value();
    }

    void setGameOverride(const QString& pcId, const QString& appId,
                         dish::screen::StreamSettingsOverride next) {
        if (pcId.isEmpty() || appId.isEmpty()) { return; }
        next.clamp();
        if (next.isEmpty()) {
            resetGameOverride(pcId, appId);
            return;
        }
        const QString key = gameKey(pcId, appId);
        const auto it = gameOverrides_.constFind(key);
        if (it != gameOverrides_.constEnd() && *it == next) { return; }
        gameOverrides_.insert(key, next);
        persistOverrideMap(kGameOverridesKey, gameOverridesCorrupt_, gameOverrides_);
        ++overrideRevision_;
    }

    void resetGameOverride(const QString& pcId, const QString& appId) {
        if (pcId.isEmpty() || appId.isEmpty()) { return; }
        if (!gameOverrides_.remove(gameKey(pcId, appId))) { return; }
        persistOverrideMap(kGameOverridesKey, gameOverridesCorrupt_, gameOverrides_);
        ++overrideRevision_;
    }

    // Migrates per-PC and per-game keys when a Satellite connectionId changes.
    void migratePcId(const QString& oldId, const QString& newId) {
        if (oldId.isEmpty() || newId.isEmpty() || oldId == newId) { return; }
        bool pcChanged = false;
        if (auto it = pcOverrides_.find(oldId); it != pcOverrides_.end()) {
            if (!pcOverrides_.contains(newId)) { pcOverrides_.insert(newId, it.value()); }
            pcOverrides_.erase(it);
            pcChanged = true;
        }
        if (pcChanged) { persistOverrideMap(kPcOverridesKey, pcOverridesCorrupt_, pcOverrides_); }

        bool gameChanged = false;
        const QString oldPrefix = oldId + QLatin1Char('\x1f');
        QHash<QString, dish::screen::StreamSettingsOverride> moved;
        for (auto it = gameOverrides_.begin(); it != gameOverrides_.end();) {
            if (it.key().startsWith(oldPrefix)) {
                const QString appId = it.key().mid(oldPrefix.size());
                moved.insert(gameKey(newId, appId), it.value());
                it = gameOverrides_.erase(it);
                gameChanged = true;
            } else {
                ++it;
            }
        }
        for (auto it = moved.constBegin(); it != moved.constEnd(); ++it) {
            if (!gameOverrides_.contains(it.key())) { gameOverrides_.insert(it.key(), it.value()); }
        }
        if (gameChanged) {
            persistOverrideMap(kGameOverridesKey, gameOverridesCorrupt_, gameOverrides_);
        }
        if (pcChanged || gameChanged) { ++overrideRevision_; }
    }

    // Removes all per-PC and per-game overrides for a forgotten PC.
    void removePc(const QString& pcId) {
        if (pcId.isEmpty()) { return; }
        const bool changed = pcOverrides_.remove(pcId);
        if (changed) { persistOverrideMap(kPcOverridesKey, pcOverridesCorrupt_, pcOverrides_); }
        bool gameChanged = false;
        const QString prefix = pcId + QLatin1Char('\x1f');
        for (auto it = gameOverrides_.begin(); it != gameOverrides_.end();) {
            if (it.key().startsWith(prefix)) {
                it = gameOverrides_.erase(it);
                gameChanged = true;
            } else {
                ++it;
            }
        }
        if (gameChanged) {
            persistOverrideMap(kGameOverridesKey, gameOverridesCorrupt_, gameOverrides_);
        }
        if (changed || gameChanged) { ++overrideRevision_; }
    }

    dish::screen::ResolvedStreamSettings
    resolve(const dish::screen::DisplayProbeSnapshot& display, const QString& pcId = QString(),
            const QString& appId = QString(),
            const std::optional<dish::screen::StreamSettingsOverride>& liveOverride =
                std::nullopt) const {
        return dish::screen::resolveStreamSettings(display, state().value(), pcOverride(pcId),
                                                   gameOverride(pcId, appId), liveOverride);
    }

    std::uint64_t overrideRevision() const noexcept { return overrideRevision_; }

  private:
    struct LoadedState {
        std::unique_ptr<QSettings> settings;
        dish::screen::StreamQuickSettings global;
        bool globalCorrupt = false;
        QHash<QString, dish::screen::StreamSettingsOverride> pcOverrides;
        bool pcCorrupt = false;
        QHash<QString, dish::screen::StreamSettingsOverride> gameOverrides;
        bool gameCorrupt = false;
    };

    static LoadedState loadAll(std::unique_ptr<QSettings> settings) {
        LoadedState out;
        out.global = readInitialGlobal(*settings, out.globalCorrupt);
        out.pcOverrides = readOverrideMap(*settings, kPcOverridesKey, out.pcCorrupt);
        out.gameOverrides = readOverrideMap(*settings, kGameOverridesKey, out.gameCorrupt);
        out.settings = std::move(settings);
        return out;
    }

    explicit StreamQuickSettingsStore(LoadedState loaded)
        : arch::StateSource<dish::screen::StreamQuickSettings>(std::move(loaded.global)),
          globalCorrupt_(loaded.globalCorrupt), settings_(std::move(loaded.settings)),
          pcOverridesCorrupt_(loaded.pcCorrupt), gameOverridesCorrupt_(loaded.gameCorrupt),
          pcOverrides_(std::move(loaded.pcOverrides)),
          gameOverrides_(std::move(loaded.gameOverrides)) {}

    static QJsonObject serializeGlobal(const dish::screen::StreamQuickSettings& next) {
        QJsonObject obj;
        obj.insert(
            QStringLiteral("resolution"),
            QString::fromLatin1(dish::screen::resolutionPresetWireToken(next.resolution).data()));
        obj.insert(QStringLiteral("maxWidth"), next.maxWidth);
        obj.insert(QStringLiteral("maxHeight"), next.maxHeight);
        obj.insert(QStringLiteral("maxFps"), next.maxFps);
        obj.insert(QStringLiteral("maxBitrateKbps"), next.maxBitrateKbps);
        obj.insert(QStringLiteral("hdr"),
                   QString::fromLatin1(dish::screen::hdrPreferenceWireToken(next.hdr).data()));
        obj.insert(QStringLiteral("pacing"),
                   QString::fromLatin1(dish::screen::pacingModeWireToken(next.pacing).data()));
        obj.insert(QStringLiteral("codec"),
                   QString::fromLatin1(dish::screen::codecPreferenceWireToken(next.codec).data()));
        obj.insert(QStringLiteral("chroma"),
                   QString::fromLatin1(dish::screen::chromaWireToken(next.chroma).data()));
        obj.insert(QStringLiteral("audioChannels"), next.audioChannels);
        obj.insert(
            QStringLiteral("soundStrategy"),
            QString::fromLatin1(dish::screen::soundStrategyWireToken(next.soundStrategy).data()));
        obj.insert(QStringLiteral("displayStrategy"),
                   QString::fromLatin1(
                       dish::screen::displayStrategyWireToken(next.displayStrategy).data()));
        obj.insert(
            QStringLiteral("sessionMode"),
            QString::fromLatin1(dish::screen::sessionModeWireToken(next.sessionMode).data()));
        return obj;
    }

    static dish::screen::StreamQuickSettings readInitialGlobal(QSettings& settings,
                                                               bool& corruptOut) {
        corruptOut = false;
        dish::screen::StreamQuickSettings s;
        if (settings.status() != QSettings::NoError) {
            corruptOut = true;
            return s;
        }
        const QByteArray raw = settings.value(QLatin1String(kSettingsKey)).toByteArray();
        if (raw.isEmpty()) { return s; }
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            corruptOut = true;
            return s;
        }
        const QJsonObject obj = doc.object();
        s.maxWidth = obj.value(QLatin1String("maxWidth")).toInt(0);
        s.maxHeight = obj.value(QLatin1String("maxHeight")).toInt(0);
        if (obj.contains(QLatin1String("resolution"))) {
            s.resolution = dish::screen::parseResolutionPreset(
                obj.value(QLatin1String("resolution")).toString().toStdString());
        } else if (s.maxWidth > 0 && s.maxHeight > 0) {
            s.resolution = dish::screen::resolutionPresetFromDimensions(s.maxWidth, s.maxHeight);
        }
        s.maxFps = obj.value(QLatin1String("maxFps")).toInt(0);
        s.maxBitrateKbps = obj.value(QLatin1String("maxBitrateKbps")).toInt(0);
        s.hdr = dish::screen::parseHdrPreference(
            obj.value(QLatin1String("hdr")).toString().toStdString());
        s.pacing = dish::screen::parsePacingMode(
            obj.value(QLatin1String("pacing")).toString().toStdString());
        s.codec = dish::screen::parseCodecPreference(
            obj.value(QLatin1String("codec")).toString().toStdString());
        s.chroma = dish::screen::parseChromaSubsampling(
            obj.value(QLatin1String("chroma")).toString().toStdString());
        s.audioChannels = obj.value(QLatin1String("audioChannels")).toInt(0);
        s.soundStrategy = dish::screen::parseSoundStrategy(
            obj.value(QLatin1String("soundStrategy")).toString().toStdString());
        s.displayStrategy = dish::screen::parseDisplayStrategy(
            obj.value(QLatin1String("displayStrategy")).toString().toStdString());
        s.sessionMode = dish::screen::parseSessionModePreference(
            obj.value(QLatin1String("sessionMode")).toString().toStdString());
        s.clamp();
        return s;
    }

    static QJsonObject serializeOverride(const dish::screen::StreamSettingsOverride& ov) {
        QJsonObject obj;
        if (ov.resolution.has_value()) {
            obj.insert(QStringLiteral("resolution"),
                       QString::fromLatin1(
                           dish::screen::resolutionPresetWireToken(*ov.resolution).data()));
        }
        if (ov.maxWidth.has_value()) { obj.insert(QStringLiteral("maxWidth"), *ov.maxWidth); }
        if (ov.maxHeight.has_value()) { obj.insert(QStringLiteral("maxHeight"), *ov.maxHeight); }
        if (ov.maxFps.has_value()) { obj.insert(QStringLiteral("maxFps"), *ov.maxFps); }
        if (ov.hdr.has_value()) {
            obj.insert(QStringLiteral("hdr"),
                       QString::fromLatin1(dish::screen::hdrPreferenceWireToken(*ov.hdr).data()));
        }
        if (ov.maxBitrateKbps.has_value()) {
            obj.insert(QStringLiteral("maxBitrateKbps"), *ov.maxBitrateKbps);
        }
        if (ov.pacing.has_value()) {
            obj.insert(QStringLiteral("pacing"),
                       QString::fromLatin1(dish::screen::pacingModeWireToken(*ov.pacing).data()));
        }
        if (ov.codec.has_value()) {
            obj.insert(
                QStringLiteral("codec"),
                QString::fromLatin1(dish::screen::codecPreferenceWireToken(*ov.codec).data()));
        }
        if (ov.chroma.has_value()) {
            obj.insert(QStringLiteral("chroma"),
                       QString::fromLatin1(dish::screen::chromaWireToken(*ov.chroma).data()));
        }
        if (ov.audioChannels.has_value()) {
            obj.insert(QStringLiteral("audioChannels"), *ov.audioChannels);
        }
        if (ov.soundStrategy.has_value()) {
            obj.insert(QStringLiteral("soundStrategy"),
                       QString::fromLatin1(
                           dish::screen::soundStrategyWireToken(*ov.soundStrategy).data()));
        }
        if (ov.displayStrategy.has_value()) {
            obj.insert(QStringLiteral("displayStrategy"),
                       QString::fromLatin1(
                           dish::screen::displayStrategyWireToken(*ov.displayStrategy).data()));
        }
        if (ov.sessionMode.has_value()) {
            obj.insert(
                QStringLiteral("sessionMode"),
                QString::fromLatin1(dish::screen::sessionModeWireToken(*ov.sessionMode).data()));
        }
        return obj;
    }

    static dish::screen::StreamSettingsOverride parseOverride(const QJsonObject& obj) {
        dish::screen::StreamSettingsOverride ov;
        if (obj.contains(QLatin1String("resolution"))) {
            ov.resolution = dish::screen::parseResolutionPreset(
                obj.value(QLatin1String("resolution")).toString().toStdString());
        }
        if (obj.contains(QLatin1String("maxWidth"))) {
            ov.maxWidth = obj.value(QLatin1String("maxWidth")).toInt(0);
        }
        if (obj.contains(QLatin1String("maxHeight"))) {
            ov.maxHeight = obj.value(QLatin1String("maxHeight")).toInt(0);
        }
        if (obj.contains(QLatin1String("maxFps"))) {
            ov.maxFps = obj.value(QLatin1String("maxFps")).toInt(0);
        }
        if (obj.contains(QLatin1String("hdr"))) {
            ov.hdr = dish::screen::parseHdrPreference(
                obj.value(QLatin1String("hdr")).toString().toStdString());
        }
        if (obj.contains(QLatin1String("maxBitrateKbps"))) {
            ov.maxBitrateKbps = obj.value(QLatin1String("maxBitrateKbps")).toInt(0);
        }
        if (obj.contains(QLatin1String("pacing"))) {
            ov.pacing = dish::screen::parsePacingMode(
                obj.value(QLatin1String("pacing")).toString().toStdString());
        }
        if (obj.contains(QLatin1String("codec"))) {
            ov.codec = dish::screen::parseCodecPreference(
                obj.value(QLatin1String("codec")).toString().toStdString());
        }
        if (obj.contains(QLatin1String("chroma"))) {
            ov.chroma = dish::screen::parseChromaSubsampling(
                obj.value(QLatin1String("chroma")).toString().toStdString());
        }
        if (obj.contains(QLatin1String("audioChannels"))) {
            ov.audioChannels = obj.value(QLatin1String("audioChannels")).toInt(0);
        }
        if (obj.contains(QLatin1String("soundStrategy"))) {
            ov.soundStrategy = dish::screen::parseSoundStrategy(
                obj.value(QLatin1String("soundStrategy")).toString().toStdString());
        }
        if (obj.contains(QLatin1String("displayStrategy"))) {
            ov.displayStrategy = dish::screen::parseDisplayStrategy(
                obj.value(QLatin1String("displayStrategy")).toString().toStdString());
        }
        if (obj.contains(QLatin1String("sessionMode"))) {
            ov.sessionMode = dish::screen::parseSessionModePreference(
                obj.value(QLatin1String("sessionMode")).toString().toStdString());
        }
        ov.clamp();
        return ov;
    }

    static QHash<QString, dish::screen::StreamSettingsOverride>
    readOverrideMap(QSettings& settings, const char* settingsKey, bool& corruptOut) {
        corruptOut = false;
        QHash<QString, dish::screen::StreamSettingsOverride> out;
        if (settings.status() != QSettings::NoError) {
            corruptOut = true;
            return out;
        }
        const QByteArray raw = settings.value(QLatin1String(settingsKey)).toByteArray();
        if (raw.isEmpty()) { return out; }
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            corruptOut = true;
            return out;
        }
        const QJsonObject root = doc.object();
        for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
            if (!it.value().isObject()) { continue; }
            auto ov = parseOverride(it.value().toObject());
            if (!ov.isEmpty()) { out.insert(it.key(), ov); }
        }
        return out;
    }

    void persistOverrideMap(const char* settingsKey, bool corrupt,
                            const QHash<QString, dish::screen::StreamSettingsOverride>& map) {
        if (settings_->status() != QSettings::NoError || corrupt) { return; }
        QJsonObject root;
        for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
            if (!it.value().isEmpty()) { root.insert(it.key(), serializeOverride(it.value())); }
        }
        settings_->setValue(QLatin1String(settingsKey),
                            QJsonDocument(root).toJson(QJsonDocument::Compact));
        settings_->sync();
    }

    bool globalCorrupt_ = false;
    std::unique_ptr<QSettings> settings_;
    bool pcOverridesCorrupt_ = false;
    bool gameOverridesCorrupt_ = false;
    QHash<QString, dish::screen::StreamSettingsOverride> pcOverrides_;
    QHash<QString, dish::screen::StreamSettingsOverride> gameOverrides_;
    std::uint64_t overrideRevision_ = 0U;
};

} // namespace dish::source
