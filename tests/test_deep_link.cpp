// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Strict allowlist and zero-auto-mutation tests for dish:// deep links (N-12),
// .desktop quicklist actions, and CLI launch arguments.

#include "core/reducer/DeepLink.h"
#include "source/net/DeepLinkCodec.h"

#include <catch2/catch_test_macros.hpp>

#include <QStringList>

#include <string>

using dish::net::parseDeepLink;
using dish::net::parseLaunchArgs;
using dish::reducer::DeepLink;
using dish::reducer::DeepLinkTarget;
using dish::reducer::parseDesktopAction;

TEST_CASE("parseDeepLink: accepts all allowlisted static destinations", "[deeplink]") {
    const auto empty = parseDeepLink("dish://");
    REQUIRE(empty.has_value());
    CHECK(empty->target == DeepLinkTarget::Home);

    const auto home = parseDeepLink("dish://home");
    REQUIRE(home.has_value());
    CHECK(home->target == DeepLinkTarget::Home);

    const auto homeUpper = parseDeepLink("DISH://HOME/#section");
    REQUIRE(homeUpper.has_value());
    CHECK(homeUpper->target == DeepLinkTarget::Home);

    CHECK(parseDeepLink("dish://bindings")->target == DeepLinkTarget::Home);
    CHECK(parseDeepLink("dish://controllers")->target == DeepLinkTarget::Controllers);
    CHECK(parseDeepLink("dish://connections/")->target == DeepLinkTarget::Connections);
    CHECK(parseDeepLink("dish://settings")->target == DeepLinkTarget::Settings);
    CHECK(parseDeepLink("dish://diagnostics")->target == DeepLinkTarget::Diagnostics);
    CHECK(parseDeepLink("dish://setup")->target == DeepLinkTarget::Setup);
    CHECK(parseDeepLink("dish://scan")->target == DeepLinkTarget::Scan);
}

TEST_CASE("parseDeepLink: decodes controller(s)/<id> and pc/connections/<id> safely",
          "[deeplink]") {
    const auto ctrl = parseDeepLink("dish://controller/sdl%3A0-dualsense");
    REQUIRE(ctrl.has_value());
    CHECK(ctrl->target == DeepLinkTarget::ControllerDetail);
    CHECK(ctrl->id == "sdl:0-dualsense");

    // Canonical plural alias D-86.1: dish://controllers/<id>.
    const auto ctrlPlural = parseDeepLink("dish://controllers/sdl%3A0-dualsense/");
    REQUIRE(ctrlPlural.has_value());
    CHECK(ctrlPlural->target == DeepLinkTarget::ControllerDetail);
    CHECK(ctrlPlural->id == "sdl:0-dualsense");

    const auto pc = parseDeepLink("dish://pc/host-uuid-1234/");
    REQUIRE(pc.has_value());
    CHECK(pc->target == DeepLinkTarget::PcDetail);
    CHECK(pc->id == "host-uuid-1234");

    // Canonical plural alias D-86.1: dish://connections/<id>.
    const auto connPlural = parseDeepLink("dish://connections/host-uuid-1234");
    REQUIRE(connPlural.has_value());
    CHECK(connPlural->target == DeepLinkTarget::PcDetail);
    CHECK(connPlural->id == "host-uuid-1234");

    // D-88 read-only binding deep link: dish://binding/<id> and dish://bindings/<id>.
    const auto binding = parseDeepLink("dish://binding/sdl%3A0-dualsense");
    REQUIRE(binding.has_value());
    CHECK(binding->target == DeepLinkTarget::BindingDetail);
    CHECK(binding->id == "sdl:0-dualsense");

    const auto bindingPlural = parseDeepLink("dish://bindings/sdl%3A0-dualsense/");
    REQUIRE(bindingPlural.has_value());
    CHECK(bindingPlural->target == DeepLinkTarget::BindingDetail);
    CHECK(bindingPlural->id == "sdl:0-dualsense");

    // Consecutive percent escapes, trailing percent escape, and literal '+' in paths vs queries.
    const auto consecutive = parseDeepLink("dish://pc/a%3A%3Ab%2B+%20");
    REQUIRE(consecutive.has_value());
    CHECK(consecutive->target == DeepLinkTarget::PcDetail);
    CHECK(consecutive->id == "a::b++ ");
}

TEST_CASE("parseDeepLink: custom-connection prefills address/host, transport/protocol, and name",
          "[deeplink]") {
    const auto link = parseDeepLink("dish://custom-connection?address=192.168.1.50%3A9443"
                                    "&transport=Satellite&name=Living+Room");
    REQUIRE(link.has_value());
    CHECK(link->target == DeepLinkTarget::CustomConnection);
    CHECK(link->address == "192.168.1.50:9443");
    CHECK(link->transport == "satellite");
    CHECK(link->name == "Living Room");
    CHECK(parseDeepLink("dish://custom-connection?name=A%2BB+C")->name == "A+B C");

    // Canonical D-86.1 parameter aliases: host and protocol.
    const auto aliasLink =
        parseDeepLink("dish://custom-connection?host=10.0.0.5&protocol=moonlight&name=Desk");
    REQUIRE(aliasLink.has_value());
    CHECK(aliasLink->target == DeepLinkTarget::CustomConnection);
    CHECK(aliasLink->address == "10.0.0.5");
    CHECK(aliasLink->transport == "moonlight");
    CHECK(aliasLink->name == "Desk");

    // Unknown transport values fall back cleanly to "auto".
    const auto fallback =
        parseDeepLink("dish://custom-connection?address=%5Bfe80%3A%3A1%5D&transport=ssh&extra=1");
    REQUIRE(fallback.has_value());
    CHECK(fallback->address == "[fe80::1]");
    CHECK(fallback->transport == "auto");
    CHECK(fallback->name.empty());
    CHECK(fallback->udpPort == 0);

    // Optional Satellite UDP streaming port via udp / udpport query params, plus host+port.
    const auto withUdp =
        parseDeepLink("dish://custom-connection?address=100.80.1.2%3A9444&transport=satellite"
                      "&udp=9877&name=Tailscale+PC");
    REQUIRE(withUdp.has_value());
    CHECK(withUdp->address == "100.80.1.2:9444");
    CHECK(withUdp->transport == "satellite");
    CHECK(withUdp->name == "Tailscale PC");
    CHECK(withUdp->udpPort == 9877);

    const auto withUdpPort = parseDeepLink(
        "dish://custom-connection?host=gaming-pc.ts.net&port=9444&udpport=9900&protocol=satellite");
    REQUIRE(withUdpPort.has_value());
    CHECK(withUdpPort->address == "gaming-pc.ts.net:9444");
    CHECK(withUdpPort->transport == "satellite");
    CHECK(withUdpPort->udpPort == 9900);

    // Separate `port` combines with `address` or bracketed IPv6 whenever no :port suffix exists.
    const auto addrPlusPort =
        parseDeepLink("dish://custom-connection?address=100.80.1.2&port=9444&udp=9877");
    REQUIRE(addrPlusPort.has_value());
    CHECK(addrPlusPort->address == "100.80.1.2:9444");
    CHECK(addrPlusPort->udpPort == 9877);

    const auto ipv6HostPlusPort =
        parseDeepLink("dish://custom-connection?host=%5Bfe80%3A%3A1%5D&port=47989");
    REQUIRE(ipv6HostPlusPort.has_value());
    CHECK(ipv6HostPlusPort->address == "[fe80::1]:47989");

    const auto ipv6AddrPlusPort =
        parseDeepLink("dish://custom-connection?address=%5Bfe80%3A%3A1%5D&port=47989");
    REQUIRE(ipv6AddrPlusPort.has_value());
    CHECK(ipv6AddrPlusPort->address == "[fe80::1]:47989");

    // Existing :port suffix is not doubled when `port` is also supplied.
    const auto addrAlreadyHasPort =
        parseDeepLink("dish://custom-connection?address=100.80.1.2%3A9443&port=9444");
    REQUIRE(addrAlreadyHasPort.has_value());
    CHECK(addrAlreadyHasPort->address == "100.80.1.2:9443");

    const auto ipv6AlreadyHasPort =
        parseDeepLink("dish://custom-connection?address=%5Bfe80%3A%3A1%5D%3A47984&port=47989");
    REQUIRE(ipv6AlreadyHasPort.has_value());
    CHECK(ipv6AlreadyHasPort->address == "[fe80::1]:47984");

    // Out-of-range or non-numeric UDP ports are ignored rather than propagating garbage.
    CHECK(parseDeepLink("dish://custom-connection?host=100.80.1.2&udp=0")->udpPort == 0);
    CHECK(parseDeepLink("dish://custom-connection?host=100.80.1.2&udp=65536")->udpPort == 0);
    CHECK(parseDeepLink("dish://custom-connection?host=100.80.1.2&udpport=abc")->udpPort == 0);
    CHECK(parseDeepLink("dish://custom-connection?host=100.80.1.2&udp=-1")->udpPort == 0);
    CHECK_FALSE(parseDeepLink("dish://custom-connection?host=100.80.1.2&udp=9876%00").has_value());
}

TEST_CASE("parseDeepLink: pair-relay takes a PIN of 4 to 8 digits and nothing else", "[deeplink]") {
    const std::string relay = "dish://pair-relay?host=10.0.0.5&pin=";
    CHECK(parseDeepLink(relay + "1234").has_value());
    CHECK(parseDeepLink(relay + "12345678").has_value());
    for (const char* bad : {"", "123", "123456789", "12a4", "1234%20"}) {
        INFO("pin=" << bad);
        CHECK_FALSE(parseDeepLink(relay + bad).has_value());
    }
}

TEST_CASE("parseDeepLink: rejects unknown, mutating, malformed, or unsafe URIs", "[deeplink]") {
    // Non-dish schemes and empty inputs.
    CHECK_FALSE(parseDeepLink("").has_value());
    CHECK_FALSE(parseDeepLink("https://dish.tinkernorth.com").has_value());
    CHECK_FALSE(parseDeepLink("dish:home").has_value());

    // Zero-auto-mutation security law: mutating actions must never parse.
    CHECK_FALSE(parseDeepLink("dish://pair/host-1").has_value());
    CHECK_FALSE(parseDeepLink("dish://bind/slot-1/host-1").has_value());
    CHECK_FALSE(parseDeepLink("dish://unbind/slot-1").has_value());
    CHECK_FALSE(parseDeepLink("dish://forget/host-1").has_value());
    CHECK_FALSE(parseDeepLink("dish://disconnect/host-1").has_value());
    CHECK_FALSE(parseDeepLink("dish://quit").has_value());
    CHECK_FALSE(parseDeepLink("dish://settings/theme").has_value());

    // Authority tricks, path traversal, nested paths, and missing ids.
    CHECK_FALSE(parseDeepLink("dish://user@home").has_value());
    CHECK_FALSE(parseDeepLink("dish://home:8080").has_value());
    CHECK_FALSE(parseDeepLink("dish://binding").has_value());
    CHECK_FALSE(parseDeepLink("dish://binding/").has_value());
    CHECK_FALSE(parseDeepLink("dish://binding/..").has_value());
    CHECK_FALSE(parseDeepLink("dish://bindings/..").has_value());
    CHECK_FALSE(parseDeepLink("dish://binding/a/b").has_value());
    CHECK_FALSE(parseDeepLink("dish://bindings/a/b").has_value());
    CHECK_FALSE(parseDeepLink("dish://controller").has_value());
    CHECK_FALSE(parseDeepLink("dish://controller/").has_value());
    CHECK_FALSE(parseDeepLink("dish://controller/..").has_value());
    CHECK_FALSE(parseDeepLink("dish://controllers/..").has_value());
    CHECK_FALSE(parseDeepLink("dish://controller/.").has_value());
    CHECK_FALSE(parseDeepLink("dish://controller/a/b").has_value());
    CHECK_FALSE(parseDeepLink("dish://controllers/a/b").has_value());
    CHECK_FALSE(parseDeepLink("dish://connections/a/b").has_value());
    CHECK_FALSE(parseDeepLink("dish://controller/a%2Fb").has_value());
    CHECK_FALSE(parseDeepLink("dish://pc/a%5Cb").has_value());

    // Control characters, invalid percent escapes, and oversized URIs.
    CHECK_FALSE(parseDeepLink("dish://home\n").has_value());
    CHECK_FALSE(parseDeepLink("dish://pc/host%00id").has_value());
    CHECK_FALSE(parseDeepLink("dish://pc/host%1fid").has_value());
    CHECK_FALSE(parseDeepLink("dish://pc/host%7fid").has_value());
    CHECK_FALSE(parseDeepLink("dish://pc/host%ZZ").has_value());
    CHECK_FALSE(parseDeepLink("dish://pc/host%2").has_value());
    CHECK_FALSE(parseDeepLink("dish://custom-connection?address=1.2.3.4%0d%0a").has_value());

    const std::string oversized = "dish://pc/" + std::string(600u, 'a');
    CHECK_FALSE(parseDeepLink(oversized).has_value());
}

TEST_CASE("parseDesktopAction: allowlists quicklist actions only", "[deeplink]") {
    CHECK(parseDesktopAction("connections")->target == DeepLinkTarget::Connections);
    CHECK(parseDesktopAction("CONTROLLERS")->target == DeepLinkTarget::Controllers);
    CHECK(parseDesktopAction("settings")->target == DeepLinkTarget::Settings);
    CHECK(parseDesktopAction("scan")->target == DeepLinkTarget::Scan);
    CHECK_FALSE(parseDesktopAction("quit").has_value());
    CHECK_FALSE(parseDesktopAction("pair").has_value());
    CHECK_FALSE(parseDesktopAction("").has_value());
}

TEST_CASE("parseLaunchArgs: parses --background and optional dish:// URI", "[deeplink]") {
    const auto plain = parseLaunchArgs(QStringList{QStringLiteral("dish")});
    CHECK_FALSE(plain.startInBackground);
    CHECK(plain.rawUri.empty());
    CHECK_FALSE(plain.deepLink.has_value());

    const auto bg =
        parseLaunchArgs(QStringList{QStringLiteral("dish"), QStringLiteral("--background")});
    CHECK(bg.startInBackground);
    CHECK(bg.rawUri.empty());

    const auto uri =
        parseLaunchArgs(QStringList{QStringLiteral("dish"), QStringLiteral("dish://diagnostics")});
    CHECK_FALSE(uri.startInBackground);
    CHECK(uri.rawUri == "dish://diagnostics");
    REQUIRE(uri.deepLink.has_value());
    CHECK(uri.deepLink->target == DeepLinkTarget::Diagnostics);

    const auto both =
        parseLaunchArgs(QStringList{QStringLiteral("dish"), QStringLiteral("--unknown"),
                                    QStringLiteral("--background"), QStringLiteral("dish://scan")});
    CHECK(both.startInBackground);
    CHECK(both.rawUri == "dish://scan");
    REQUIRE(both.deepLink.has_value());
    CHECK(both.deepLink->target == DeepLinkTarget::Scan);
}
