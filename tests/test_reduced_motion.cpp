// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The two live probes talk to the session bus and to kdeglobals, so precedence
// is exercised through the injectable seam instead: TokensBridge feeds it the
// real probes, these feed it scripted ones.

#include "qml/chrome/TokensBridge.h"

#include <catch2/catch_test_macros.hpp>

#include <QString>
#include <QVariant>

#include <optional>

using dish::chrome::kdeAnimationsEnabledFor;
using dish::chrome::MotionPreference;
using dish::chrome::reducedMotionFrom;
using dish::chrome::reducedMotionFromLadder;

namespace {

// Counts its own calls so "asked" and "not asked" are observable, rather than
// inferred from an answer either source could have given.
class Probe {
  public:
    explicit Probe(std::optional<bool> animationsEnabled) : answer_(animationsEnabled) {}

    std::optional<bool> operator()() {
        ++calls_;
        return answer_;
    }

    int calls() const { return calls_; }

  private:
    std::optional<bool> answer_;
    int calls_ = 0;
};

// The whole KDE arm of the ladder, from the raw ini value to the preference.
bool reducedForFactor(const char* durationFactor) {
    Probe portal{std::nullopt};
    Probe kde{kdeAnimationsEnabledFor(QVariant(QString::fromUtf8(durationFactor)))};
    return reducedMotionFrom(portal, kde);
}

} // namespace

TEST_CASE("the portal's answer wins over KDE's", "[chrome][reduced-motion]") {
    Probe portalOff{false};
    Probe kdeOn{true};
    REQUIRE(reducedMotionFrom(portalOff, kdeOn));

    Probe portalOn{true};
    Probe kdeOff{false};
    REQUIRE_FALSE(reducedMotionFrom(portalOn, kdeOff));
}

TEST_CASE("KDE is not consulted once the portal has answered", "[chrome][reduced-motion]") {
    Probe portal{true};
    Probe kde{false};
    reducedMotionFrom(portal, kde);
    CHECK(portal.calls() == 1);
    CHECK(kde.calls() == 0);
}

TEST_CASE("KDE is consulted when the portal stays silent", "[chrome][reduced-motion]") {
    Probe portal{std::nullopt};
    Probe kde{false};
    REQUIRE(reducedMotionFrom(portal, kde));
    CHECK(portal.calls() == 1);
    CHECK(kde.calls() == 1);
}

TEST_CASE("neither source answering leaves motion allowed", "[chrome][reduced-motion]") {
    Probe portal{std::nullopt};
    Probe kde{std::nullopt};
    REQUIRE_FALSE(reducedMotionFrom(portal, kde));
    CHECK(kde.calls() == 1);
}

TEST_CASE("only a zero AnimationDurationFactor reduces motion", "[chrome][reduced-motion]") {
    CHECK(reducedForFactor("0"));
    CHECK_FALSE(reducedForFactor("0.5"));
    CHECK_FALSE(reducedForFactor("1"));
}

TEST_CASE("a non-numeric AnimationDurationFactor leaves motion allowed",
          "[chrome][reduced-motion]") {
    // QVariant::toDouble reports 0.0 on failure, which would otherwise read a
    // malformed value as a stated "animations off".
    CHECK_FALSE(kdeAnimationsEnabledFor(QVariant(QStringLiteral("nonsense"))).has_value());
    CHECK_FALSE(reducedForFactor("nonsense"));
    CHECK_FALSE(reducedForFactor(""));
}

TEST_CASE("an absent AnimationDurationFactor is not an answer", "[chrome][reduced-motion]") {
    CHECK_FALSE(kdeAnimationsEnabledFor(QVariant()).has_value());
}

TEST_CASE("the motion preference reports a change only when the value moves",
          "[chrome][reduced-motion]") {
    // refreshMotionPreference emits exactly when this reports true.
    MotionPreference motion{false};
    CHECK_FALSE(motion.update(false));
    CHECK_FALSE(motion.reduced());

    REQUIRE(motion.update(true));
    CHECK(motion.reduced());
    CHECK_FALSE(motion.update(true));
    CHECK(motion.reduced());

    REQUIRE(motion.update(false));
    CHECK_FALSE(motion.reduced());
}

TEST_CASE("4-step reduced-motion ladder follows appearance -> GNOME -> KDE portal -> KDE disk",
          "[chrome][reduced-motion]") {
    // Step 1: org.freedesktop.appearance reduced-motion short-circuits everything below.
    {
        Probe appearance{true};
        Probe gnome{true};
        Probe kdePortal{true};
        Probe kdeDisk{true};
        REQUIRE(reducedMotionFromLadder(appearance, gnome, kdePortal, kdeDisk));
        CHECK(appearance.calls() == 1);
        CHECK(gnome.calls() == 0);
        CHECK(kdePortal.calls() == 0);
        CHECK(kdeDisk.calls() == 0);
    }

    // Step 2: GNOME enable-animations=false wins when appearance is absent.
    {
        Probe appearance{std::nullopt};
        Probe gnome{false};
        Probe kdePortal{true};
        Probe kdeDisk{true};
        REQUIRE(reducedMotionFromLadder(appearance, gnome, kdePortal, kdeDisk));
        CHECK(appearance.calls() == 1);
        CHECK(gnome.calls() == 1);
        CHECK(kdePortal.calls() == 0);
        CHECK(kdeDisk.calls() == 0);
    }

    // Step 3: KDE portal AnimationDurationFactor wins when appearance & GNOME are absent.
    {
        Probe appearance{std::nullopt};
        Probe gnome{std::nullopt};
        Probe kdePortal{false};
        Probe kdeDisk{true};
        REQUIRE(reducedMotionFromLadder(appearance, gnome, kdePortal, kdeDisk));
        CHECK(kdePortal.calls() == 1);
        CHECK(kdeDisk.calls() == 0);
    }

    // Step 4: Disk kdeglobals fallback answers when all portal layers are absent.
    {
        Probe appearance{std::nullopt};
        Probe gnome{std::nullopt};
        Probe kdePortal{std::nullopt};
        Probe kdeDisk{false};
        REQUIRE(reducedMotionFromLadder(appearance, gnome, kdePortal, kdeDisk));
        CHECK(kdeDisk.calls() == 1);
    }
}
