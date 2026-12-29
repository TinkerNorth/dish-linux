// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "qml/HomeCards.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>

namespace {

QString qmlSource(const QString& path) {
    QFile file(QStringLiteral(DISH_REPO_ROOT "/src/qml/") + path);
    REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("Home shares both inventories and pins creation outside the scroll view",
          "[home][inventory]") {
    const auto home = qmlSource(QStringLiteral("pages/HomePage.qml"));
    const auto homeBindings = qmlSource(QStringLiteral("pages/HomeBindingsSection.qml"));
    const auto controllers = qmlSource(QStringLiteral("pages/ControllersPage.qml"));
    const auto connections = qmlSource(QStringLiteral("pages/ConnectionsPage.qml"));
    const auto bindings = home.indexOf(QStringLiteral("HomeBindingsSection {"));
    const auto pads = home.indexOf(QStringLiteral("Available controllers"));
    const auto pcs = home.indexOf(QStringLiteral("Available connections"));
    CHECK(bindings >= 0);
    CHECK(homeBindings.contains(QStringLiteral("Active bindings")));
    CHECK(pads > bindings);
    CHECK(pcs > pads);
    CHECK(home.contains(QStringLiteral("ControllerGrid {")));
    CHECK(controllers.contains(QStringLiteral("ControllerGrid {")));
    CHECK(home.contains(QStringLiteral("SavedConnectionGrid {")));
    CHECK(connections.contains(QStringLiteral("SavedConnectionGrid {")));
    CHECK_FALSE(home.contains(QStringLiteral("header: Item")));
    CHECK(home.contains(QStringLiteral("headerAddBinding: page.emptyHome ?")));
    CHECK(home.contains(QStringLiteral("visible: page.emptyHome")));
    CHECK_FALSE(home.contains(QStringLiteral("readyControllersPill")));
    const auto grid = qmlSource(QStringLiteral("kit/CardGrid.qml"));
    const auto saved = qmlSource(QStringLiteral("pages/SavedConnectionGrid.qml"));
    CHECK(grid.contains(QStringLiteral("onVisibleChildrenChanged")));
    CHECK(saved.contains(QStringLiteral("cards.move(j, i, 1)")));
    CHECK_FALSE(saved.contains(QStringLiteral("cards.clear()")));
}

TEST_CASE("Home creation stays in the title row with a keyboard target and a compact label",
          "[home][header]") {
    const auto shell = qmlSource(QStringLiteral("AppShell.qml"));
    const auto header = qmlSource(QStringLiteral("AppShellHeader.qml"));
    const auto title = header.indexOf(QStringLiteral("text: hdr.headerTitle"));
    const auto action = header.indexOf(QStringLiteral("id: addBinding"));
    const auto sub = header.indexOf(QStringLiteral("text: hdr.headerSub"));
    CHECK(title >= 0);
    CHECK(action > title);
    CHECK(sub > action);
    CHECK(shell.contains(QStringLiteral("shell._cur.headerAddBinding")));
    CHECK(header.contains(QStringLiteral("addBinding.activeFocus")));
    CHECK(header.contains(QStringLiteral("addBinding.visible && addBinding.enabled")));
    CHECK(header.contains(QStringLiteral("Accessible.name: addBinding.label")));
    CHECK(header.contains(QStringLiteral("addBinding.plusOnly")));
}

TEST_CASE("One labelled discovery indicator stays above Connections and the destination list",
          "[home][discovery][header]") {
    const auto shell =
        qmlSource(QStringLiteral("AppShell.qml")) + qmlSource(QStringLiteral("AppShellHeader.qml"));
    const auto connections = qmlSource(QStringLiteral("pages/ConnectionsPage.qml"));
    const auto wizard = qmlSource(QStringLiteral("wizard/SetupWizardPage.qml"));
    const auto destination = qmlSource(QStringLiteral("wizard/WizardDestinationPage.qml"));
    CHECK(shell.count(QStringLiteral("Kit.DishProgressBar {")) == 1);
    CHECK(shell.contains(QStringLiteral("Accessible.name: hdr.headerProgress")));
    CHECK(shell.contains(QStringLiteral("text: hdr.headerProgress")));
    CHECK(connections.contains(QStringLiteral("headerProgress: page.discoveryLive")));
    CHECK_FALSE(connections.contains(QStringLiteral("Kit.DishProgressBar {")));
    CHECK(wizard.contains(QStringLiteral("wizard.step === 1 && destinationPage.discoveryLive")));
    CHECK_FALSE(destination.contains(QStringLiteral("Kit.DishProgressBar {")));
}

TEST_CASE("Discovery hides the empty results section until the first PC arrives",
          "[home][discovery]") {
    const auto page = qmlSource(QStringLiteral("pages/ConnectionsPage.qml"));
    const auto heading = page.indexOf(QStringLiteral("qsTr(\"Found on network\")"));
    REQUIRE(heading >= 0);
    const auto section = page.lastIndexOf(QStringLiteral("ColumnLayout {"), heading);
    REQUIRE(section >= 0);
    const auto beforeHeading = page.mid(section, heading - section);
    CHECK(beforeHeading.contains(QStringLiteral(
        "visible: !page.emptyEverywhere && (page.foundCount > 0 || !page.discoveryLive)")));
    CHECK(beforeHeading.contains(QStringLiteral("visible: page.foundCount > 0")));
    CHECK(page.contains(QStringLiteral("visible: page.foundCount === 0 && !page.discoveryLive")));
}

TEST_CASE("A late Satellite or Moonlight PC still has all its card roles", "[home][inventory]") {
    const auto saved = qmlSource(QStringLiteral("pages/SavedConnectionGrid.qml"));
    CHECK(saved.contains(QStringLiteral("map(page.cardFields)")));
    CHECK(saved.contains(QStringLiteral("latencyText: row.latencyText")));
    CHECK(saved.contains(QStringLiteral("appName: row.appName")));
    CHECK(saved.contains(QStringLiteral("cards.setProperty(i, \"latencyText\"")));
}

TEST_CASE("The binding surface only edits and keeps both directions and the two measured rates",
          "[home][binding]") {
    const auto home = qmlSource(QStringLiteral("pages/HomePage.qml")) +
                      qmlSource(QStringLiteral("pages/HomeBindingsSection.qml"));
    const auto card = qmlSource(QStringLiteral("kit/BindingCard.qml"));
    CHECK(home.contains(QStringLiteral("motionHz")));
    CHECK(home.contains(QStringLiteral("gamepadHz")));
    CHECK(home.contains(QStringLiteral("App.controllers.bindingFeatures(")));
    CHECK(card.contains(QStringLiteral("To PC")));
    CHECK(card.contains(QStringLiteral("From PC")));
    CHECK(card.contains(QStringLiteral("Edit binding")));
    CHECK(card.contains(QStringLiteral("rateTitle.width >= rateLabelMetrics.advanceWidth")));
    CHECK(card.count(QStringLiteral("Layout.minimumWidth: implicitWidth")) >= 2);
    CHECK(card.contains(QStringLiteral("rateHover.hovered && rateTitle.text !== card.rateLabel")));
    CHECK_FALSE(card.contains(QStringLiteral("fixClicked")));
    CHECK_FALSE(card.contains(QStringLiteral("fixActionRequested")));
    CHECK_FALSE(card.contains(QStringLiteral("recoveryActionText")));
    CHECK_FALSE(card.contains(QStringLiteral("primaryActionLabel")));
}

TEST_CASE("Compact session controls keep disclosure and microphone without a readiness pill",
          "[home][sessions]") {
    const auto shell =
        qmlSource(QStringLiteral("AppShell.qml")) + qmlSource(QStringLiteral("AppShellHeader.qml"));
    CHECK_FALSE(shell.contains(QStringLiteral("readyPcPill")));
    CHECK_FALSE(shell.contains(QStringLiteral("idlePcReadyPill")));
    CHECK(shell.contains(QStringLiteral("SessionDisclosure {")));
    CHECK(shell.contains(QStringLiteral("shell.sessionCompact")));
    CHECK(shell.contains(QStringLiteral("shell.hasSessions")));
    CHECK(shell.contains(QStringLiteral("micChip")));
    const auto toggle = qmlSource(QStringLiteral("kit/SessionDisclosure.qml"));
    // Accessible.expanded is unavailable on the distribution Qt before 6.12.
    CHECK_FALSE(toggle.contains(QStringLiteral("Accessible.expanded:")));
    CHECK(toggle.contains(QStringLiteral("Accessible.checkable: true")));
    CHECK(toggle.contains(QStringLiteral("Accessible.checked: !disclosure.compactMode")));
    CHECK(shell.contains(QStringLiteral("onNonLatencyChanged()")));
    const auto flyout = qmlSource(QStringLiteral("SessionPopover.qml"));
    CHECK(flyout.count(QStringLiteral("Accessible.description: row.label")) == 4);
}

namespace {
using dish::qml::ConnectionCard;

QVariantMap feature(const QString& key, const QString& verdict = QStringLiteral("available")) {
    return {{QStringLiteral("feature"), key}, {QStringLiteral("verdict"), verdict}};
}
} // namespace

TEST_CASE("Home ranks live routes across transports without counting peers or stale occupancy",
          "[home][inventory]") {
    const QList<ConnectionCard> cards{
        {{{QStringLiteral("id"), 1}}, false, false, 4, 0, 4, false},
        {{{QStringLiteral("id"), 2}}, true, true, 1, 8, 16, false},
        {{{QStringLiteral("id"), 3}}, false, true, 0, 0, 4, false},
        {{{QStringLiteral("id"), 4}}, true, true, 3, 0, 4, false},
        {{{QStringLiteral("id"), 5}}, true, true, 0, 4, 4, false},
        {{{QStringLiteral("id"), 6}}, true, true, 1, 0, 4, false},
        {{{QStringLiteral("id"), 7}}, true, true, 0, 0, 16, true},
        {{{QStringLiteral("id"), 8}}, true, true, 0, 0, 0, false},
    };
    const auto rows = dish::qml::connectionCards(cards, true);
    QList<int> ids;
    for (const auto& row : rows) { ids.append(row.toMap().value(QStringLiteral("id")).toInt()); }
    CHECK(ids == QList<int>{4, 2, 6, 3, 8, 1});
    const auto all = dish::qml::connectionCards(cards, false);
    REQUIRE(all.size() == cards.size());
    for (qsizetype i = 0; i < all.size(); ++i) { CHECK(all[i].toMap() == cards[i].data); }
    CHECK(dish::qml::connectionCards({}, true).isEmpty());
}

TEST_CASE("Directions exclude disabled features, connection controls and a locally muted mic",
          "[home][features]") {
    const QVariantList rows{
        feature(QStringLiteral("motion"), QStringLiteral("off")),
        feature(QStringLiteral("mic")),
        feature(QStringLiteral("mouse")),
        feature(QStringLiteral("lightbar"), QStringLiteral("unavailable")),
        feature(QStringLiteral("speaker"), QStringLiteral("pending")),
        feature(QStringLiteral("gamepad")),
        feature(QStringLiteral("touchpad")),
        feature(QStringLiteral("rumble")),
        feature(QStringLiteral("hapticAudio")),
    };
    const auto outgoing = QStringLiteral("toPc");
    const auto incoming = QStringLiteral("fromPc");
    const auto muted = dish::qml::activeDirections(rows, false);
    CHECK(muted.value(outgoing).toStringList() ==
          QStringList{QStringLiteral("gamepad"), QStringLiteral("touchpad")});
    CHECK(muted.value(incoming).toStringList() ==
          QStringList{QStringLiteral("rumble"), QStringLiteral("hapticAudio")});
    const auto armed = dish::qml::activeDirections(rows, true);
    CHECK(armed.value(outgoing).toStringList().last() == QStringLiteral("mic"));
    CHECK(dish::qml::activeDirections({}, true).value(incoming).toStringList().isEmpty());
}
