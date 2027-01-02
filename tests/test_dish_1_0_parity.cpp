// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Dish 1.0 parity, architecture, token, protocol v5, no-suppression, and SPDX checks.

#include "app/FeatureSettings.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "UI/DishTokens.h"
#include "UI/Theme.h"
#include "core/model/Protocol.h"
#include "core/reducer/CapabilitySolver.h"
#include "core/reducer/TouchpadRouting.h"
#include "source/store/CrashReportingStore.h"
#include "source/store/UpdatePreferenceStore.h"
#include "update/UpdateChecker.h"

#include "ManagerRig.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string_view>

namespace {

QString readTextFile(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    return QString::fromUtf8(file.readAll());
}

bool containsNonCommentToken(const QString& text, const QString& needle) {
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString trimmed = raw.trimmed();
        if (trimmed.startsWith(QLatin1String("//")) || trimmed.startsWith(QLatin1String("/*")) ||
            trimmed.startsWith(QLatin1Char('*'))) {
            continue;
        }
        if (trimmed.contains(needle)) { return true; }
    }
    return false;
}

class CountingGateway final : public dish::update::ManifestGateway {
  public:
    void fetch(Callback /*done*/) override { fetches += 1; }
    void cancel() override {}
    int fetches = 0;
};

} // namespace

TEST_CASE("DishTokens parity matches Dish 1.0 specification", "[dish10][tokens]") {
    CHECK(DishTokens::Radius::control == 6);
    CHECK(DishTokens::Radius::card == 8);
    CHECK(DishTokens::Motion::normal == 250);
    CHECK(DishTokens::Motion::busy == 1200);
    CHECK(DishTokens::Motion::disabledOpacity == 0.38);
    // D-80 canonical 16 layout constants.
    CHECK(DishTokens::Layout::windowMedium == 600);
    CHECK(DishTokens::Layout::windowExpanded == 840);
    CHECK(DishTokens::Layout::windowLarge == 1200);
    CHECK(DishTokens::Layout::windowXlarge == 1600);
    CHECK(DishTokens::Layout::windowHeightCompact == 480);
    CHECK(DishTokens::Layout::windowHeightMedium == 900);
    CHECK(DishTokens::Layout::cardMinWidth == 328);
    CHECK(DishTokens::Layout::contentMaxReading == 680);
    CHECK(DishTokens::Layout::contentMaxGrid == 1440);
    CHECK(DishTokens::Layout::sheetMaxWidth == 560);
    CHECK(DishTokens::Layout::windowMinWidth == 640);
    CHECK(DishTokens::Layout::windowMinHeight == 560);
    CHECK(DishTokens::Layout::windowDefaultWidth == 1040);
    CHECK(DishTokens::Layout::windowDefaultHeight == 660);
    CHECK(DishTokens::Layout::desktopCardWidth == 340);
    CHECK(DishTokens::Layout::setupColumn == 600);

    // Hard 12 px minimum floor across every text role (D-75).
    CHECK(DishTokens::Text::display.size >= 12);
    CHECK(DishTokens::Text::title.size >= 12);
    CHECK(DishTokens::Text::heading.size >= 12);
    CHECK(DishTokens::Text::body.size >= 12);
    CHECK(DishTokens::Text::detail.size >= 12);
    CHECK(DishTokens::Text::caption.size >= 12);
    CHECK(DishTokens::Text::eyebrow.size >= 12);
    CHECK(DishTokens::Text::mono.size >= 12);
    CHECK(DishTokens::Text::monoDetail.size >= 12);
    CHECK(DishTokens::Text::numeric.size >= 12);

    // High-contrast stepping (D-47).
    CHECK(DishTokens::kDarkHighContrast.outlineSubtle == DishTokens::kDark.outlineStrong);
    CHECK(DishTokens::kDarkHighContrast.muted == DishTokens::kDark.onSurface);
    CHECK(DishTokens::kLightHighContrast.outlineSubtle == DishTokens::kLight.outlineStrong);
    CHECK(DishTokens::kLightHighContrast.muted == DishTokens::kLight.onSurface);
}

TEST_CASE("BoxMetrics and monotonic rail collapse match D-75, D-80, and D-89", "[dish10][layout]") {
    const auto b100 = dish::ui::computeBoxMetrics(1.0);
    CHECK(b100.width == 340);
    CHECK(b100.controllerHeight == 218);
    CHECK(b100.bindingHeight == 266);
    CHECK(b100.pcHeight == 174);
    CHECK(b100.pxDetail >= 12);

    const auto b085 = dish::ui::computeBoxMetrics(0.85);
    CHECK(b085.pxDetail >= 12);
    CHECK(b085.pxBody >= 12);

    const auto b225 = dish::ui::computeBoxMetrics(2.25);
    CHECK(b225.width > b100.width);
    CHECK(b225.controllerHeight > b100.controllerHeight);
    CHECK(b225.bindingHeight > b100.bindingHeight);
    CHECK(b225.pcHeight > b100.pcHeight);

    // D-80 Law 1: at 1.0x, 236 + 1 + 48 + 16 + max(2*340 + 12, 640) = 993 px.
    CHECK(dish::ui::shouldCollapseRail(640, 1.0));
    CHECK(dish::ui::shouldCollapseRail(992, 1.0));
    CHECK_FALSE(dish::ui::shouldCollapseRail(993, 1.0));
    CHECK_FALSE(dish::ui::shouldCollapseRail(1040, 1.0));

    // Scaled monotonic thresholds: 1.25x -> 1169, 1.5x -> 1337, 2.25x -> 1849.
    CHECK(dish::ui::shouldCollapseRail(1168, 1.25));
    CHECK_FALSE(dish::ui::shouldCollapseRail(1169, 1.25));
    CHECK(dish::ui::shouldCollapseRail(1336, 1.5));
    CHECK_FALSE(dish::ui::shouldCollapseRail(1337, 1.5));
    CHECK(dish::ui::shouldCollapseRail(1040, 2.25));
    CHECK(dish::ui::shouldCollapseRail(1848, 2.25));
    CHECK_FALSE(dish::ui::shouldCollapseRail(1849, 2.25));

    // Launch clamping: 1040 x 660 clamped to available - 24, floored at 640 x 560.
    const auto fullHd = dish::ui::clampedLaunchWindowSize(1920, 1080);
    CHECK(fullHd.width == 1040);
    CHECK(fullHd.height == 660);

    const auto compactLaptop = dish::ui::clampedLaunchWindowSize(1092, 566);
    CHECK(compactLaptop.width == 1040);
    CHECK(compactLaptop.height == 560);

    const auto mediumHeight = dish::ui::clampedLaunchWindowSize(1280, 640);
    CHECK(mediumHeight.width == 1040);
    CHECK(mediumHeight.height == 616);

    const auto unknownScreen = dish::ui::clampedLaunchWindowSize(0, 0);
    CHECK(unknownScreen.width == 1040);
    CHECK(unknownScreen.height == 660);
}

TEST_CASE("Linux high-contrast, accent focus lift, and KDE scale parsing", "[dish10][theme]") {
    CHECK(dish::ui::parsePortalHighContrast(QVariant(1u), QVariant()) == true);
    CHECK(dish::ui::parsePortalHighContrast(QVariant(0u), QVariant()) == false);
    CHECK(dish::ui::parsePortalHighContrast(QVariant(), QVariant(true)) == true);
    CHECK_FALSE(dish::ui::parsePortalHighContrast(QVariant(), QVariant()).has_value());

    const auto accent = dish::ui::accentFromUnitRgb(0.2, 0.4, 0.8);
    REQUIRE(accent.has_value());
    CHECK_FALSE(dish::ui::accentFromUnitRgb(-0.1, 0.5, 0.5).has_value());

    const auto& dark = dish::ui::darkPalette();
    const QRgb liftedDark = dish::ui::liftFocusRingColor(
        qRgb(0x10, 0x10, 0x20), dark.primary, dark.surface, dark.background, dark.onSurface);
    CHECK(dish::ui::wcagContrastRatio(liftedDark, dark.surface) >= 3.0);
    CHECK(dish::ui::wcagContrastRatio(liftedDark, dark.background) >= 3.0);

    const auto& light = dish::ui::lightPalette();
    const QRgb liftedLight = dish::ui::liftFocusRingColor(
        qRgb(0xF0, 0xF0, 0xF8), light.primary, light.surface, light.background, light.onSurface);
    CHECK(dish::ui::wcagContrastRatio(liftedLight, light.surface) >= 3.0);
    CHECK(dish::ui::wcagContrastRatio(liftedLight, light.background) >= 3.0);

    const auto kdeScale = dish::ui::parseKdeFontScale(QStringLiteral("Noto Sans,15,-1,5,400,0,0"));
    REQUIRE(kdeScale.has_value());
    CHECK(*kdeScale == 1.5);
}

TEST_CASE("Protocol v8 wire constants and session pointer framing", "[dish10][protocol]") {
    CHECK(dish::proto::kProtocolVersion == 8);
    CHECK(dish::proto::kMsgPointer == 0x0016);
    CHECK(dish::proto::kMsgPointerRefused == 0x0017);
    CHECK(dish::proto::kPointerRefusedCleared == 0);
    CHECK(dish::proto::kPointerRefusedBlocked == 1);
    CHECK(dish::proto::kPointerRefusedPayloadBytes == 1);
    CHECK(std::string_view(dish::proto::kHostDenyDisabledByHost) == "disabledByHost");
    CHECK(dish::proto::settledSpeaksSessionPointer(5));
    CHECK_FALSE(dish::proto::settledSpeaksSessionPointer(4));

    CHECK(dish::proto::computeOtherSlots(6, 0b0011u) == 4);
    CHECK(dish::proto::computeOtherSlots(2, 0b0111u) == 0);

    dish::reducer::TouchpadForward tp{};
    tp.finger0Active = true;
    tp.finger0X = 512;
    tp.finger0Y = 256;
    tp.eventTimeMs = 42u;
    const auto payload = dish::net::SatelliteClient::encodeSessionPointerPayload(tp);
    CHECK(payload.size() == 18u);

    const std::uint8_t blockedByte = dish::proto::kPointerRefusedBlocked;
    const auto blocked = dish::net::SatelliteClient::parsePointerRefusedMessage(&blockedByte, 1u);
    REQUIRE(blocked.has_value());
    CHECK(blocked->refused);

    const std::uint8_t clearedByte = dish::proto::kPointerRefusedCleared;
    const auto cleared = dish::net::SatelliteClient::parsePointerRefusedMessage(&clearedByte, 1u);
    REQUIRE(cleared.has_value());
    CHECK_FALSE(cleared->refused);
    CHECK_FALSE(
        dish::net::SatelliteClient::parsePointerRefusedMessage(&clearedByte, 0u).has_value());
}

TEST_CASE("Concurrent Path A + Path B pairing downgrades cleanly from v5 to v4 without false "
          "versionMismatch",
          "[dish10][protocol]") {
    dish::test::ManagerRig rig;
    REQUIRE(rig.listener.listening());

    std::atomic<int> v5Rejects{0};
    std::atomic<int> v4PairRequests{0};
    rig.listener.respond = [&](const dish::test::SeenRequest& r) {
        if (r.path == QStringLiteral("/api/pair")) {
            if (r.body.value(QStringLiteral("protocolVersion")).toInt() > 4) {
                v5Rejects.fetch_add(1);
                return dish::test::PairingAnswer{409,
                                                 QJsonObject{{QStringLiteral("supported"), 4},
                                                             {QStringLiteral("supportedMin"), 1}}};
            }
            v4PairRequests.fetch_add(1);
            if (!r.body.value(QStringLiteral("pin")).toString().isEmpty()) {
                return dish::test::PairingAnswer{
                    200, QJsonObject{{QStringLiteral("ok"), true},
                                     {QStringLiteral("sharedKey"), dish::test::kFixtureSharedKey}}};
            }
            return dish::test::PairingAnswer{
                200, QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("pending"), true}}};
        }
        if (r.path == QStringLiteral("/api/pair/status")) {
            return dish::test::PairingAnswer{
                200, QJsonObject{{QStringLiteral("status"), QStringLiteral("pending")}}};
        }
        if (r.path == QStringLiteral("/api/server/capabilities")) {
            return dish::test::PairingAnswer{200, QJsonObject{}};
        }
        return dish::test::PairingAnswer{
            200, QJsonObject{{QStringLiteral("connectionId"), QStringLiteral("c-v4")},
                             {QStringLiteral("token"), QStringLiteral("0a0b0c0d")},
                             {QStringLiteral("sessionSalt"), QStringLiteral("0102030405060708")},
                             {QStringLiteral("epoch"), 1},
                             {QStringLiteral("protocolVersion"), 4}}};
    };

    // Launch both Path B and Path A back-to-back while offeredProtocolVersion is still 5 so both
    // race into HTTP 409 from the v4 Satellite.
    rig.wifi->requestReversePairing(rig.server);
    rig.wifi->pairWithPin(rig.server, QStringLiteral("1234"));

    REQUIRE(dish::test::spinFor(
        [&] {
            auto* conn = rig.wifi->get(rig.server.id());
            return conn != nullptr && conn->state() == dish::net::SessionState::Live &&
                   v4PairRequests.load() >= 2;
        },
        8000));

    CHECK(v5Rejects.load() >= 2);
    CHECK(rig.pairingFailures.empty());
    CHECK(rig.wifi->reversePairingPhase() != dish::net::ReversePairingPhase::VersionMismatch);
    auto* conn = rig.wifi->get(rig.server.id());
    REQUIRE(conn != nullptr);
    CHECK(conn->offeredProtocolVersion() == 4);
    CHECK(conn->settledProtocolVersion() == 4);
    CHECK(rig.store->sharedKey(rig.server.id()) == dish::test::kFixtureSharedKey);

    rig.wifi->cancelReversePairing();
    rig.wifi->disconnect(rig.server.id());
}

TEST_CASE("Canonical 12-feature capability solver and global switches", "[dish10][capabilities]") {
    dish::reducer::CapabilityInputs in{};
    in.padMotion = true;
    in.padTouchpad = true;
    in.padRumble = true;
    in.padLightbar = true;
    in.padTriggerEffects = true;
    in.padPlayerLeds = true;
    in.padTriggerRumble = true;
    in.padExtendedButtons = true;
    in.padMicLed = true;
    in.padMic = true;
    in.padSpeaker = true;
    in.padHapticAudio = true;
    in.linkDirect = true;
    in.linkRoutesMouse = true;
    in.typeResolved = true;
    in.typeMotion = true;
    in.typeTouchpad = true;
    in.typeRumble = true;
    in.typeTriggerRumble = true;
    in.typeLightbar = true;
    in.typeTriggerEffects = true;
    in.typePlayerLeds = true;
    in.typeExtendedButtons = true;
    in.typeMicLed = true;
    in.typeMic = true;
    in.typeSpeaker = true;
    in.typeHapticAudio = true;
    in.hostResolved = true;
    in.hostMouseControl = true;
    in.hostRumble = true;
    in.hostMic = true;
    in.hostSpeaker = true;
    in.hostHapticAudio = true;
    in.userMotionOn = true;
    in.userRumbleOn = true;
    in.userTouchpadMode = 1;
    in.userMicOn = true;
    in.userSpeakerOn = true;

    const auto rows = dish::reducer::solveCanonicalCapabilities(in);
    REQUIRE(rows.size() == 12u);
    CHECK(rows[0].feature == dish::reducer::CapFeature::Motion);
    CHECK(rows[1].feature == dish::reducer::CapFeature::Touchpad);
    CHECK(rows[2].feature == dish::reducer::CapFeature::Rumble);
    CHECK(rows[3].feature == dish::reducer::CapFeature::TriggerRumble);
    CHECK(rows[4].feature == dish::reducer::CapFeature::TriggerEffects);
    CHECK(rows[5].feature == dish::reducer::CapFeature::Lightbar);
    CHECK(rows[6].feature == dish::reducer::CapFeature::PlayerLeds);
    CHECK(rows[7].feature == dish::reducer::CapFeature::ExtendedButtons);
    CHECK(rows[8].feature == dish::reducer::CapFeature::MicLed);
    CHECK(rows[9].feature == dish::reducer::CapFeature::Mic);
    CHECK(rows[10].feature == dish::reducer::CapFeature::Speaker);
    CHECK(rows[11].feature == dish::reducer::CapFeature::HapticAudio);

    CHECK(rows[0].verdict == dish::reducer::CapVerdict::Available);
    CHECK(rows[5].verdict == dish::reducer::CapVerdict::Available);
    in.globalMotionOn = false;
    in.userLightbarOn = false;
    const auto gated = dish::reducer::solveCanonicalCapabilities(in);
    CHECK(gated[0].verdict == dish::reducer::CapVerdict::Off);
    CHECK(gated[5].verdict == dish::reducer::CapVerdict::Off);
}

TEST_CASE("Crash reporting defaults opt-in and Flatpak suppresses UpdateChecker",
          "[dish10][policy]") {
    CHECK_FALSE(dish::source::CrashReportingStore::kDefaultEnabled);

    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    dish::source::UpdatePreferenceStore prefs(std::make_unique<QSettings>(
        dir.filePath(QStringLiteral("prefs.ini")), QSettings::IniFormat));
    auto gateway = std::make_unique<CountingGateway>();
    auto* rawGateway = gateway.get();

    dish::update::UpdateChecker checker(&prefs, std::move(gateway));
    checker.setFlatpakManaged(true);
    checker.start();
    checker.checkNow();
    prefs.setChecksEnabled(true);
    CHECK(checker.pendingCheckDelayMs() == -1);
    CHECK(rawGateway->fetches == 0);
}

TEST_CASE("Architecture invariants: zero Basic imports, retired tokens, suppressions, and SPDX",
          "[dish10][architecture]") {
    const QString root = QStringLiteral(DISH_REPO_ROOT);

    // No bundled Inter fonts anywhere in packaging/fonts or resources/icons.qrc.
    CHECK_FALSE(QFileInfo::exists(root + QStringLiteral("/packaging/fonts")));
    const QString qrc = readTextFile(root + QStringLiteral("/resources/icons.qrc"));
    CHECK_FALSE(qrc.contains(QStringLiteral("Inter-")));

    // Pseudolocale test fixture exists and is NOT in production CMake TS_FILES.
    CHECK(QFileInfo::exists(root + QStringLiteral("/tests/fixtures/i18n/dish_en_XA.ts")));
    const QString cmake = readTextFile(root + QStringLiteral("/CMakeLists.txt"));
    CHECK_FALSE(cmake.contains(QStringLiteral("dish_en_XA.ts")));

    // Scan every QML file under src/qml.
    QDirIterator qmlIt(root + QStringLiteral("/src/qml"), {QStringLiteral("*.qml")}, QDir::Files,
                       QDirIterator::Subdirectories);
    int qmlCount = 0;
    int faceCount = 0;
    while (qmlIt.hasNext()) {
        const QString path = qmlIt.next();
        const QString rel = QDir(root).relativeFilePath(path);
        const QString text = readTextFile(path);
        qmlCount += 1;

        INFO("QML file: " << rel.toStdString());
        CHECK(text.contains(QStringLiteral("SPDX-License-Identifier: LGPL-3.0-or-later")));
        CHECK_FALSE(text.contains(QStringLiteral("QtQuick.Controls.Basic")));
        CHECK_FALSE(text.contains(QStringLiteral("Tokens.textMeta")));
        CHECK_FALSE(text.contains(QStringLiteral("Tokens.textChip")));
        CHECK_FALSE(text.contains(QStringLiteral("qmllint disable")));

        if (rel.startsWith(QStringLiteral("src/qml/kit/")) &&
            !rel.endsWith(QStringLiteral("KitGallery.qml"))) {
            CHECK_FALSE(containsNonCommentToken(text, QStringLiteral("App.")));
        }
        if (rel.startsWith(QStringLiteral("src/qml/kit/face/"))) {
            faceCount += 1;
            CHECK_FALSE(text.contains(QStringLiteral("Dish.Chrome")));
        }
    }
    CHECK(qmlCount > 50);
    CHECK(faceCount == 3);

    // Ensure key Dish 1.0 files have zero lint suppressions and carry SPDX headers.
    const QStringList auditedCpp = {
        QStringLiteral("src/UI/Theme.h"),
        QStringLiteral("src/UI/Theme.cpp"),
        QStringLiteral("src/qml/chrome/ThemeBridge.h"),
        QStringLiteral("src/qml/chrome/ThemeBridge.cpp"),
        QStringLiteral("src/qml/chrome/TokensBridge.h"),
        QStringLiteral("src/qml/chrome/TokensBridge.cpp"),
        QStringLiteral("src/app/FeatureSettings.h"),
        QStringLiteral("src/app/FeatureSettings.cpp"),
        QStringLiteral("src/app/SlotRouter.cpp"),
        QStringLiteral("src/update/UpdateChecker.cpp"),
    };
    for (const QString& rel : auditedCpp) {
        const QString text = readTextFile(root + QLatin1Char('/') + rel);
        INFO("C++ file: " << rel.toStdString());
        CHECK(text.contains(QStringLiteral("SPDX-License-Identifier: LGPL-3.0-or-later")));
        CHECK_FALSE(text.contains(QStringLiteral("NOLINT")));
        CHECK_FALSE(text.contains(QStringLiteral("clang-format off")));
    }
}

TEST_CASE("D-82: unified ControllerPage, floating token chrome, and scroll smoothness invariants",
          "[dish10][d82]") {
    const QString root = QStringLiteral(DISH_REPO_ROOT);

    // Tokens parity with D-82.
    CHECK(DishTokens::Radius::floating == 24);
    CHECK(DishTokens::Layout::floatingBarMaxWidth == 520);
    CHECK(DishTokens::kDark.surfaceFloating == 0xFF131A3Au);
    CHECK(DishTokens::kLight.surfaceFloating == 0xFFFFFFFFu);

    // Floating chrome reads surfaceFloating, radiusFloating, and shadow tokens (no hardcoded rgba).
    const QString toastHost =
        readTextFile(root + QStringLiteral("/src/qml/kit/NotificationToastHost.qml"));
    CHECK(toastHost.contains(QStringLiteral("Theme.surfaceFloating")));
    CHECK(toastHost.contains(QStringLiteral("Theme.shadowFloatingColor")));
    CHECK(toastHost.contains(QStringLiteral("Tokens.radiusFloating")));
    CHECK(toastHost.contains(QStringLiteral("extraBottomMargin")));
    CHECK_FALSE(toastHost.contains(QStringLiteral("Qt.rgba(0, 0, 0, 0.45)")));

    const QString appShell = readTextFile(root + QStringLiteral("/src/qml/AppShell.qml")) +
                             readTextFile(root + QStringLiteral("/src/qml/AppShellRail.qml")) +
                             readTextFile(root + QStringLiteral("/src/qml/AppShellHeader.qml")) +
                             readTextFile(root + QStringLiteral("/src/qml/AppShellDialogs.qml"));
    CHECK(appShell.contains(QStringLiteral("extraBottomMargin")));
    CHECK(appShell.contains(QStringLiteral("App.diagnostics.setTelemetryActive")));

    const QString brandGlyph = readTextFile(root + QStringLiteral("/src/qml/kit/BrandGlyph.qml"));
    CHECK(brandGlyph.contains(QStringLiteral("image://brand/")));
    CHECK_FALSE(brandGlyph.contains(QStringLiteral("#8fcfe3")));
    CHECK_FALSE(brandGlyph.contains(QStringLiteral("MultiEffect")));

    const QString sessionPopover =
        readTextFile(root + QStringLiteral("/src/qml/SessionPopover.qml"));
    CHECK(sessionPopover.contains(QStringLiteral("MultiEffect")));
    CHECK(sessionPopover.contains(QStringLiteral("Theme.shadowOverlayColor")));

    const QString updatePopover = readTextFile(root + QStringLiteral("/src/qml/UpdatePopover.qml"));
    CHECK(updatePopover.contains(QStringLiteral("MultiEffect")));
    CHECK(updatePopover.contains(QStringLiteral("Theme.shadowOverlayColor")));

    // D-88 Final 4-Object Split: dedicated EditBindingPage (Draft + Apply) and
    // hardware-only immediate-apply ControllerPage, plus filtered Home inventories.
    CHECK_FALSE(QFileInfo::exists(root + QStringLiteral("/src/qml/pages/BindingEditorPage.qml")));
    CHECK_FALSE(
        QFileInfo::exists(root + QStringLiteral("/src/qml/pages/ConfigureBindingPage.qml")));
    CHECK(QFileInfo::exists(root + QStringLiteral("/src/qml/pages/EditBindingPage.qml")));
    CHECK(QFileInfo::exists(root + QStringLiteral("/src/qml/kit/BindingCard.qml")));
    CHECK(QFileInfo::exists(root + QStringLiteral("/src/qml/shared/BindingContextMenu.qml")));

    const QString editBindingPage =
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingDestinationSection.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingEmulateSection.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingFooter.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingDialogs.qml"));
    CHECK(editBindingPage.contains(QStringLiteral("What reaches your game")));
    CHECK(editBindingPage.contains(QStringLiteral("Nintendo")));
    CHECK(editBindingPage.contains(QStringLiteral("blocksLeave")));
    CHECK(editBindingPage.contains(QStringLiteral("requestLeave")));
    CHECK(editBindingPage.contains(QStringLiteral("Controller settings ›")));
    CHECK(editBindingPage.contains(QStringLiteral("onActionTriggered")));
    CHECK_FALSE(editBindingPage.contains(QStringLiteral("Kit.LabeledSwitch")));

    const QString ctrlPage =
        readTextFile(root + QStringLiteral("/src/qml/pages/ControllerPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/ControllerFeaturesSection.qml"));
    CHECK(ctrlPage.contains(QStringLiteral("Open binding ›")));
    CHECK(ctrlPage.contains(QStringLiteral("setLightbarEnabled")));
    CHECK(ctrlPage.contains(QStringLiteral("Hardware capabilities")));
    CHECK(ctrlPage.contains(QStringLiteral("EditBindingPage.qml")));
    CHECK_FALSE(ctrlPage.contains(QStringLiteral("BindingDraft")));
    CHECK_FALSE(ctrlPage.contains(QStringLiteral("ApplyOverlay")));
    CHECK_FALSE(ctrlPage.contains(QStringLiteral("blocksLeave")));

    const QString homePage =
        readTextFile(root + QStringLiteral("/src/qml/pages/HomePage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/HomeBindingsSection.qml"));
    CHECK(homePage.contains(QStringLiteral("Kit.BindingCard")));
    CHECK(homePage.contains(QStringLiteral("App.controllers.bindingModel")));
    CHECK(homePage.contains(QStringLiteral("BindingContextMenu")));
    CHECK_FALSE(homePage.contains(QStringLiteral("readyControllersPill")));
    CHECK(homePage.contains(QStringLiteral("EditBindingPage.qml")));
    CHECK(homePage.contains(QStringLiteral("ControllerGrid {")));
    CHECK(homePage.contains(QStringLiteral("SavedConnectionGrid {")));
    CHECK_FALSE(homePage.contains(QStringLiteral("BindingEditorPage")));

    const QString controllersPage =
        readTextFile(root + QStringLiteral("/src/qml/pages/ControllerGrid.qml"));
    CHECK(controllersPage.contains(QStringLiteral("Kit.ControllerCard")));
    CHECK(controllersPage.contains(QStringLiteral("EditBindingPage.qml")));
    CHECK(controllersPage.contains(QStringLiteral("cap-motion")));
    CHECK(controllersPage.contains(QStringLiteral("Open binding")));
    CHECK_FALSE(controllersPage.contains(QStringLiteral("BindingEditorPage")));
    CHECK_FALSE(controllersPage.contains(QStringLiteral("openSetupWizard(ctrlCell.slotId)")));

    const QString ctrlMenu =
        readTextFile(root + QStringLiteral("/src/qml/shared/ControllerContextMenu.qml"));
    CHECK(ctrlMenu.contains(QStringLiteral("Open binding")));
    CHECK_FALSE(ctrlMenu.contains(QStringLiteral("Configure binding…")));
    CHECK_FALSE(ctrlMenu.contains(QStringLiteral("Bind…")));

    const QString setupVm =
        readTextFile(root + QStringLiteral("/src/qml/BindingSetupViewModel.cpp"));
    CHECK_FALSE(setupVm.contains(QStringLiteral("ms-settings:bluetooth")));

    // DiagnosticsPage updates live record facts in-place without page.revision teardown.
    const QString diagPage =
        readTextFile(root + QStringLiteral("/src/qml/pages/DiagnosticsPage.qml"));
    CHECK(diagPage.contains(QStringLiteral("wantsTelemetry: true")));
    CHECK_FALSE(diagPage.contains(QStringLiteral("page.revision")));
    CHECK_FALSE(diagPage.contains(QStringLiteral("page.hosts")));

    // Page scroller provides smooth wheel & trackpad velocity handling + nested scroll guard.
    const QString pageKit = readTextFile(root + QStringLiteral("/src/qml/kit/Page.qml"));
    CHECK(pageKit.contains(QStringLiteral("WheelHandler")));
    CHECK(pageKit.contains(QStringLiteral("Flickable.StopAtBounds")));
    CHECK(pageKit.contains(QStringLiteral("nestedScrollableTakesWheel")));
}

TEST_CASE("D-83: continuous discovery, loaders, and three-way connection CTA invariants",
          "[dish10][d83]") {
    const QString root = QStringLiteral(DISH_REPO_ROOT);

    // Dead MoonlightHostsPage is removed cleanly from disk and CMakeLists.txt.
    CHECK_FALSE(QFileInfo::exists(root + QStringLiteral("/src/qml/pages/MoonlightHostsPage.qml")));
    const QString cmake = readTextFile(root + QStringLiteral("/CMakeLists.txt"));
    CHECK_FALSE(cmake.contains(QStringLiteral("MoonlightHostsPage.qml")));
    CHECK(cmake.contains(QStringLiteral("CustomConnectionDialog.qml")));
    CHECK(cmake.contains(QStringLiteral("MoonlightPairingDialog.qml")));
    CHECK(cmake.contains(QStringLiteral("ForegroundDiscovery.h")));
    CHECK(cmake.contains(QStringLiteral("HostAddressParser.h")));

    // PcCard empty CTA uses "Add a connection" in the fixed 340 px box.
    const QString pcCard = readTextFile(root + QStringLiteral("/src/qml/kit/PcCard.qml"));
    CHECK(pcCard.contains(QStringLiteral("Add a connection")));
    CHECK_FALSE(pcCard.contains(QStringLiteral("Add a PC")));

    // AppShell owns the single PairingDialog and MoonlightPairingDialog (D-96 pairing continuity);
    // Home keeps its creation action and routes pairing through shellApi.
    const QString appShell = readTextFile(root + QStringLiteral("/src/qml/AppShell.qml")) +
                             readTextFile(root + QStringLiteral("/src/qml/AppShellDialogs.qml"));
    CHECK(appShell.contains(QStringLiteral("PairingDialog")));
    CHECK(appShell.contains(QStringLiteral("MoonlightPairingDialog")));
    const QString homePage =
        readTextFile(root + QStringLiteral("/src/qml/pages/HomePage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/HomeBindingsSection.qml"));
    CHECK(homePage.contains(QStringLiteral("Kit.BindingCard")));
    CHECK(homePage.contains(QStringLiteral("+ Add a binding")));
    CHECK_FALSE(homePage.contains(QStringLiteral("MoonlightPairingDialog")));
    CHECK_FALSE(homePage.contains(QStringLiteral("PairingDialog")));
    CHECK(cmake.contains(QStringLiteral("EditBindingPage.qml")));
    CHECK(cmake.contains(QStringLiteral("BindingContextMenu.qml")));
    const QString kitFiles = readTextFile(root + QStringLiteral("/src/qml/kit/KitFiles.cmake"));
    CHECK(kitFiles.contains(QStringLiteral("src/qml/kit/BindingCard.qml")));

    // ConnectionsPage uses unified Custom connection + Scan again + steady empty/found loaders,
    // splits paired Moonlight PCs from found unpaired hosts, and hides duplicate top controls.
    const QString connPage =
        readTextFile(root + QStringLiteral("/src/qml/pages/ConnectionsPage.qml"));
    CHECK(connPage.contains(QStringLiteral("wantsDiscovery: true")));
    CHECK(connPage.contains(QStringLiteral("Custom connection")));
    CHECK(connPage.contains(QStringLiteral("Scan again")));
    CHECK(connPage.contains(QStringLiteral("Looking for PCs on your network…")));
    CHECK(connPage.contains(QStringLiteral("Searching…")));
    CHECK(connPage.contains(QStringLiteral("Found on network")));
    CHECK(connPage.contains(QStringLiteral("Get Satellite")));
    CHECK(connPage.contains(QStringLiteral("App.connections.discoveryActive || page.scanningAny")));
    CHECK(connPage.contains(QStringLiteral("App.connections.rescanAll()")));
    CHECK(connPage.contains(QStringLiteral("SavedConnectionGrid")));
    CHECK(connPage.contains(QStringLiteral("foundMoonlightModel")));
    CHECK(connPage.contains(QStringLiteral("foundSatelliteModel")));
    CHECK(connPage.contains(QStringLiteral("savedCount")));
    CHECK(connPage.count(QStringLiteral("visible: !page.emptyEverywhere")) == 1);
    CHECK_FALSE(connPage.contains(QStringLiteral("Found on your network")));
    CHECK_FALSE(connPage.contains(QStringLiteral("Get Satellite ↗")));
    CHECK_FALSE(connPage.contains(QStringLiteral("Add a PC by address")));
    CHECK_FALSE(connPage.contains(QStringLiteral("Pair…")));

    // CustomConnectionDialog stays open while probing, exposes optional custom UDP port
    // (default 9876, validated 1..65535) and optional Name for Satellite too, and clarifies
    // 9443 HTTPS vs 9876 UDP.
    const QString customDialog =
        readTextFile(root + QStringLiteral("/src/qml/pages/CustomConnectionDialog.qml"));
    CHECK(customDialog.contains(QStringLiteral("App.connections.customConnectionBusy")));
    CHECK(customDialog.contains(QStringLiteral("App.connections.customConnectionError")));
    CHECK(customDialog.contains(QStringLiteral("onCustomConnectionSucceeded")));
    CHECK(customDialog.contains(QStringLiteral("Connecting…")));
    CHECK(customDialog.contains(QStringLiteral("cancelCustomConnection()")));
    CHECK(customDialog.contains(QStringLiteral("udpPortField")));
    CHECK(customDialog.contains(QStringLiteral("udpPortActive")));
    CHECK(customDialog.contains(QStringLiteral("udpPortField.clear()")));
    CHECK(customDialog.contains(QStringLiteral("dialog.selectedTransport = \"auto\"")));
    CHECK(customDialog.contains(QStringLiteral("App.connections.probeAndConnectAddress")));
    CHECK(customDialog.contains(QStringLiteral("9876")));
    CHECK(customDialog.contains(QStringLiteral("qsTr(\"Advanced\")")));
    CHECK_FALSE(customDialog.contains(
        QStringLiteral("visible: dialog.selectedTransport === \"moonlight\"")));

    // EditBindingPage offers Manage connections + separate Custom connection when empty.
    const QString editBindingQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingDestinationSection.qml"));
    CHECK(editBindingQml.contains(QStringLiteral("Manage connections")));
    CHECK(editBindingQml.contains(QStringLiteral("Custom connection")));
    CHECK_FALSE(editBindingQml.contains(QStringLiteral("+ Add a PC")));

    // PcDetailPage drops ellipsis from Pair CTA, routes pairing through AppShell's single
    // shell-owned dialogs, adds "+ Bind a controller", "Edit address", live telemetry, and opens
    // EditBindingPage.
    const QString detailPage =
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailConnectionSection.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailTelemetryAndAppsSection.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailDialogs.qml"));
    CHECK_FALSE(detailPage.contains(QStringLiteral("Pair…")));
    CHECK(detailPage.contains(QStringLiteral("openMoonlightPairing")));
    CHECK(detailPage.contains(QStringLiteral("openSatellitePairing")));
    CHECK_FALSE(detailPage.contains(QStringLiteral("MoonlightPairingDialog")));
    CHECK_FALSE(detailPage.contains(QStringLiteral("PairingDialog")));
    CHECK(detailPage.contains(QStringLiteral("+ Bind a controller")));
    CHECK(detailPage.contains(QStringLiteral("Edit address")));
    CHECK(detailPage.contains(QStringLiteral("Live telemetry")));
    CHECK(detailPage.contains(QStringLiteral("EditBindingPage.qml")));

    // Wizard Stage 2 marks wantsDiscovery, offers Custom connection, steady loader, and Rescan.
    const QString setupPage =
        readTextFile(root + QStringLiteral("/src/qml/wizard/SetupWizardPage.qml"));
    CHECK(setupPage.contains(QStringLiteral("wantsDiscovery: wizard.step === 1")));
    const QString destPage =
        readTextFile(root + QStringLiteral("/src/qml/wizard/WizardDestinationPage.qml"));
    CHECK(destPage.contains(QStringLiteral("Custom connection")));
    CHECK(destPage.contains(QStringLiteral("App.connections.rescanAll()")));
    CHECK(destPage.contains(
        QStringLiteral("App.connections.discoveryActive || App.connections.scanning || "
                       "App.connections.moonlightScanning")));
    CHECK(destPage.contains(QStringLiteral("Found on network")));
    CHECK(destPage.contains(QStringLiteral("Looking for PCs on your network…")));
    CHECK(destPage.contains(QStringLiteral("Get Satellite")));
    CHECK_FALSE(destPage.contains(QStringLiteral("Scanning your Wi-Fi")));
    CHECK_FALSE(destPage.contains(QStringLiteral("Get Satellite ↗")));
    CHECK_FALSE(destPage.contains(QStringLiteral("Pair…")));

    // Continuous discovery gate in AppModel + Main/AppShell + grace/diff + hostname resolution.
    const QString mainQml = readTextFile(root + QStringLiteral("/src/qml/Main.qml"));
    CHECK(mainQml.contains(QStringLiteral("Window.Minimized")));
    CHECK(mainQml.contains(QStringLiteral("App.setWindowVisible(root.foregroundVisible)")));
    const QString shellQml = readTextFile(root + QStringLiteral("/src/qml/AppShell.qml"));
    CHECK(shellQml.contains(QStringLiteral("setDiscoverySurfaceActive")));
    const QString appVmCpp = readTextFile(root + QStringLiteral("/src/qml/AppViewModel.cpp"));
    const QString connVmCpp =
        readTextFile(root + QStringLiteral("/src/qml/ConnectionsViewModel.cpp"));
    const QString connMapsCpp = readTextFile(root + QStringLiteral("/src/qml/ConnectionMaps.cpp"));
    const QString wiringCpp =
        readTextFile(root + QStringLiteral("/src/qml/AppViewModelWiring.cpp"));
    CHECK_FALSE(appVmCpp.contains(QStringLiteral("Open Connections to add one")));
    CHECK(appVmCpp.contains(QStringLiteral("Looking for PCs on your network…")));
    CHECK(appVmCpp.contains(QStringLiteral("No PCs yet")));
    CHECK(connMapsCpp.contains(
        QStringLiteral("out.udpPort = udpPort > 0 ? udpPort : models::kDefaultUdpPort;")));
    CHECK(wiringCpp.contains(QStringLiteral("QStringLiteral(\"udpPort\")")));
    CHECK(connVmCpp.contains(QStringLiteral("resolveKnownServer(serverId)")));
    CHECK_FALSE(connVmCpp.contains(QStringLiteral("host, httpPort, models::kDefaultUdpPort,")));
    CHECK(shellQml.contains(QStringLiteral("Number(route.udpPort || 0)")));
    const QString appModelCpp = readTextFile(root + QStringLiteral("/src/app/AppModel.cpp"));
    CHECK(appModelCpp.contains(QStringLiteral("kForegroundDiscoveryIntervalMs")));
    CHECK(appModelCpp.contains(QStringLiteral("stopDiscovery()")));
    const QString fgHeader =
        readTextFile(root + QStringLiteral("/src/core/reducer/ForegroundDiscovery.h"));
    CHECK(fgHeader.contains(QStringLiteral("advanceDiscoveryGrace")));
    CHECK(fgHeader.contains(
        QStringLiteral("in.discoveryActive || in.satelliteScanning || in.moonlightScanning")));
    const QString wifiCpp =
        readTextFile(root + QStringLiteral("/src/Network/WifiConnectionManager.cpp")) +
        readTextFile(root + QStringLiteral("/src/Network/WifiPairing.cpp"));
    CHECK(wifiCpp.contains(QStringLiteral("discoveredHostListsEqual")));
    CHECK(wifiCpp.contains(QStringLiteral("advanceDiscoveryGrace")));
    CHECK(wifiCpp.contains(QStringLiteral("selectResolvedSatelliteIpv4")));
    CHECK(wifiCpp.contains(QStringLiteral("source::net::lookUpHost")));
    const QString hostLookupCpp =
        readTextFile(root + QStringLiteral("/src/source/net/HostLookup.cpp"));
    CHECK(hostLookupCpp.contains(QStringLiteral("QHostInfo::lookupHost")));
    CHECK(wifiCpp.contains(
        QStringLiteral("if (!discovered_.isEmpty() && (hostsChanged || movedServer))")));
    const QString moonCpp =
        readTextFile(root + QStringLiteral("/src/source/moonlight/MoonlightManager.cpp"));
    CHECK(moonCpp.contains(QStringLiteral("discoveredHostListsEqual")));
    CHECK(moonCpp.contains(QStringLiteral("advanceDiscoveryGrace")));
    CHECK(moonCpp.contains(QStringLiteral("probeAndAddManualHost")));
}

TEST_CASE("D-84: Bluetooth, honest Flatpak, Cancel, Home and Connections IA invariants",
          "[dish10][d84]") {
    const QString root = QStringLiteral(DISH_REPO_ROOT);

    // 1. Bluetooth refresh on activation + BlueZ PropertiesChanged + non-blocking probe.
    const QString mainQml = readTextFile(root + QStringLiteral("/src/qml/Main.qml"));
    CHECK(mainQml.contains(QStringLiteral("App.setup.refreshBluetoothState();")));
    CHECK(mainQml.contains(QStringLiteral("App.setup.refreshUdevRuleState();")));

    const QString probeCpp =
        readTextFile(root + QStringLiteral("/src/source/system/BluetoothRadioProbe.cpp"));
    CHECK(probeCpp.contains(QStringLiteral("QDBusMessage::createMethodCall")));
    CHECK(probeCpp.contains(QStringLiteral("QDBusPendingCallWatcher")));
    CHECK(probeCpp.contains(QStringLiteral("GetManagedObjects")));
    CHECK_FALSE(probeCpp.contains(QStringLiteral("QDBusInterface")));
    CHECK_FALSE(probeCpp.contains(QStringLiteral("QDBus::Block")));

    const QString setupVmH =
        readTextFile(root + QStringLiteral("/src/qml/BindingSetupViewModel.h"));
    CHECK(
        setupVmH.contains(QStringLiteral("bool udevRuleInstalled READ hasUdevRuleInstalled NOTIFY "
                                         "udevRuleInstalledChanged)")));
    CHECK_FALSE(setupVmH.contains(
        QStringLiteral("bool udevRuleInstalled READ hasUdevRuleInstalled CONSTANT)")));
    CHECK(setupVmH.contains(QStringLiteral("refreshUdevRuleState")));
    CHECK(setupVmH.contains(QStringLiteral("setUdevRuleProbeForTest")));

    const QString btSrcH =
        readTextFile(root + QStringLiteral("/src/source/system/BluetoothRadioSource.h"));
    const QString btSrcCpp =
        readTextFile(root + QStringLiteral("/src/source/system/BluetoothRadioSource.cpp"));
    const QString applyCoordCpp =
        readTextFile(root + QStringLiteral("/src/composer/ApplyBindingCoordinator.cpp"));
    const QString setupVmCpp =
        readTextFile(root + QStringLiteral("/src/qml/BindingSetupViewModel.cpp"));
    const QString connVmCpp2 =
        readTextFile(root + QStringLiteral("/src/qml/ConnectionsViewModel.cpp"));
    const QString wiringCpp2 =
        readTextFile(root + QStringLiteral("/src/qml/AppViewModelWiring.cpp"));
    CHECK(btSrcH.contains(QStringLiteral("onBluezRadioEvent")));
    CHECK(btSrcCpp.contains(QStringLiteral("org.bluez.Adapter1")));
    CHECK(btSrcCpp.contains(QStringLiteral("InterfacesAdded")));
    CHECK(btSrcCpp.contains(QStringLiteral("probeBluetoothRadioAsync")));
    CHECK(setupVmCpp.contains(QStringLiteral("shouldProbeHostUdevPaths")));
    CHECK(setupVmCpp.contains(QStringLiteral("openBluetoothSettings")));
    CHECK(applyCoordCpp.contains(QStringLiteral("planApplyCancel")));
    CHECK(wiringCpp2.contains(QStringLiteral("restoreApplyRollbackSnapshot")));
    CHECK(connVmCpp2.contains(QStringLiteral("disconnectHost")));

    const QString applyH =
        readTextFile(root + QStringLiteral("/src/core/reducer/ApplyBindingMachine.h"));
    CHECK(applyH.contains(QStringLiteral("applyCancelRevertsToStandard")));
    CHECK(applyH.contains(QStringLiteral("planApplyCancel")));

    // 2. Honest Flatpak UX in SettingsPage & WizardInputPage.
    const QString settingsQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/SettingsPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/SettingsDeviceAndStreamingColumn.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/SettingsSystemColumn.qml"));
    CHECK(settingsQml.contains(QStringLiteral("Host system")));
    CHECK(settingsQml.contains(QStringLiteral("Copy command")));
    CHECK(settingsQml.contains(QStringLiteral("Check again")));
    CHECK(settingsQml.contains(QStringLiteral("App.copyToClipboard(col.udevInstallCommand)")));
    CHECK(settingsQml.contains(QStringLiteral("App.setup.refreshUdevRuleState()")));

    const QString wizardInputQml =
        readTextFile(root + QStringLiteral("/src/qml/wizard/WizardInputPage.qml"));
    CHECK(wizardInputQml.contains(QStringLiteral("visible: !App.settings.runningInFlatpak")));
    CHECK(wizardInputQml.contains(QStringLiteral("visible: App.settings.runningInFlatpak")));
    CHECK(wizardInputQml.contains(QStringLiteral("Check again")));
    CHECK(wizardInputQml.contains(QStringLiteral("App.setup.refreshBluetoothState()")));

    // 3. Enabled Cancel on .connecting/.linking across Home, Connections, PcDetail,
    //    SessionPopover; ControllerPage clears applyErrorMessage on user cancel.
    const QString wifiCpp =
        readTextFile(root + QStringLiteral("/src/Network/WifiConnectionManager.cpp")) +
        readTextFile(root + QStringLiteral("/src/Network/WifiPairing.cpp"));
    CHECK(wifiCpp.contains(QStringLiteral("conn->state() != SessionState::Linking")));

    const QString moonCpp =
        readTextFile(root + QStringLiteral("/src/source/moonlight/MoonlightManager.cpp"));
    CHECK(moonCpp.contains(QStringLiteral("void MoonlightManager::disconnectHost")));

    const QString detailQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailConnectionSection.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailDialogs.qml"));
    CHECK(
        detailQml.contains(QStringLiteral("visible: connSec.detail.linkState === \"connecting\"")));
    CHECK(detailQml.contains(QStringLiteral("\"Cancel\"")));
    CHECK_FALSE(
        detailQml.contains(QStringLiteral("enabled: page.detail.linkState !== \"connecting\"")));

    const QString popoverQml = readTextFile(root + QStringLiteral("/src/qml/SessionPopover.qml"));
    CHECK(popoverQml.contains(QStringLiteral("row.linkState === \"connecting\"")));
    CHECK(popoverQml.contains(QStringLiteral("qsTr(\"Cancel\")")));

    const QString editBindingCancelQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingDialogs.qml"));
    CHECK(editBindingCancelQml.contains(QStringLiteral("if (reasonToken === \"cancelled\")")));
    // N-14: untouched EditBindingPage (including seedHostId) must not prompt on Back;
    // catalog refreshes must not overwrite user's unsaved Emulate as pick.
    CHECK(editBindingCancelQml.contains(
        QStringLiteral("page.userEditedDraft && page.dirty && !App.apply.applyInFlight")));
    CHECK(editBindingCancelQml.contains(
        QStringLiteral("if (page.userEditedDraft && bindingDraft.type >= 0)")));

    // BindingDraft link-switch quick-fixes require typeOk + hostOk and never offer Direct on
    // Moonlight.
    const QString draftQml =
        readTextFile(root + QStringLiteral("/src/qml/shared/BindingDraft.qml"));
    CHECK(draftQml.contains(QStringLiteral("if (row.typeOk !== true || row.hostOk !== true)")));
    CHECK(draftQml.contains(QStringLiteral("if (draft.padClaimable && !draft.hostIsMoonlight)")));

    // PcDetailPage offers Copy address, rejects explicit "0" UDP port, and prefers unbound pads.
    CHECK(detailQml.contains(QStringLiteral("\"Copy address\"")));
    CHECK(detailQml.contains(QStringLiteral("\"Address copied.\"")));
    CHECK(detailQml.contains(QStringLiteral("if (udpVal <= 0 || udpVal > 65535)")));
    CHECK(detailQml.contains(QStringLiteral("App.controllers.defaultUnboundPadSlotId")));

    // HomePage BindingContextMenu shares exact fixKind/recoveryKind dispatch with BindingCard.
    const QString homeCtxQml = readTextFile(root + QStringLiteral("/src/qml/pages/HomePage.qml"));
    CHECK(homeCtxQml.contains(QStringLiteral("function runBindingFixAction(data)")));
    CHECK(homeCtxQml.contains(QStringLiteral("function runBindingPrimaryAction(data)")));
    CHECK_FALSE(homeCtxQml.contains(QStringLiteral("runBindingFixById")));

    // BindingStrip uses updated "Edit binding" accessible label.
    const QString stripQml = readTextFile(root + QStringLiteral("/src/qml/kit/BindingStrip.qml"));
    CHECK(stripQml.contains(QStringLiteral("Accessible.name: qsTr(\"Edit binding\")")));
    CHECK_FALSE(stripQml.contains(QStringLiteral("qsTr(\"Configure binding\")")));

    // ControllersPage hardwareStatus stays hardware-only (Checking... lives only in bindingRowFor).
    const QString ctrlsPageQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/ControllerGrid.qml"));
    const qsizetype hwPos = ctrlsPageQml.indexOf(QStringLiteral("function hardwareStatus(row)"));
    REQUIRE(hwPos >= 0);
    CHECK_FALSE(ctrlsPageQml.mid(hwPos).contains(
        QStringLiteral("qsTranslate(\"ControllersPage\", \"Checking…\")")));

    // AppViewModel routes Moonlight address edits through AppModel::updateMoonlightHostAddress.
    const QString appVmCpp3 = readTextFile(root + QStringLiteral("/src/qml/AppViewModel.cpp"));
    CHECK(appVmCpp3.contains(QStringLiteral("model_->updateMoonlightHostAddress(")));
    const QString appModelCpp =
        readTextFile(root + QStringLiteral("/src/app/AppModel.cpp")) +
        readTextFile(root + QStringLiteral("/src/app/AppModelMoonlightAndCatalog.cpp"));
    CHECK(appModelCpp.contains(QStringLiteral("QString AppModel::updateMoonlightHostAddress(")));

    // 4. D-84.2 Action button vs CapabilityChip separation + D-88 BindingCard / ControllerCard IA.
    const QString tokensH = readTextFile(root + QStringLiteral("/src/UI/DishTokens.h"));
    CHECK(tokensH.contains(QStringLiteral("inline constexpr int chip = 6;")));
    CHECK(tokensH.contains(QStringLiteral("inline constexpr int controlLinux = 6;")));

    const QString dishBtn = readTextFile(root + QStringLiteral("/src/qml/kit/DishButton.qml"));
    CHECK(dishBtn.contains(QStringLiteral("surfaceDimColor: Theme.surfaceDim")));
    CHECK(dishBtn.contains(QStringLiteral("outlineStrongColor: Theme.outlineStrong")));

    const QString btnFace = readTextFile(root + QStringLiteral("/src/qml/kit/face/ButtonFace.qml"));
    CHECK(btnFace.contains(QStringLiteral("border.width: 1")));

    const QString chipQml = readTextFile(root + QStringLiteral("/src/qml/kit/CapabilityChip.qml"));
    CHECK(chipQml.contains(QStringLiteral("chip.tone === CapabilityChip.Absent ? 1 : 0")));

    const QString bindCardQml = readTextFile(root + QStringLiteral("/src/qml/kit/BindingCard.qml"));
    CHECK(bindCardQml.contains(QStringLiteral("No active bindings")));
    CHECK(bindCardQml.contains(QStringLiteral("Add a binding")));
    CHECK(bindCardQml.contains(QStringLiteral("Edit binding")));
    CHECK(bindCardQml.contains(QStringLiteral("Tokens.bindingCardHeight")));

    const QString ctrlCardQml =
        readTextFile(root + QStringLiteral("/src/qml/kit/ControllerCard.qml"));
    CHECK(ctrlCardQml.contains(QStringLiteral("No controllers yet")));
    CHECK(ctrlCardQml.contains(QStringLiteral("Wired or Bluetooth.")));
    CHECK(ctrlCardQml.contains(QStringLiteral("Add a controller")));
    CHECK(ctrlCardQml.contains(QStringLiteral("Supports")));
    CHECK(ctrlCardQml.contains(QStringLiteral("Binding")));
    CHECK_FALSE(ctrlCardQml.contains(QStringLiteral("No controllers connected")));
    CHECK_FALSE(ctrlCardQml.contains(QStringLiteral("Set up a controller")));
    CHECK_FALSE(ctrlCardQml.contains(QStringLiteral("Sends to")));

    // SettingsPage removes misplaced Dead zones & motion shortcut from §5 (lives on
    // ControllerPage).
    CHECK_FALSE(settingsQml.contains(QStringLiteral("Dead zones & motion")));

    // AppShell handles dish://binding/<id>, hides session controls when idle, and keeps Add a
    // controller CTA.
    const QString shellQml = readTextFile(root + QStringLiteral("/src/qml/AppShell.qml")) +
                             readTextFile(root + QStringLiteral("/src/qml/AppShellRail.qml"));
    CHECK(shellQml.contains(QStringLiteral("target === \"binding\"")));
    CHECK_FALSE(shellQml.contains(QStringLiteral("readyPcPill")));
    CHECK(shellQml.contains(QStringLiteral("Add a controller")));

    // 5. D-84.4 Connections screen card boundaries: one top action bar, unboxed empty state,
    //    "Paired" section, and 340 px PcCard grid for Found on network.
    const QString connQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/ConnectionsPage.qml"));
    CHECK(connQml.count(QStringLiteral("visible: !page.emptyEverywhere")) == 1);
    CHECK(connQml.count(QStringLiteral("qsTr(\"Scan again\")")) == 1);
    CHECK(connQml.contains(QStringLiteral("enabled: !page.scanningAny")));
    CHECK(connQml.contains(QStringLiteral("Layout.maximumWidth: Tokens.contentMaxReading")));
    CHECK(connQml.count(QStringLiteral("qsTr(\"Custom connection\")")) == 1);
    CHECK(connQml.contains(QStringLiteral("label: qsTr(\"Paired\")")));
    CHECK(connQml.contains(QStringLiteral("%n paired")));
    CHECK(connQml.contains(QStringLiteral("qsTr(\"%n found\", \"\", page.foundCount)")));
    CHECK(connQml.contains(QStringLiteral("qsTr(\"Not available\")")));
    CHECK_FALSE(connQml.contains(QStringLiteral("nothing paired yet")));
    CHECK_FALSE(connQml.contains(QStringLiteral("Pair to see capabilities")));
    CHECK_FALSE(connQml.contains(QStringLiteral("Saved PCs")));
    CHECK_FALSE(connQml.contains(QStringLiteral("%n saved")));
    CHECK_FALSE(connQml.contains(QStringLiteral("LinkVocabulary")));
    CHECK(connQml.contains(QStringLiteral("id: foundFlow")));
    CHECK(connQml.contains(QStringLiteral("No new PCs found.")));
    const auto grid = readTextFile(root + QStringLiteral("/src/qml/pages/SavedConnectionGrid.qml"));
    CHECK(grid.contains(QStringLiteral("action: qsTranslate(\"ConnectionsPage\", \"Cancel\")")));
}

TEST_CASE("Satellite occupancy flows unchanged to the PC card, detail, session and editor",
          "[dish10][occupancy]") {
    const QString root = QStringLiteral(DISH_REPO_ROOT);
    const auto card = readTextFile(root + QStringLiteral("/src/qml/pages/SavedConnectionGrid.qml"));
    CHECK(card.contains(QStringLiteral("yourSlots: cell.model.yourSlots")));
    CHECK(card.contains(QStringLiteral("row.chip === \"driverUnavailable\"")));
    CHECK(card.contains(QStringLiteral("cell.moonSession")));
    const auto editor =
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingDestinationSection.qml"));
    CHECK(editor.contains(QStringLiteral("const used = satOpt.yourSlots + satOpt.otherSlots;")));
    const auto connMaps = readTextFile(root + QStringLiteral("/src/qml/ConnectionMaps.cpp"));
    CHECK(
        connMaps.contains(QStringLiteral("[QStringLiteral(\"yourSlots\")] = summary->yourSlots;")));
    CHECK(connMaps.contains(QStringLiteral("[QStringLiteral(\"yourSlots\")] = r.yourSlots;")));
    CHECK(connMaps.count(QStringLiteral("[QStringLiteral(\"yourSlots\")] = ")) >= 4);
}

TEST_CASE("The kit gallery shows binding, controller and PC cards with their empty states",
          "[dish10][gallery][occupancy]") {
    const QString root = QStringLiteral(DISH_REPO_ROOT);
    const QString gallery = readTextFile(root + QStringLiteral("/src/qml/kit/KitGallery.qml"));
    for (const auto* card : {"BindingCard", "ControllerCard", "PcCard"}) {
        INFO(card);
        const auto declaration = QString::fromLatin1(card) + QStringLiteral(" {");
        CHECK(gallery.count(declaration) >= 2);
        CHECK(gallery.contains(declaration + QStringLiteral(" empty: true }")));
    }
}

TEST_CASE("Performance and architecture guardrails stay intact", "[dish10][perf]") {
    const QString root = QStringLiteral(DISH_REPO_ROOT);

    // Zero blocking QDBusInterface (25 s Introspect) in system D-Bus sources.
    for (const char* rel :
         {"/src/source/system/SleepMonitor.cpp", "/src/source/system/WakeInhibitor.cpp",
          "/src/source/system/SecretServiceStore.cpp"}) {
        const QString text = readTextFile(root + QString::fromLatin1(rel));
        INFO(rel);
        CHECK_FALSE(containsNonCommentToken(text, QStringLiteral("QDBusInterface")));
    }

    // Zero hot-path Moonlight locks in SlotRouter and MoonlightControlStream.
    for (const char* rel : {"/src/app/SlotRouter.h", "/src/app/SlotRouter.cpp"}) {
        const QString text = readTextFile(root + QString::fromLatin1(rel));
        INFO(rel);
        CHECK_FALSE(containsNonCommentToken(text, QStringLiteral("moonlightMtx_")));
    }
    for (const char* rel : {"/src/source/moonlight/MoonlightControlStream.h",
                            "/src/source/moonlight/MoonlightControlStream.cpp"}) {
        const QString text = readTextFile(root + QString::fromLatin1(rel));
        INFO(rel);
        CHECK_FALSE(containsNonCommentToken(text, QStringLiteral("linkMtx_")));
    }

    // WireLine uses GPU SceneGraph geometry rather than software Canvas repaints.
    const QString wireQml = readTextFile(root + QStringLiteral("/src/qml/kit/WireLine.qml"));
    CHECK_FALSE(containsNonCommentToken(wireQml, QStringLiteral("Canvas")));

    // EditBindingPage deduplicates host probes/catalog fetches and ignores deadzonesChanged.
    const QString editBindingPerfQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/EditBindingPage.qml"));
    CHECK(editBindingPerfQml.contains(QStringLiteral("probedMoonlightHostId")));
    CHECK(editBindingPerfQml.contains(QStringLiteral("fetchedCatalogHostId")));
    CHECK_FALSE(editBindingPerfQml.contains(QStringLiteral("onDeadzonesChanged")));

    // InputInspectorPage uses static stick/trigger items rather than 30 Hz Repeaters.
    const QString inspectorQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/InputInspectorPage.qml"));
    CHECK_FALSE(inspectorQml.contains(QStringLiteral("model: page.sticks")));
    CHECK_FALSE(inspectorQml.contains(QStringLiteral("model: page.triggers")));

    // Idle-bus backend availability guardrails: DiagnosticsPage renders "idle", PcDetailPage
    // refreshes on diagnosticsHostsChanged, and AppViewModel folds via the reducer (never raw ack).
    const QString diagPage =
        readTextFile(root + QStringLiteral("/src/qml/pages/DiagnosticsPage.qml")) +
        readTextFile(root + QStringLiteral("/src/qml/pages/DiagnosticsHostsSection.qml"));
    CHECK(diagPage.contains(QStringLiteral("host.backend === \"idle\"")));
    const QString pcDetailQml =
        readTextFile(root + QStringLiteral("/src/qml/pages/PcDetailPage.qml"));
    CHECK(pcDetailQml.contains(QStringLiteral("function onDiagnosticsHostsChanged()")));
    const QString connMapsDiag = readTextFile(root + QStringLiteral("/src/qml/ConnectionMaps.cpp"));
    CHECK(connMapsDiag.contains(QStringLiteral("reducer::satelliteBackendAvailabilityCode(")));
    CHECK_FALSE(connMapsDiag.contains(QStringLiteral(
        "out[QStringLiteral(\"backendAvailable\")] = static_cast<int>(facts.backendAvailable)")));
}
