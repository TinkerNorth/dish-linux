// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for the 4-tier D-103 / D-110 stream settings
// cascade (Global -> Per-PC -> Per-Game -> Live session) and display probing,
// exposed at `App.streamSettings`.

#pragma once

#include "composer/MultiStreamController.h"
#include "source/store/StreamQuickSettingsStore.h"

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace dish::qml {

class StreamSettingsViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(
        QVariantMap streamQuickSettings READ streamQuickSettings NOTIFY streamSettingsChanged)
    Q_PROPERTY(
        QVariantMap globalStreamSettings READ globalStreamSettings NOTIFY streamSettingsChanged)
    Q_PROPERTY(QVariantMap liveStreamSettings READ liveStreamSettings NOTIFY streamSettingsChanged)
    Q_PROPERTY(QString resolvedAutoDisplaySummary READ resolvedAutoDisplaySummary NOTIFY
                   displayCapabilitiesChanged)
    Q_PROPERTY(
        QVariantMap displayCapabilities READ displayCapabilities NOTIFY displayCapabilitiesChanged)

  public:
    struct Deps {
        composer::MultiStreamController* multiStream = nullptr;
        source::StreamQuickSettingsStore* store = nullptr;
        std::function<bool(const QString&)> isMoonlightHost;
        std::function<QVariantMap()> playWindowState;
    };

    explicit StreamSettingsViewModel(Deps deps, QObject* parent = nullptr);
    ~StreamSettingsViewModel() override = default;

    StreamSettingsViewModel(const StreamSettingsViewModel&) = delete;
    StreamSettingsViewModel& operator=(const StreamSettingsViewModel&) = delete;

    QString resolvedAutoDisplaySummary() const;
    QVariantMap displayCapabilities() const;
    QVariantMap streamQuickSettings() const;
    QVariantMap globalStreamSettings() const;
    QVariantMap liveStreamSettings() const;

    Q_INVOKABLE void setGlobalStreamSettings(const QVariantMap& map);
    Q_INVOKABLE void resetGlobalStreamSettings();
    Q_INVOKABLE QVariantMap pcStreamSettings(const QString& pcId) const;
    Q_INVOKABLE void setPcStreamSettings(const QString& pcId, const QVariantMap& patch);
    Q_INVOKABLE void resetPcStreamSettings(const QString& pcId);
    Q_INVOKABLE bool hasPcStreamOverrides(const QString& pcId) const;
    Q_INVOKABLE QVariantMap gameStreamSettings(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void setGameStreamSettings(const QString& pcId, const QString& appId,
                                           const QVariantMap& patch);
    Q_INVOKABLE void resetGameStreamSettings(const QString& pcId, const QString& appId);
    Q_INVOKABLE bool hasGameStreamOverrides(const QString& pcId, const QString& appId) const;
    Q_INVOKABLE void setLiveStreamSettings(const QVariantMap& patch);
    Q_INVOKABLE void setLiveVideoSettings(const QVariantMap& patch);
    Q_INVOKABLE void setLiveAudioSettings(const QVariantMap& patch);
    Q_INVOKABLE void resetLiveVideoSettings();
    Q_INVOKABLE void resetLiveAudioSettings();
    Q_INVOKABLE bool saveLiveSettingsForGame();
    Q_INVOKABLE bool saveLiveVideoForGame();
    Q_INVOKABLE bool saveLiveVideoForPc();
    Q_INVOKABLE bool saveLiveAudioForGame();
    Q_INVOKABLE bool saveLiveAudioForPc();
    Q_INVOKABLE void lowerBitrateForCongestion();
    Q_INVOKABLE void switchCodecToH264();

    void resetLiveStreamSettings();
    bool saveLiveSettingsForPc();
    void setTestDisplayProbe(const dish::screen::DisplayProbeSnapshot& snap) {
        testDisplayProbe_ = snap;
        Q_EMIT displayCapabilitiesChanged();
    }
    void setTestSaveForGameHook(std::function<void()> hook) {
        testSaveForGameHook_ = std::move(hook);
    }
    void clearTestOverrides() {
        fallbackLiveOverride_.reset();
        testDisplayProbe_.reset();
        testSaveForGameHook_ = {};
        Q_EMIT streamSettingsChanged();
    }

  Q_SIGNALS:
    void streamSettingsChanged();
    void displayCapabilitiesChanged();

  private:
    dish::screen::DisplayProbeSnapshot currentDisplay() const;
    QVariantMap hostCapsMapFor(const QString& pcId) const;

    Deps deps_;
    std::optional<dish::screen::DisplayProbeSnapshot> testDisplayProbe_;
    std::optional<dish::screen::StreamSettingsOverride> fallbackLiveOverride_;
    std::function<void()> testSaveForGameHook_;
};

} // namespace dish::qml
