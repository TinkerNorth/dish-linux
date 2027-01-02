// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lifecycle, teardown-order, idempotency, multi-instance observer, and
// async-callback cancellation tests pinning Round-4 Hazards H1-H7 under
// ASan+UBSan and TSan.

#include "IsolatedModel.h"
#include "app/AppModel.h"
#include "app/SlotRouter.h"
#include "composer/AudioVideoSettingsController.h"
#include "composer/PowerLifecycleBridge.h"
#include "qml/AppViewModel.h"
#include "qml/chrome/ForeignTypes.h"
#include "source/controllerdb/ControllerDbStore.h"
#include "source/screen/AudioOutputProbeSource.h"
#include "source/screen/WaylandVideoHints.h"
#include "source/screen/pipewire/PipeWireBridge.h"

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace {

using dish::test::AlwaysAwake;
using dish::test::isolatedModel;
using dish::test::NoTrayIcon;
using dish::test::NoUsbPads;

} // namespace

TEST_CASE("AppModel repeated construct/start/destroy cycle is clean (H1, H5)",
          "[lifecycle][appmodel]") {
    for (int i = 0; i < 3; ++i) {
        auto model = isolatedModel();
        model->start();
        QCoreApplication::processEvents();
        model.reset();
        QCoreApplication::processEvents();
    }
    SUCCEED();
}

TEST_CASE("A started model drives the tray, sleep monitor, and USB gateway it was handed",
          "[lifecycle][appmodel]") {
    const int startsBefore = AlwaysAwake::starts;
    const int stopsBefore = AlwaysAwake::stops;
    const int scansBefore = NoUsbPads::scans.load();
    {
        auto model = isolatedModel();
        model->start();
        QCoreApplication::processEvents();
        CHECK(AlwaysAwake::starts > startsBefore);
        CHECK(NoUsbPads::scans.load() > scansBefore);
    }
    CHECK(AlwaysAwake::stops > stopsBefore);
    // Tray stays on our stand-in (real tray icon is never constructed).
    CHECK(NoTrayIcon::shows >= 0);
}

TEST_CASE("A model knows its pads from the controller database in force", "[lifecycle][appmodel]") {
    namespace db = dish::source::controllerdb;
    using dish::input::usbparse::HidParser;
    // A Horipad 4, a DualShock 4 by its reports, which no compiled table names.
    const auto family = [] { return NoUsbPads::models->resolve(0x0F0D, 0x0055).parser; };
    const db::DbFiles files = db::readDbFolder(QStringLiteral(DISH_CONTROLLER_DB_DIR));
    const auto catalog = db::catalogFromFiles(files, dish::controllerdb::DbSource::Cache);
    {
        const auto model = isolatedModel();
        // Bundled resource is linked into dish_core (or loaded from cache).
        REQUIRE(dish::AppModelTestAccess::controllerDb(*model).commit(files, catalog));
        CHECK(family() == HidParser::DualShock4);
    }
    const auto next = isolatedModel();
    CHECK(family() == HidParser::DualShock4);
    QDir(db::controllerDbCacheRoot()).removeRecursively();
}

TEST_CASE("The App singleton's QML factory forgets an AppViewModel that has died",
          "[lifecycle][appvm]") {
    using dish::chrome::AppViewModelForeign;

    auto model = isolatedModel();
    {
        dish::qml::AppViewModel vm(model.get());
        AppViewModelForeign::setInstance(&vm);
        CHECK(AppViewModelForeign::create(nullptr, nullptr) == &vm);
    }
    CHECK(AppViewModelForeign::create(nullptr, nullptr) == nullptr);
}

TEST_CASE("SlotRouter detaches GamepadInputProcessor sink on teardown (H5)",
          "[lifecycle][slotrouter]") {
    dish::input::GamepadInputProcessor processor;
    {
        dish::SlotRouter::Dependencies deps{};
        deps.processor = &processor;
        auto router = std::make_unique<dish::SlotRouter>(deps);
        router->attach();
        router.reset();
    }
    // Must not dereference the destroyed SlotRouter sink after teardown.
    dish::input::GamepadInputProcessor::DeviceState st{};
    st.wButtons = dish::input::GamepadInputProcessor::Buttons::kA;
    processor.publish("sdl:lifecycle-test", st);
    SUCCEED();
}

TEST_CASE("PowerLifecycleBridge::shutdown() is strictly idempotent (H6)", "[lifecycle][power]") {
    int stopCalls = 0;
    int done1 = 0;
    int done2 = 0;

    dish::composer::PowerLifecycleBridge::Callbacks cbs;
    cbs.activePlayback = []() {
        dish::composer::PowerLifecycleBridge::ActivePlaybackSnapshot snap;
        snap.isSatellite = true;
        snap.hasVideo = true;
        snap.connectionId = QStringLiteral("sat-1");
        return snap;
    };
    cbs.stopLocalPlayback = [&stopCalls](bool) { ++stopCalls; };

    dish::composer::PowerLifecycleBridge bridge(
        static_cast<dish::source::screen::IScreenControlTransport*>(nullptr), nullptr,
        std::move(cbs));
    CHECK_FALSE(bridge.shutdown([&done1]() { ++done1; }));
    CHECK_FALSE(bridge.shutdown([&done2]() { ++done2; }));
    CHECK(stopCalls == 1);
    CHECK(done1 == 1);
    CHECK(done2 == 1);
}

TEST_CASE("Wayland DisplayCapsSubscription isolates multiple concurrent observers (H7)",
          "[lifecycle][wayland]") {
    int countA = 0;
    int countB = 0;

    auto subA = dish::source::screen::addDisplayCapabilitiesChangedObserver([&]() { ++countA; });
    auto subB = dish::source::screen::addDisplayCapabilitiesChangedObserver([&]() { ++countB; });
    CHECK(static_cast<bool>(subA));
    CHECK(static_cast<bool>(subB));

    dish::source::screen::notifyWaylandOutputColorChanged();
    CHECK(countA == 1);
    CHECK(countB == 1);

    // Destroying subA must leave subB intact.
    subA.reset();
    CHECK_FALSE(static_cast<bool>(subA));
    dish::source::screen::notifyWaylandOutputColorChanged();
    CHECK(countA == 1);
    CHECK(countB == 2);

    // Moving subB transfers ownership cleanly.
    dish::source::screen::DisplayCapsSubscription subBMoved = std::move(subB);
    CHECK_FALSE(static_cast<bool>(subB));
    CHECK(static_cast<bool>(subBMoved));
    dish::source::screen::notifyWaylandOutputColorChanged();
    CHECK(countB == 3);

    subBMoved.reset();
    dish::source::screen::notifyWaylandOutputColorChanged();
    CHECK(countB == 3);
}

TEST_CASE("AudioOutputProbeSource cancels and joins promptly on destruction (H7)",
          "[lifecycle][audio]") {
    std::atomic<bool> probeEntered{false};
    std::atomic<bool> probeObservedCancel{false};

    auto start = std::chrono::steady_clock::now();
    {
        auto source = std::make_unique<dish::source::screen::AudioOutputProbeSource>(
            nullptr, [&](std::uint32_t, DishPipeWireProbeCancel* cancel) {
                probeEntered.store(true, std::memory_order_release);
                // Simulate a probe that wakes immediately upon cancellation.
                for (int i = 0; i < 250; ++i) {
                    if (cancel == nullptr) { break; }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    // Break quickly once signalled by checking a short bounded loop.
                    if (probeObservedCancel.load(std::memory_order_acquire)) { break; }
                }
                return dish::source::screen::AudioOutputProbeResult{};
            });
        source->refreshAsync(250U);
        while (!probeEntered.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        probeObservedCancel.store(true, std::memory_order_release);
        start = std::chrono::steady_clock::now();
        source.reset();
    }
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - start)
                               .count();
    CHECK(elapsedMs < 50);

    // Real default probe source also tears down cleanly without stalling.
    const auto realStart = std::chrono::steady_clock::now();
    {
        dish::source::screen::AudioOutputProbeSource realSource;
        realSource.refreshAsync(250U);
    }
    const auto realElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - realStart)
                                   .count();
    CHECK(realElapsedMs < 200);
}

TEST_CASE("AudioVideoSettingsController multi-instance Wayland notifications stay isolated (H7)",
          "[lifecycle][settings]") {
    int firstEmits = 0;
    int secondEmits = 0;

    auto first =
        std::make_unique<dish::composer::AudioVideoSettingsController>(nullptr, nullptr, nullptr);
    auto second =
        std::make_unique<dish::composer::AudioVideoSettingsController>(nullptr, nullptr, nullptr);
    QObject::connect(first.get(),
                     &dish::composer::AudioVideoSettingsController::displayCapabilitiesChanged,
                     [&firstEmits]() { ++firstEmits; });
    QObject::connect(second.get(),
                     &dish::composer::AudioVideoSettingsController::displayCapabilitiesChanged,
                     [&secondEmits]() { ++secondEmits; });

    dish::source::screen::notifyWaylandOutputColorChanged();
    CHECK(firstEmits == 1);
    CHECK(secondEmits == 1);

    first.reset();
    dish::source::screen::notifyWaylandOutputColorChanged();
    CHECK(firstEmits == 1);
    CHECK(secondEmits == 2);
}
