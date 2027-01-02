// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Which standing Moonlight bindings the app model puts back when the slot list moves, and under
// which slot: a pad is followed by its identity, and SDL's instance id is the order pads were
// plugged, not the pad.

#include "source/moonlight/MoonlightBindingReattach.h"

#include "IsolatedModel.h"
#include "QSettingsFixture.h"
#include "composer/CaptureModeCoordinator.h"
#include "composer/SlotIdentityTracker.h"
#include "qml/AppViewModelWiring.h"
#include "qml/ControllersViewModel.h"
#include "repository/MoonlightHostRepository.h"
#include "source/moonlight/MoonlightManager.h"

#include <catch2/catch_test_macros.hpp>

#include <QSet>
#include <QString>

#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

using dish::repository::MoonlightBinding;
using dish::source::moon::bindingsToReattach;
using dish::source::moon::PresentPad;

namespace {

const QString kPad = QStringLiteral("sdl:1");
const QString kOtherPad = QStringLiteral("sdl:2");
const QString kHost = QStringLiteral("host-a");
const QString kDualSense = QStringLiteral("guid:0300aabb/serial:11:22:33");
const QString kSecondDualSense = QStringLiteral("guid:0300aabb/serial:44:55:66");

MoonlightBinding standing(const QString& slot, const QString& identity = QString()) {
    MoonlightBinding binding;
    binding.slotId = slot;
    binding.hostUuid = kHost;
    binding.padIdentity = identity;
    return binding;
}

std::vector<PresentPad> here(std::initializer_list<PresentPad> pads) { return pads; }

const QSet<QString> kNone;

} // namespace

TEST_CASE("a record without an identity follows its slot id and learns the pad's identity",
          "[moonlight][binding][reattach]") {
    const auto plan =
        bindingsToReattach({standing(kPad)}, here({{kPad, kDualSense}}), kNone, kNone, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == kPad);
    CHECK(plan.front().binding.hostUuid == kHost);
    CHECK(plan.front().slotId == kPad);
    CHECK(plan.front().identity == kDualSense);
}

TEST_CASE("a record with an identity follows its pad to the slot it holds now",
          "[moonlight][binding][reattach]") {
    const auto plan = bindingsToReattach({standing(kPad, kDualSense)},
                                         here({{kOtherPad, kDualSense}}), kNone, kNone, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == kPad);
    CHECK(plan.front().slotId == kOtherPad);
    CHECK(plan.front().identity == kDualSense);
}

TEST_CASE("a record with an identity ignores another pad that took its old slot id",
          "[moonlight][binding][reattach]") {
    CHECK(bindingsToReattach({standing(kPad, kDualSense)}, here({{kPad, kSecondDualSense}}), kNone,
                             kNone, kNone)
              .empty());
}

TEST_CASE("two records of one identity take two pads, never the same one",
          "[moonlight][binding][reattach]") {
    const auto plan = bindingsToReattach(
        {standing(kPad, kDualSense), standing(kOtherPad, kDualSense)},
        here({{kOtherPad, kDualSense}, {kPad, kDualSense}}), kNone, kNone, kNone);
    REQUIRE(plan.size() == 2);
    CHECK(plan[0].slotId == kOtherPad);
    CHECK(plan[1].slotId == kPad);
}

TEST_CASE("a pad that is not here, already drives its host, or rides a satellite is left alone",
          "[moonlight][binding][reattach]") {
    CHECK(bindingsToReattach({standing(kPad)}, {}, kNone, kNone, kNone).empty());
    CHECK(bindingsToReattach({standing(kPad)}, here({{kPad, {}}}), {kPad}, kNone, kNone).empty());
    CHECK(bindingsToReattach({standing(kPad)}, here({{kPad, {}}}), kNone, {kPad}, kNone).empty());
}

TEST_CASE("the checks apply to the slot the pad holds now, not the one the record names",
          "[moonlight][binding][reattach]") {
    const auto standingPad = standing(kPad, kDualSense);
    const auto present = here({{kOtherPad, kDualSense}});
    CHECK(bindingsToReattach({standingPad}, present, {kOtherPad}, kNone, kNone).empty());
    CHECK(bindingsToReattach({standingPad}, present, kNone, {kOtherPad}, kNone).empty());
    CHECK(bindingsToReattach({standingPad}, present, kNone, kNone, {kOtherPad}).empty());
    CHECK(bindingsToReattach({standingPad}, present, {kPad}, {kPad}, {kPad}).size() == 1);
}

TEST_CASE("a binding already tried since the pad appeared is not asked again",
          "[moonlight][binding][reattach]") {
    CHECK(bindingsToReattach({standing(kPad)}, here({{kPad, {}}}), kNone, kNone, {kPad}).empty());
}

TEST_CASE("a record never lands on a slot that carries no binding",
          "[moonlight][binding][reattach]") {
    // A receiver's card is listed under the id its one pad had before the slots were pads of
    // their own, so an old record names it; the card carries no binding, and the record waits.
    CHECK(
        bindingsToReattach({standing(kPad)}, here({{kPad, kDualSense, false}}), kNone, kNone, kNone)
            .empty());
    CHECK(bindingsToReattach({standing(kOtherPad, kDualSense)}, here({{kPad, kDualSense, false}}),
                             kNone, kNone, kNone)
              .empty());
}

TEST_CASE("only the bindings whose pads are here are put back", "[moonlight][binding][reattach]") {
    const auto plan = bindingsToReattach({standing(kPad), standing(kOtherPad)},
                                         here({{kOtherPad, {}}}), kNone, kNone, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().slotId == kOtherPad);
}

TEST_CASE("an already-bound pad keeps its own record ahead of an unmatched same-identity record",
          "[moonlight][binding][reattach]") {
    MoonlightBinding waiting = standing(QStringLiteral("saved:0"), kDualSense);
    waiting.hostUuid = QStringLiteral("host-a");
    MoonlightBinding alreadyMet = standing(kPad, kDualSense);
    alreadyMet.hostUuid = QStringLiteral("host-b");

    const auto plan = bindingsToReattach({waiting, alreadyMet},
                                         here({{kPad, kDualSense}, {kOtherPad, kDualSense}}),
                                         {kPad}, kNone, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == QStringLiteral("saved:0"));
    CHECK(plan.front().binding.hostUuid == QStringLiteral("host-a"));
    CHECK(plan.front().slotId == kOtherPad);
}

TEST_CASE("an identity-bearing record wins over an earlier legacy slot-only record",
          "[moonlight][binding][reattach]") {
    MoonlightBinding legacy = standing(kPad);
    legacy.hostUuid = QStringLiteral("host-a");
    MoonlightBinding named = standing(QStringLiteral("saved:1"), kDualSense);
    named.hostUuid = QStringLiteral("host-b");

    const auto plan =
        bindingsToReattach({legacy, named}, here({{kPad, kDualSense}}), kNone, kNone, kNone);
    REQUIRE(plan.size() == 1);
    CHECK(plan.front().binding.slotId == QStringLiteral("saved:1"));
    CHECK(plan.front().binding.hostUuid == QStringLiteral("host-b"));
    CHECK(plan.front().slotId == kPad);
}

namespace {

const QString kHostA = QStringLiteral("host-a");
const QString kHostB = QStringLiteral("host-b");
const QString kPadA = QStringLiteral("guid:030000005e0400008e02000000007801/serial:aa-11");
const QString kPadB = QStringLiteral("guid:0300509d4c050000e60c000000016800/serial:7c-66-ef");
const QString kPadC = QStringLiteral("guid:0300aaaa4c050000e60c000000016800/serial:11-22-33");

std::shared_ptr<QSettings> settingsWithTwoHosts() {
    auto settings = dish::test::makeSharedSettings();
    dish::repository::MoonlightHostRepository repo(settings);
    for (const auto& [uuid, name] : {std::make_pair(kHostA, QStringLiteral("Study PC")),
                                     std::make_pair(kHostB, QStringLiteral("Living Room PC"))}) {
        dish::repository::MoonlightHost host;
        host.uuid = uuid;
        host.name = name;
        host.address = QStringLiteral("127.0.0.1");
        repo.upsert(host);
    }
    return settings;
}

// One run of Dish's Moonlight reattach pipeline on settings left by earlier runs, mirroring
// AppModel::reattachMoonlightBindings and MoonlightManager::dropPadNumbers.
class MultiPadRun {
  public:
    explicit MultiPadRun(const std::shared_ptr<QSettings>& settings)
        : moonlight_(settings, nullptr, nullptr, &dish::test::scanMoonlightUntilCancelled) {}

    void plugIn(const QString& slotId, const QString& padIdentity) {
        present_.push_back({slotId, padIdentity, true});
        reattach();
    }

    void plugInMany(std::initializer_list<std::pair<QString, QString>> pads) {
        for (const auto& [slotId, identity] : pads) {
            present_.push_back({slotId, identity, true});
        }
        reattach();
    }

    void bind(const QString& slotId, const QString& hostUuid) {
        MoonlightBinding record;
        record.slotId = slotId;
        record.hostUuid = hostUuid;
        for (const auto& pad : present_) {
            if (pad.slotId == slotId) {
                record.padIdentity = pad.identity;
                break;
            }
        }
        moonlight_.rememberBinding(record);
        moonlight_.bindController(slotId, hostUuid, dish::moonproto::kControllerTypeAuto, {});
    }

    void unbind(const QString& slotId) {
        moonlight_.forgetBinding(slotId);
        moonlight_.unbindController(slotId);
    }

    QString hostOf(const QString& slotId) const { return moonlight_.boundHostFor(slotId); }
    std::vector<MoonlightBinding> saved() const { return moonlight_.standingBindings(); }

  private:
    void reattach() {
        QSet<QString> presentIds;
        QSet<QString> driving;
        for (const auto& pad : present_) {
            presentIds.insert(pad.slotId);
            if (!moonlight_.boundHostFor(pad.slotId).isEmpty()) { driving.insert(pad.slotId); }
        }
        for (auto it = tried_.begin(); it != tried_.end();) {
            it = presentIds.contains(*it) ? std::next(it) : tried_.erase(it);
        }
        const auto plan =
            bindingsToReattach(moonlight_.standingBindings(), present_, driving, kNone, tried_);
        for (const auto& item : plan) {
            tried_.insert(item.slotId);
            MoonlightBinding binding = item.binding;
            if (binding.slotId != item.slotId || binding.padIdentity != item.identity) {
                moonlight_.forgetBinding(binding.slotId);
                binding.slotId = item.slotId;
                binding.padIdentity = item.identity;
                moonlight_.rememberBinding(binding);
            }
            moonlight_.bindController(binding.slotId, binding.hostUuid, binding.controllerType, {});
        }
    }

    std::vector<PresentPad> present_;
    QSet<QString> tried_;
    dish::source::moon::MoonlightManager moonlight_;
};

std::shared_ptr<QSettings> settingsWithTwoBoundPads() {
    auto settings = settingsWithTwoHosts();
    MultiPadRun first(settings);
    first.plugInMany({{QStringLiteral("sdl:0"), kPadA}, {QStringLiteral("sdl:1"), kPadB}});
    first.bind(QStringLiteral("sdl:0"), kHostA);
    first.bind(QStringLiteral("sdl:1"), kHostB);
    return settings;
}

} // namespace

TEST_CASE("E4: two bound pads connecting in the opposite order keep both records",
          "[moonlight][binding][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugIn(QStringLiteral("sdl:0"), kPadB);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostB);
    CHECK(next.saved().size() == 2);

    next.plugIn(QStringLiteral("sdl:1"), kPadA);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostB);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostA);
    CHECK(next.saved().size() == 2);
}

TEST_CASE("E4b: two bound pads whose slot ids both shifted keep both records",
          "[moonlight][binding][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugIn(QStringLiteral("sdl:1"), kPadA);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostA);
    CHECK(next.saved().size() == 2);

    next.plugIn(QStringLiteral("sdl:2"), kPadB);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostA);
    CHECK(next.hostOf(QStringLiteral("sdl:2")) == kHostB);
    CHECK(next.saved().size() == 2);
}

TEST_CASE("E4c: binding a third pad while the two bound pads are away keeps all three records",
          "[moonlight][binding][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugIn(QStringLiteral("sdl:0"), kPadC);
    next.bind(QStringLiteral("sdl:0"), kHostB);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostB);
    CHECK(next.saved().size() == 3);
}

TEST_CASE("E4d: using only the second pad for a run leaves the first pad's binding",
          "[moonlight][binding][reattach]") {
    const auto settings = settingsWithTwoBoundPads();
    {
        MultiPadRun day(settings);
        day.plugIn(QStringLiteral("sdl:0"), kPadB);
        CHECK(day.hostOf(QStringLiteral("sdl:0")) == kHostB);
        CHECK(day.saved().size() == 2);
    }
    MultiPadRun later(settings);
    later.plugIn(QStringLiteral("sdl:0"), kPadA);
    CHECK(later.hostOf(QStringLiteral("sdl:0")) == kHostA);
    CHECK(later.saved().size() == 2);
}

TEST_CASE("E4e: unbinding one of two swapped pads leaves the other's record",
          "[moonlight][binding][reattach]") {
    MultiPadRun next(settingsWithTwoBoundPads());
    next.plugInMany({{QStringLiteral("sdl:0"), kPadB}, {QStringLiteral("sdl:1"), kPadA}});
    next.unbind(QStringLiteral("sdl:0"));
    CHECK(next.hostOf(QStringLiteral("sdl:0")).isEmpty());
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostA);
    REQUIRE(next.saved().size() == 1);
    CHECK(next.saved().front().padIdentity == kPadA);
    CHECK(next.saved().front().hostUuid == kHostA);
}

TEST_CASE("E4f: two same-identity pads keep both records across restart",
          "[moonlight][binding][reattach]") {
    const auto settings = settingsWithTwoHosts();
    {
        MultiPadRun first(settings);
        first.plugInMany(
            {{QStringLiteral("sdl:0"), kDualSense}, {QStringLiteral("sdl:1"), kDualSense}});
        first.bind(QStringLiteral("sdl:0"), kHostA);
        first.bind(QStringLiteral("sdl:1"), kHostB);
    }
    MultiPadRun next(settings);
    next.plugIn(QStringLiteral("sdl:0"), kDualSense);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostA);
    CHECK(next.saved().size() == 2);

    next.plugIn(QStringLiteral("sdl:1"), kDualSense);
    CHECK(next.hostOf(QStringLiteral("sdl:0")) == kHostA);
    CHECK(next.hostOf(QStringLiteral("sdl:1")) == kHostB);
    CHECK(next.saved().size() == 2);
}

TEST_CASE("ControllersViewModel wiring persists and retires standing Moonlight bindings",
          "[moonlight][binding][reattach]") {
    auto model = dish::test::isolatedModel();
    dish::composer::SlotIdentityTracker tracker;
    dish::composer::CaptureModeCoordinator capture;
    auto deps = dish::qml::buildControllersDeps(
        model.get(), &tracker, &capture, [] { return false; }, [] { return nullptr; }, [] {});
    dish::qml::ControllersViewModel vm(std::move(deps));

    vm.bindMoonlight(QStringLiteral("sdl:0"), kHostA);
    const auto remembered = model->moonlight()->standingBinding(QStringLiteral("sdl:0"));
    REQUIRE(remembered.has_value());
    CHECK(remembered->hostUuid == kHostA);

    vm.unbindSlot(QStringLiteral("sdl:0"));
    CHECK_FALSE(model->moonlight()->standingBinding(QStringLiteral("sdl:0")).has_value());

    vm.bindMoonlight(QStringLiteral("sdl:0"), kHostB);
    REQUIRE(model->moonlight()->standingBinding(QStringLiteral("sdl:0")).has_value());
    vm.bindSlot(QStringLiteral("sdl:0"), QStringLiteral("sat-1"));
    CHECK_FALSE(model->moonlight()->standingBinding(QStringLiteral("sdl:0")).has_value());
}
