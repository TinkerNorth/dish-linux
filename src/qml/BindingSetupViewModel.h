// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for binding setup, capability resolution,
// emulate-type catalog lifecycle, Bluetooth radio, and udev rule readiness,
// exposed at `App.setup`.

#pragma once

#include "Models/Models.h"
#include "composer/CatalogComposer.h"
#include "composer/ConnectionsComposer.h"
#include "core/reducer/HostAudioVerdict.h"
#include "qml/ControllerCardMaps.h"
#include "repository/MoonlightHostRepository.h"
#include "source/http/SatelliteCatalogRepository.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/system/BluetoothRadioSource.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <vector>

namespace dish::qml {

class BindingSetupViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool emulateLoading READ emulateLoading NOTIFY emulateStateChanged)
    Q_PROPERTY(QString emulateError READ emulateError NOTIFY emulateStateChanged)
    Q_PROPERTY(bool emulateStale READ emulateStale NOTIFY emulateStateChanged)
    Q_PROPERTY(bool bluetoothPresent READ bluetoothPresent NOTIFY bluetoothChanged)
    Q_PROPERTY(bool bluetoothEnabled READ bluetoothEnabled NOTIFY bluetoothChanged)
    Q_PROPERTY(bool udevRuleInstalled READ hasUdevRuleInstalled NOTIFY udevRuleInstalledChanged)
    Q_PROPERTY(int moonlightAutoType READ moonlightAutoType CONSTANT)
    Q_PROPERTY(bool runningInFlatpak READ runningInFlatpak CONSTANT)

  public:
    using UdevRuleProbe = std::function<bool()>;

    struct Deps {
        source::system::IBluetoothRadioSource* bluetoothRadio = nullptr;
        std::function<bool()> runningInFlatpak;
        std::function<source::CatalogState()> catalogState;
        std::function<void(const QString&, bool)> refreshCatalogForConnection;
        std::function<QList<composer::PickableType>(const QString&)> pickableTypesForConnection;
        std::function<int(const QString&, const QString&)> currentTypeForConnection;
        std::function<bool(const QString&, const QString&)> hasRememberedTypeForConnection;
        std::function<bool(const QString&)> hasCatalogFor;
        std::function<QHash<QString, models::CatalogHostFeatureDto>(const QString&)>
            catalogHostFeatures;
        std::function<reducer::HostAudioVerdict(const QString&)> hostControllerAudioFor;
        std::function<std::optional<models::CatalogTypeDto>(const QString&, int)> catalogTypeFor;
        std::function<QString(const QString&)> effectiveSlotId;
        std::function<QString(const QString&)> resolveCurrentSlotId;
        std::function<QString(const QString&)> resolveSlotIdForBind;
        std::function<const models::ControllerSlot*(const QString&)> slotById;
        std::function<QList<models::ControllerSlot>()> allSlots;
        std::function<SlotHardwareRoutes(const QString&)> slotHardwareRoutes;
        std::function<bool()> globalMotionEnabled;
        std::function<bool()> globalRumbleEnabled;
        std::function<bool()> globalTouchpadEnabled;
        std::function<bool()> globalLightbarFollowGame;
        std::function<bool(const QString&)> lightbarEnabledFor;
        std::function<bool(const QString&)> isMoonlightHost;
        std::function<int(const QString&)> hostSlotCapacityFor;
        std::function<QString(const QString&)> moonlightBoundHostFor;
        std::function<int(const QString&, const QString&)> moonlightBindingType;
        std::function<std::vector<composer::ConnectionRow>()> connectionRows;
        std::function<QList<source::moon::MoonlightRow>()> moonlightRows;
    };

    explicit BindingSetupViewModel(Deps deps, QObject* parent = nullptr);
    ~BindingSetupViewModel() override = default;

    BindingSetupViewModel(const BindingSetupViewModel&) = delete;
    BindingSetupViewModel& operator=(const BindingSetupViewModel&) = delete;

    void setUdevRuleProbeForTest(UdevRuleProbe probe) { udevRuleProbeForTest_ = std::move(probe); }
    void notifyCatalogStateChanged() { Q_EMIT emulateStateChanged(); }

    bool emulateLoading() const;
    QString emulateError() const;
    bool emulateStale() const;
    bool bluetoothPresent() const;
    bool bluetoothEnabled() const;
    bool hasUdevRuleInstalled() const noexcept { return udevRuleInstalled_; }
    int moonlightAutoType() const noexcept { return repository::kMoonlightControllerTypeAuto; }
    bool runningInFlatpak() const;

    Q_INVOKABLE void refreshEmulateForHost(const QString& connectionId, bool force = false);
    Q_INVOKABLE QVariantList emulateTypesForHost(const QString& connectionId) const;
    Q_INVOKABLE int emulateCurrentTypeForHost(const QString& connectionId,
                                              const QString& slotId) const;
    Q_INVOKABLE bool hasRememberedTypeForHost(const QString& connectionId,
                                              const QString& slotId) const;
    Q_INVOKABLE int moonlightResolvedType(const QString& slotId, int candidateType) const;
    Q_INVOKABLE QString moonlightBoundHost(const QString& slotId) const;
    Q_INVOKABLE int moonlightBindingType(const QString& hostId, const QString& slotId) const;
    Q_INVOKABLE QVariantList capabilityForCandidate(const QString& slotId, int type,
                                                    const QString& hostKind, const QString& hostId,
                                                    const QString& desiredPath, bool motionOn,
                                                    bool rumbleOn, int touchpadMode, bool micOn,
                                                    bool speakerOn) const;
    Q_INVOKABLE QVariantList canonicalCapabilitiesForCandidate(
        const QString& slotId, int type, const QString& hostKind, const QString& hostId,
        const QString& desiredPath, bool motionOn, bool rumbleOn, int touchpadMode, bool micOn,
        bool speakerOn) const;
    Q_INVOKABLE int hostBoundSlotCount(const QString& connectionId) const;
    Q_INVOKABLE int hostSlotCapacityFor(const QString& connectionId) const;
    Q_INVOKABLE QString displacedSlotName(const QString& connectionId) const;
    Q_INVOKABLE QString resolveSlotIdForBind(const QString& slotId) const;
    Q_INVOKABLE QVariantMap smartBindingDefault(const QString& slotId) const;
    Q_INVOKABLE bool isVerifiedModel(const QString& slotId) const;
    Q_INVOKABLE void refreshBluetoothState();
    Q_INVOKABLE void openBluetoothSettings();
    Q_INVOKABLE void refreshUdevRuleState();

  Q_SIGNALS:
    void emulateStateChanged();
    void bluetoothChanged();
    void udevRuleInstalledChanged();
    void errorMessage(const QString& message);

  private:
    bool probeUdevRuleInstalled() const;
    QString effectiveId(const QString& slotId) const;
    QVariantList solveCapabilities(const QString& slotId, int type, const QString& hostKind,
                                   const QString& hostId, const QString& desiredPath, bool motionOn,
                                   bool rumbleOn, int touchpadMode, bool micOn, bool speakerOn,
                                   bool canonical) const;

    Deps deps_;
    UdevRuleProbe udevRuleProbeForTest_;
    bool udevRuleInstalled_ = false;
};

} // namespace dish::qml
