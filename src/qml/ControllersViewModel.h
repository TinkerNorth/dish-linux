// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Bounded-context QML facade for controller slots, bindings, deadzones,
// raw-joystick remapping, per-slot feature switches, and mic indicator,
// exposed at `App.controllers`.

#pragma once

#include "Input/JoystickMapping.h"
#include "Models/Models.h"
#include "composer/CaptureModeCoordinator.h"
#include "composer/ConnectionsComposer.h"
#include "composer/SlotIdentityTracker.h"
#include "core/input/Deadzones.h"
#include "core/input/SteamTrackpads.h"
#include "core/reducer/MicIndicatorState.h"
#include "qml/ControllerCardMaps.h"
#include "qml/SlotListModel.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dish {
class FeatureSettings;
} // namespace dish

namespace dish::input {
class SDLGamepadBridge;
} // namespace dish::input

namespace dish::repository {
class DeadzoneRepository;
} // namespace dish::repository

namespace dish::source {
class MicEnabledStore;
class MotionEnabledStore;
class RumbleEnabledStore;
class SpeakerEnabledStore;
class TouchpadModeStore;
class TrackpadPickStore;
} // namespace dish::source

namespace dish::qml {

class ControllersViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(dish::qml::SlotListModel* slotModel READ slotModel CONSTANT)
    Q_PROPERTY(dish::qml::SlotListModel* bindingModel READ bindingModel CONSTANT)
    Q_PROPERTY(int slotCount READ slotCount NOTIFY stateChanged)
    Q_PROPERTY(QString defaultPadSlotId READ defaultPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(QString defaultUnboundPadSlotId READ defaultUnboundPadSlotId NOTIFY stateChanged)
    Q_PROPERTY(int boundSlotCount READ boundSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int unboundBindableSlotCount READ unboundBindableSlotCount NOTIFY stateChanged)
    Q_PROPERTY(int streamingSlotCount READ streamingSlotCount NOTIFY stateChanged)
    Q_PROPERTY(QString micIndicator READ micIndicator NOTIFY stateChanged)
    Q_PROPERTY(
        QString activeGamepadFamily READ activeGamepadFamily NOTIFY activeGamepadFamilyChanged)
    Q_PROPERTY(bool lightbarFollowGame READ lightbarFollowGame WRITE setLightbarFollowGame NOTIFY
                   lightbarChanged)
    Q_PROPERTY(bool globalMotionEnabled READ globalMotionEnabled WRITE setGlobalMotionEnabled NOTIFY
                   globalFeaturesChanged)
    Q_PROPERTY(bool globalRumbleEnabled READ globalRumbleEnabled WRITE setGlobalRumbleEnabled NOTIFY
                   globalFeaturesChanged)
    Q_PROPERTY(bool globalTouchpadEnabled READ globalTouchpadEnabled WRITE setGlobalTouchpadEnabled
                   NOTIFY globalFeaturesChanged)

  public:
    struct Deps {
        composer::SlotIdentityTracker* slotTracker = nullptr;
        composer::CaptureModeCoordinator* capture = nullptr;
        FeatureSettings* featureSettings = nullptr;
        const input::SDLGamepadBridge* bridge = nullptr;
        repository::DeadzoneRepository* deadzoneRepo = nullptr;
        source::MotionEnabledStore* motionStore = nullptr;
        source::RumbleEnabledStore* rumbleStore = nullptr;
        source::MicEnabledStore* micStore = nullptr;
        source::SpeakerEnabledStore* speakerStore = nullptr;
        source::TouchpadModeStore* touchpadModeStore = nullptr;
        source::TrackpadPickStore* trackpadPickStore = nullptr;

        std::function<QList<models::ControllerSlot>()> allSlots;
        std::function<bool()> isHandheldMode;
        std::function<QString()> activeGamepadFamily;
        std::function<reducer::MicIndicatorState()> micIndicator;
        std::function<SlotHardwareRoutes(const QString&)> slotHardwareRoutes;
        std::function<void(const QString&, const QString&)> bindSatellite;
        std::function<void(const QString&)> unbindSlot;
        std::function<void(const QString&, const QString&)> bindMoonlight;
        std::function<void(int, int, const QString&)> setPathChoice;
        std::function<void(const QString&, const input::deadzone::Deadzones&)> applyDeadzones;
        std::function<input::JoystickRemap(int, int)> remapFor;
        std::function<void(int, int, const input::JoystickRemap&)> setJoystickRemap;
        std::function<void(int, int)> clearJoystickRemap;
        std::function<QString(const QString&)> moonlightBoundHostFor;
        std::function<int(const QString&, const QString&)> moonlightBindingType;
        std::function<int(const QString&, const QString&)> currentTypeForConnection;
        std::function<std::optional<bool>(const QString&)> moonlightTouchReachesHost;
        std::function<std::uint8_t(const QString&)> declaredTouchpadMode;
        std::function<QHash<QString, models::CatalogHostFeatureDto>(const QString&)>
            catalogHostFeatures;
        std::function<QString(const QString&)> boundHubHostFor;
        std::function<input::usbparse::SteamTrackpads(const QString&)> steamTrackpadsFor;
        std::function<input::usbparse::TrackpadPick(const QString&)> trackpadPickFor;
        std::function<void(const QString&, const std::string&)> setSlotTrackpadPick;
        std::function<void(const QString&)> toggleSlotMicMute;
        std::function<void()> toggleAllMics;
        std::function<QVariantList(const QString&, int, const QString&, const QString&,
                                   const QString&, bool, bool, int, bool, bool)>
            canonicalCapabilities;
        std::function<void()> onCountsUpdated;
    };

    explicit ControllersViewModel(Deps deps, QObject* parent = nullptr);
    ~ControllersViewModel() override = default;

    ControllersViewModel(const ControllersViewModel&) = delete;
    ControllersViewModel& operator=(const ControllersViewModel&) = delete;

    SlotListModel* slotModel() noexcept { return &slotModel_; }
    SlotListModel* bindingModel() noexcept { return &bindingModel_; }

    int slotCount() const noexcept { return slotCount_; }
    QString defaultPadSlotId() const { return defaultPadSlotId_; }
    QString defaultUnboundPadSlotId() const { return defaultUnboundPadSlotId_; }
    int boundSlotCount() const noexcept { return boundSlotCount_; }
    int unboundBindableSlotCount() const noexcept { return unboundBindableSlotCount_; }
    int streamingSlotCount() const noexcept { return streamingSlotCount_; }
    QString micIndicator() const;
    QString activeGamepadFamily() const;
    bool lightbarFollowGame() const;
    bool globalMotionEnabled() const;
    bool globalRumbleEnabled() const;
    bool globalTouchpadEnabled() const;

    Q_INVOKABLE void setLightbarFollowGame(bool followGame);
    Q_INVOKABLE void setGlobalMotionEnabled(bool enabled);
    Q_INVOKABLE void setGlobalRumbleEnabled(bool enabled);
    Q_INVOKABLE void setGlobalTouchpadEnabled(bool enabled);

    void applySlotsState(const QList<models::ControllerSlot>& slotList);
    void applySlotRates(const QList<models::ControllerSlot>& slotList);
    void applyConnectionRows(const std::vector<composer::ConnectionRow>& rows);
    void notifyActiveGamepadFamilyChanged() { Q_EMIT activeGamepadFamilyChanged(); }

    QString effectiveSlotId(const QString& slotId) const;
    QString resolveCurrentSlotId(const QString& slotId) const;
    const models::ControllerSlot* slotById(const QString& slotId) const;
    QString touchpadRoutingFor(const QString& slotId) const;

    Q_INVOKABLE void bindSlot(const QString& slotId, const QString& connectionId);
    Q_INVOKABLE void unbindSlot(const QString& slotId);
    Q_INVOKABLE void setSlotPath(const QString& slotId, const QString& choice);
    Q_INVOKABLE void bindMoonlight(const QString& slotId, const QString& uuid);
    Q_INVOKABLE QVariantMap slotDetail(const QString& slotId) const;
    Q_INVOKABLE QVariantMap directOffer() const;
    Q_INVOKABLE QVariantList carriedPads(const QString& connectionId) const;
    Q_INVOKABLE QVariantMap bindingFeatures(const QString& slotId) const;
    Q_INVOKABLE QVariantList deadzoneDevices() const;
    Q_INVOKABLE void setDeadzones(const QString& deviceId, int stickFlat, int triggerFlat);
    Q_INVOKABLE void setMotionEnabled(const QString& deviceId, bool enabled);
    Q_INVOKABLE QVariantMap slotRemap(const QString& slotId) const;
    Q_INVOKABLE void assignSlotInput(const QString& slotId, const QString& target, int kind,
                                     int index);
    Q_INVOKABLE void setSlotInvert(const QString& slotId, const QString& which, bool on);
    Q_INVOKABLE void resetSlotRemap(const QString& slotId);
    Q_INVOKABLE void startInputCapture(const QString& slotId);
    Q_INVOKABLE void stopInputCapture();
    Q_INVOKABLE QString touchpadModeFor(const QString& connectionId) const;
    Q_INVOKABLE void setTouchpadMode(const QString& connectionId, const QString& mode);
    Q_INVOKABLE QString steamTrackpadsFor(const QString& slotId) const;
    Q_INVOKABLE QString trackpadPickFor(const QString& slotId) const;
    Q_INVOKABLE QStringList trackpadPickChoicesFor(const QString& slotId) const;
    Q_INVOKABLE void setTrackpadPick(const QString& slotId, const QString& pick);
    Q_INVOKABLE bool motionEnabledFor(const QString& slotId) const;
    Q_INVOKABLE bool rumbleEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setRumbleEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool lightbarEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setLightbarEnabled(const QString& slotId, bool followGame);
    Q_INVOKABLE bool micEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setMicEnabled(const QString& slotId, bool on);
    Q_INVOKABLE bool speakerEnabledFor(const QString& slotId) const;
    Q_INVOKABLE void setSpeakerEnabled(const QString& slotId, bool on);
    Q_INVOKABLE void toggleSlotMicMute(const QString& slotId);
    Q_INVOKABLE void toggleAllMics();

  Q_SIGNALS:
    void stateChanged();
    void slotRatesChanged();
    void deadzonesChanged();
    void lightbarChanged();
    void globalFeaturesChanged();
    void rawInputCaptured(const QString& slotId, int kind, int index, int value);
    void activeGamepadFamilyChanged();

  private:
    std::optional<std::pair<int, int>> resolveSlotVidPid(const QString& slotId) const;
    void emitDeadzonesIfChanged();

    Deps deps_;
    SlotListModel slotModel_;
    SlotListModel bindingModel_;
    QList<models::ControllerSlot> cachedSlots_;
    int slotCount_ = 0;
    QString defaultPadSlotId_;
    QString defaultUnboundPadSlotId_;
    int boundSlotCount_ = 0;
    int unboundBindableSlotCount_ = 0;
    int streamingSlotCount_ = 0;
    QVariantList lastDeadzoneDevices_;
};

} // namespace dish::qml
