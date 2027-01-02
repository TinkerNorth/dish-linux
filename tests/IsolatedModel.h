// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A whole AppModel for a test, with a stand-in for everything of this PC it would reach.

#pragma once

#include "app/AppModel.h"
#include "core/controllerdb/PadModel.h"
#include "HotPathRig.h"
#include "repository/MachineAnchorPort.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/notification/DesktopNotifier.h"
#include "source/system/BackgroundPortal.h"
#include "source/system/BluetoothRadioSource.h"
#include "source/system/DisplayTopologySource.h"
#include "source/system/SleepMonitor.h"
#include "source/system/ThreadPriority.h"
#include "source/system/WakeInhibitor.h"
#include "source/tray/TrayIcon.h"

#include <QList>
#include <QString>

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <thread>
#include <type_traits>
#include <vector>

namespace dish::test {

// Leaving something out never means the real one.
static_assert(!std::is_default_constructible_v<AppModel>);

class NoopPriorityBus final : public source::PriorityBus {
  public:
    std::optional<QString> send(source::PriorityBroker, const QDBusMessage&) override {
        return std::nullopt;
    }
};

class NoopWakeInhibitor final : public source::WakeInhibitor {
  public:
    explicit NoopWakeInhibitor(QObject* parent = nullptr) : WakeInhibitor(parent) {}

    void apply(const reducer::KeepAwakeHold& hold, const QString&) override { held_ = hold; }
    reducer::KeepAwakeHold held() const override { return held_; }

  private:
    reducer::KeepAwakeHold held_{};
};

class AlwaysAwake final : public source::SleepMonitor {
  public:
    static inline int starts = 0;
    static inline int stops = 0;
    void start() override { ++starts; }
    void stop() override { ++stops; }
};

class NoTrayIcon final : public source::TrayIcon {
  public:
    static inline int shows = 0;
    static inline int hides = 0;
    void show() override { ++shows; }
    void hide() override { ++hides; }
    bool isAvailable() const override { return false; }
    void setPresentation(const reducer::TrayPresentation&) override {}
};

class NoNotifier final : public source::DesktopNotifier {
  public:
    void notify(const QString&, const QString&) override {}
};

class NoBackgroundPortal final : public source::BackgroundPortal {
  public:
    void setStatus(const QString&) override {}
    void clearStatus() override {}
    void requestAutostart(bool, const QString&) override {}
};

class NoBluetoothRadio final : public source::system::IBluetoothRadioSource {
  public:
    bool present() const noexcept override { return false; }
    bool enabled() const noexcept override { return false; }
    void refresh() override {}
};

class NoDisplayTopology final : public source::system::IDisplayTopologyPort {
  public:
    void setActiveScreenObject(QObject*) override {}
    QObject* activeScreenObject() const noexcept override { return nullptr; }
    screen::DisplayProbeSnapshot probeCurrentDisplay() const override { return {}; }
};

class NoUsbPads final : public hotpath::FakeDualSenseGateway {
  public:
    static inline const controllerdb::PadModelResolver* models = nullptr;
    static inline std::atomic<int> scans{0};

    explicit NoUsbPads(const controllerdb::PadModelResolver& handedOver) { models = &handedOver; }

    std::vector<source::usb::UsbDeviceInfo> enumerate() override {
        ++scans;
        return {};
    }

    void startHotplugMonitor(const ScanCallback& onScan) override {
        onScan_ = onScan;
        if (onScan_) { onScan_(enumerate()); }
    }

    void stopHotplugMonitor() override { onScan_ = {}; }

    void requestScan() override {
        if (onScan_) { onScan_(enumerate()); }
    }

  private:
    ScanCallback onScan_;
};

// A sweep that finds nobody and stays quiet until cancelled.
inline QList<models::DiscoveredServer> scanSatellitesUntilCancelled(const std::atomic<bool>* c) {
    while (c != nullptr && !c->load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return {};
}

inline QList<source::moon::DiscoveredMoonlightHost>
scanMoonlightUntilCancelled(const std::atomic<bool>* c) {
    while (c != nullptr && !c->load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return {};
}

inline std::unique_ptr<AppModel> isolatedModel() {
    AppModel::Surroundings s;
    s.priorityBus = std::make_unique<NoopPriorityBus>();
    s.inhibitor = std::make_unique<NoopWakeInhibitor>();
    s.sleepMonitor = std::make_unique<AlwaysAwake>();
    s.tray = std::make_unique<NoTrayIcon>();
    s.notifier = std::make_unique<NoNotifier>();
    s.backgroundPortal = std::make_unique<NoBackgroundPortal>();
    s.bluetoothRadio = std::make_unique<NoBluetoothRadio>();
    s.displayTopology = std::make_unique<NoDisplayTopology>();
    s.machineAnchor =
        std::make_shared<repository::StaticMachineAnchor>("11112222333344445555666677778888");
    s.usb = [](const source::PriorityRequester*, const controllerdb::PadModelResolver& m) {
        return std::make_unique<NoUsbPads>(m);
    };
    s.wifiScan = &scanSatellitesUntilCancelled;
    s.moonlightScan = &scanMoonlightUntilCancelled;
    return std::make_unique<AppModel>(std::move(s));
}

} // namespace dish::test

namespace dish {

class AppModelTestAccess {
  public:
    static source::controllerdb::ControllerDbStore& controllerDb(AppModel& model) {
        return *model.controllerDbStore_;
    }
};

} // namespace dish
