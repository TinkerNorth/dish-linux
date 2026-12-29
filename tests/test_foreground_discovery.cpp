// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Decision D-83 tests: continuous foreground LAN discovery policy, sweep diff
// no-churn equivalence, Home/Connections loader visibility rules, and unified
// Custom connection parsing.

#include "core/reducer/ApplyBindingMachine.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "core/reducer/LinuxPlatformPolicy.h"
#include "source/connection/ParallelHostProbe.h"
#include "source/net/HostAddressParser.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using dish::net::CustomAddressError;
using dish::net::CustomTransport;
using dish::net::isIpv4Literal;
using dish::net::parseCustomConnection;
using dish::net::parseOptionalPort;
using dish::net::ResolvedAddressVerdict;
using dish::net::selectResolvedSatelliteIpv4;
using dish::reducer::advanceDiscoveryGrace;
using dish::reducer::discoveredHostListsEqual;
using dish::reducer::DiscoveredHostSignature;
using dish::reducer::DiscoveryPolicyInput;
using dish::reducer::DiscoveryTransition;
using dish::reducer::DiscoveryUiStateInput;
using dish::reducer::kDiscoveryPruneMissLimit;
using dish::reducer::kForegroundDiscoveryIntervalMs;
using dish::reducer::reduceDiscoveryGate;
using dish::reducer::shouldRunContinuousDiscovery;
using dish::reducer::showConnectionsEmptyLoader;
using dish::reducer::showConnectionsFoundSearching;
using dish::reducer::showHomeEmptyLoader;

TEST_CASE("Foreground discovery lifecycle: start, tray hide, sleep, active stream, and OS gate",
          "[reducer][discovery][d83]") {
    REQUIRE(kForegroundDiscoveryIntervalMs == 12'000);

    DiscoveryPolicyInput base{};
    base.started = false;
    base.windowVisible = true;
    base.sleeping = false;
    base.streamingActive = false;
    base.onDiscoverySurface = false;
    base.localNetworkPermitted = true;

    // Before start(), discovery stays paused.
    CHECK_FALSE(shouldRunContinuousDiscovery(base));
    auto r0 = reduceDiscoveryGate(false, base);
    CHECK_FALSE(r0.nextActive);
    CHECK(r0.transition == DiscoveryTransition::NoOp);

    // Cold launch start immediately transitions idle -> StartOrResume.
    base.started = true;
    CHECK(shouldRunContinuousDiscovery(base));
    auto rStart = reduceDiscoveryGate(false, base);
    CHECK(rStart.nextActive);
    CHECK(rStart.transition == DiscoveryTransition::StartOrResume);

    // Steady state stays active with NoOp (12 s cadence runs without flicker).
    auto rSteady = reduceDiscoveryGate(true, base);
    CHECK(rSteady.nextActive);
    CHECK(rSteady.transition == DiscoveryTransition::NoOp);

    // Hidden to tray / minimized pauses immediately.
    auto trayHidden = base;
    trayHidden.windowVisible = false;
    CHECK_FALSE(shouldRunContinuousDiscovery(trayHidden));
    auto rHide = reduceDiscoveryGate(true, trayHidden);
    CHECK_FALSE(rHide.nextActive);
    CHECK(rHide.transition == DiscoveryTransition::Pause);

    // Restoring window from tray resumes immediately.
    auto rShow = reduceDiscoveryGate(false, base);
    CHECK(rShow.nextActive);
    CHECK(rShow.transition == DiscoveryTransition::StartOrResume);

    // Logind PrepareForSleep pauses active discovery; waking while tray-hidden stays paused.
    auto sleeping = base;
    sleeping.sleeping = true;
    auto rSleep = reduceDiscoveryGate(true, sleeping);
    CHECK_FALSE(rSleep.nextActive);
    CHECK(rSleep.transition == DiscoveryTransition::Pause);

    auto wakeHidden = trayHidden;
    wakeHidden.sleeping = false;
    CHECK_FALSE(shouldRunContinuousDiscovery(wakeHidden));
    auto rWakeHidden = reduceDiscoveryGate(false, wakeHidden);
    CHECK_FALSE(rWakeHidden.nextActive);
    CHECK(rWakeHidden.transition == DiscoveryTransition::NoOp);

    // Waking while visible resumes discovery cleanly.
    auto rWakeVisible = reduceDiscoveryGate(false, base);
    CHECK(rWakeVisible.nextActive);
    CHECK(rWakeVisible.transition == DiscoveryTransition::StartOrResume);

    // Active streaming outside Connections/Setup pauses foreground discovery (hot-path safety).
    auto streamingHome = base;
    streamingHome.streamingActive = true;
    streamingHome.onDiscoverySurface = false;
    CHECK_FALSE(shouldRunContinuousDiscovery(streamingHome));
    auto rStreamPause = reduceDiscoveryGate(true, streamingHome);
    CHECK_FALSE(rStreamPause.nextActive);
    CHECK(rStreamPause.transition == DiscoveryTransition::Pause);

    // Navigating to Connections or Setup Stage 2 during an active stream permits discovery.
    auto streamingConnections = streamingHome;
    streamingConnections.onDiscoverySurface = true;
    CHECK(shouldRunContinuousDiscovery(streamingConnections));
    auto rStreamResume = reduceDiscoveryGate(false, streamingConnections);
    CHECK(rStreamResume.nextActive);
    CHECK(rStreamResume.transition == DiscoveryTransition::StartOrResume);

    // Leaving Connections while still streaming pauses again.
    auto rLeaveConnections = reduceDiscoveryGate(true, streamingHome);
    CHECK_FALSE(rLeaveConnections.nextActive);
    CHECK(rLeaveConnections.transition == DiscoveryTransition::Pause);

    // Ending the active stream on Home resumes foreground discovery cleanly.
    auto rStreamStop = reduceDiscoveryGate(false, base);
    CHECK(rStreamStop.nextActive);
    CHECK(rStreamStop.transition == DiscoveryTransition::StartOrResume);

    // OS permission gate false blocks and pauses discovery even when visible and idle.
    auto blocked = base;
    blocked.localNetworkPermitted = false;
    CHECK_FALSE(shouldRunContinuousDiscovery(blocked));
    auto rGateOff = reduceDiscoveryGate(true, blocked);
    CHECK_FALSE(rGateOff.nextActive);
    CHECK(rGateOff.transition == DiscoveryTransition::Pause);
}

TEST_CASE("Discovery sweep diff ignores unchanged or reordered hosts and flags real deltas",
          "[reducer][discovery][d82][d83]") {
    const DiscoveredHostSignature satA{"mid:pc-a", "PC A", "192.168.1.10", 9443, true, false, 1};
    const DiscoveredHostSignature moonB{"uuid-b", "Desk PC", "192.168.1.20", 47989, true, true, 2};

    CHECK(discoveredHostListsEqual({}, {}));
    CHECK(discoveredHostListsEqual({satA, moonB}, {satA, moonB}));
    CHECK(discoveredHostListsEqual({satA, moonB}, {moonB, satA}));

    // Any change to id, name, address, port, reachable, paired, or trust must be detected.
    auto changedId = satA;
    changedId.id = "mid:pc-z";
    CHECK_FALSE(discoveredHostListsEqual({satA}, {changedId}));

    auto changedName = satA;
    changedName.name = "Studio";
    CHECK_FALSE(discoveredHostListsEqual({satA}, {changedName}));

    auto changedAddr = satA;
    changedAddr.address = "192.168.1.99";
    CHECK_FALSE(discoveredHostListsEqual({satA}, {changedAddr}));

    auto changedPort = satA;
    changedPort.port = 9444;
    CHECK_FALSE(discoveredHostListsEqual({satA}, {changedPort}));

    auto changedReach = satA;
    changedReach.reachable = false;
    CHECK_FALSE(discoveredHostListsEqual({satA}, {changedReach}));

    auto changedPaired = satA;
    changedPaired.paired = true;
    CHECK_FALSE(discoveredHostListsEqual({satA}, {changedPaired}));

    auto changedTrust = moonB;
    changedTrust.trustRank = 1;
    CHECK_FALSE(discoveredHostListsEqual({moonB}, {changedTrust}));

    CHECK_FALSE(discoveredHostListsEqual({satA}, {satA, moonB}));
}

TEST_CASE("Home and Connections loader visibility rules match D-83.3", "[reducer][loaders][d83]") {
    // 0 PCs on Home with foreground discovery active -> loader stays visible between sweeps.
    DiscoveryUiStateInput emptySteady{0, 0, true, false, false, true};
    CHECK(showHomeEmptyLoader(emptySteady));
    CHECK(showConnectionsEmptyLoader(emptySteady));
    CHECK_FALSE(showConnectionsFoundSearching(emptySteady));

    // When discovery is paused (e.g. tray hidden / blocked), empty loader hides.
    auto paused = emptySteady;
    paused.discoveryActive = false;
    CHECK_FALSE(showHomeEmptyLoader(paused));
    CHECK_FALSE(showConnectionsEmptyLoader(paused));

    // Manual scan while foreground gate transitions keeps Connections empty loader visible.
    auto manualScan = paused;
    manualScan.moonlightScanning = true;
    CHECK(showConnectionsEmptyLoader(manualScan));

    // Once at least one PC exists, Home stays calm while Connections keeps Found searching steady
    // whenever continuous foreground discovery or a manual sweep is active (no 4s/8s flicker).
    DiscoveryUiStateInput settledIdle{2, 0, true, false, false, true};
    CHECK_FALSE(showHomeEmptyLoader(settledIdle));
    CHECK_FALSE(showConnectionsEmptyLoader(settledIdle));
    CHECK(showConnectionsFoundSearching(settledIdle));

    auto settledPaused = settledIdle;
    settledPaused.discoveryActive = false;
    CHECK_FALSE(showConnectionsFoundSearching(settledPaused));

    auto settledDenied = settledIdle;
    settledDenied.localNetworkPermitted = false;
    CHECK_FALSE(showConnectionsFoundSearching(settledDenied));

    auto settledScanning = settledPaused;
    settledScanning.satelliteScanning = true;
    CHECK_FALSE(showHomeEmptyLoader(settledScanning));
    CHECK_FALSE(showConnectionsEmptyLoader(settledScanning));
    CHECK(showConnectionsFoundSearching(settledScanning));

    auto foundMoonScanning = settledPaused;
    foundMoonScanning.moonlightScanning = true;
    CHECK(showConnectionsFoundSearching(foundMoonScanning));

    // Discovered Satellite PC resolves Home empty state while keeping Connections searching.
    DiscoveryUiStateInput homeFoundSat{0, 1, true, true, false, true};
    CHECK_FALSE(showHomeEmptyLoader(homeFoundSat));
    CHECK_FALSE(showConnectionsEmptyLoader(homeFoundSat));
    CHECK(showConnectionsFoundSearching(homeFoundSat));

    // OS permission gate disabled hides all scan loaders.
    auto denied = emptySteady;
    denied.localNetworkPermitted = false;
    CHECK_FALSE(showHomeEmptyLoader(denied));
    CHECK_FALSE(showConnectionsEmptyLoader(denied));
    CHECK_FALSE(showConnectionsFoundSearching(denied));
}

TEST_CASE("Discovery grace prunes offline hosts after two consecutive missed sweeps",
          "[reducer][discovery][d83]") {
    REQUIRE(kDiscoveryPruneMissLimit == 2);

    std::unordered_map<std::string, int> misses;
    const std::unordered_set<std::string> noPins;

    // Sweep 1 discovers both hosts cleanly.
    CHECK(advanceDiscoveryGrace(misses, {"mid:a", "addr:192.168.1.20"}, noPins).empty());
    CHECK(misses["mid:a"] == 0);
    CHECK(misses["addr:192.168.1.20"] == 0);

    // Sweep 2 transiently drops Moonlight host: miss count reaches 1, nothing pruned yet.
    CHECK(advanceDiscoveryGrace(misses, {"mid:a"}, noPins).empty());
    CHECK(misses["mid:a"] == 0);
    CHECK(misses["addr:192.168.1.20"] == 1);

    // Sweep 3 sees Moonlight host again: counter resets to 0.
    CHECK(advanceDiscoveryGrace(misses, {"mid:a", "addr:192.168.1.20"}, noPins).empty());
    CHECK(misses["addr:192.168.1.20"] == 0);

    // Sweeps 4 and 5 miss Moonlight host twice consecutively: pruned on the second miss.
    CHECK(advanceDiscoveryGrace(misses, {"mid:a"}, noPins).empty());
    CHECK(misses["addr:192.168.1.20"] == 1);
    const auto pruned = advanceDiscoveryGrace(misses, {"mid:a"}, noPins);
    REQUIRE(pruned.size() == 1);
    CHECK(pruned[0] == "addr:192.168.1.20");
    CHECK(misses.find("addr:192.168.1.20") == misses.end());

    // A pinned host (e.g. pairing in flight) survives repeated missed sweeps.
    const std::unordered_set<std::string> pinA{"mid:a"};
    CHECK(advanceDiscoveryGrace(misses, {}, pinA).empty());
    CHECK(advanceDiscoveryGrace(misses, {}, pinA).empty());
    CHECK(misses["mid:a"] == 0);
}

TEST_CASE("Satellite hostname policy validates private IPv4 and refuses public or IPv6-only",
          "[net][custom-connection][d83]") {
    CHECK(isIpv4Literal("192.168.1.50"));
    CHECK(isIpv4Literal("127.0.0.1"));
    CHECK_FALSE(isIpv4Literal("den-pc.local"));
    CHECK_FALSE(isIpv4Literal("fe80::1"));
    CHECK_FALSE(isIpv4Literal("999.1.1.1"));

    {
        const auto res = selectResolvedSatelliteIpv4({});
        CHECK(res.verdict == ResolvedAddressVerdict::Unresolved);
        CHECK(res.resolvedIpv4.empty());
    }
    {
        const auto res = selectResolvedSatelliteIpv4({"192.168.1.50"});
        CHECK(res.verdict == ResolvedAddressVerdict::AcceptedPrivateIpv4);
        CHECK(res.resolvedIpv4 == "192.168.1.50");
    }
    {
        // Dual-stack mDNS (.local) returns link-local IPv6 alongside private IPv4.
        const auto res = selectResolvedSatelliteIpv4({"fe80::1", "192.168.1.50"});
        CHECK(res.verdict == ResolvedAddressVerdict::AcceptedPrivateIpv4);
        CHECK(res.resolvedIpv4 == "192.168.1.50");
    }
    {
        const auto res = selectResolvedSatelliteIpv4({"10.0.0.8", "172.16.0.9"});
        CHECK(res.verdict == ResolvedAddressVerdict::AcceptedPrivateIpv4);
        CHECK(res.resolvedIpv4 == "10.0.0.8");
    }
    {
        const auto res = selectResolvedSatelliteIpv4({"8.8.8.8"});
        CHECK(res.verdict == ResolvedAddressVerdict::RefusedNonLocalIpv4);
        CHECK(res.resolvedIpv4.empty());
    }
    {
        const auto res = selectResolvedSatelliteIpv4({"8.8.8.8", "192.168.1.50"});
        CHECK(res.verdict == ResolvedAddressVerdict::RefusedNonLocalIpv4);
        CHECK(res.resolvedIpv4.empty());
    }
    {
        const auto res = selectResolvedSatelliteIpv4({"fe80::1", "::1"});
        CHECK(res.verdict == ResolvedAddressVerdict::RefusedIpv6Only);
        CHECK(res.resolvedIpv4.empty());
    }
    {
        // Tailscale MagicDNS (*.ts.net) returns ULA IPv6 alongside RFC 6598 CGNAT IPv4.
        const auto res = selectResolvedSatelliteIpv4({"fd7a:115c:a1e0::1", "100.80.1.2"});
        CHECK(res.verdict == ResolvedAddressVerdict::AcceptedPrivateIpv4);
        CHECK(res.resolvedIpv4 == "100.80.1.2");
    }
    {
        // Boundaries outside 100.64.0.0/10 must still be refused.
        CHECK(selectResolvedSatelliteIpv4({"100.63.255.255"}).verdict ==
              ResolvedAddressVerdict::RefusedNonLocalIpv4);
        CHECK(selectResolvedSatelliteIpv4({"100.128.0.0"}).verdict ==
              ResolvedAddressVerdict::RefusedNonLocalIpv4);
        CHECK(selectResolvedSatelliteIpv4({"100.80.1.2", "8.8.8.8"}).verdict ==
              ResolvedAddressVerdict::RefusedNonLocalIpv4);
    }
}

TEST_CASE("Custom connection parser handles Auto, Satellite, Moonlight, ports, and IPv6 rules",
          "[net][custom-connection][d83]") {
    // Auto routes bare IPv4/hostname and non-Moonlight ports to Satellite.
    {
        const auto p = parseCustomConnection("  192.168.1.50  ");
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Satellite);
        CHECK(p.host == "192.168.1.50");
        CHECK(p.port == 0);
    }
    {
        const auto p = parseCustomConnection("gaming-pc.local:9443");
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Satellite);
        CHECK(p.host == "gaming-pc.local");
        CHECK(p.port == 9443);
    }
    // Auto routes port 47989 and bracketed IPv6 to Moonlight.
    {
        const auto p = parseCustomConnection("192.168.1.50:47989");
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Moonlight);
        CHECK(p.host == "192.168.1.50");
        CHECK(p.port == 47989);
    }
    {
        const auto p = parseCustomConnection("[fd00::10]");
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Moonlight);
        CHECK(p.host == "fd00::10");
        CHECK(p.port == 0);
    }
    {
        const auto p = parseCustomConnection("[fe80::1]:47984");
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Moonlight);
        CHECK(p.host == "fe80::1");
        CHECK(p.port == 47984);
    }

    // Explicit transport picker overrides defaults without touching port.
    {
        const auto p = parseCustomConnection("192.168.1.60", CustomTransport::Moonlight);
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Moonlight);
        CHECK(p.host == "192.168.1.60");
        CHECK(p.port == 0);
    }
    {
        const auto p = parseCustomConnection("192.168.1.60:47989", CustomTransport::Satellite);
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Satellite);
        CHECK(p.host == "192.168.1.60");
        CHECK(p.port == 47989);
    }

    // Rejects invalid inputs cleanly with typed errors.
    CHECK(parseCustomConnection("   ").error == CustomAddressError::Empty);
    CHECK(parseCustomConnection("https://192.168.1.50:9443").error ==
          CustomAddressError::InvalidScheme);
    CHECK(parseCustomConnection("https://192.168.1.50").error == CustomAddressError::InvalidScheme);
    CHECK(parseCustomConnection("http://gaming-pc.ts.net").error ==
          CustomAddressError::InvalidScheme);
    CHECK(parseCustomConnection("https://[fe80::1]:47989", CustomTransport::Moonlight).error ==
          CustomAddressError::InvalidScheme);
    CHECK(parseCustomConnection("dish://custom-connection").error ==
          CustomAddressError::InvalidScheme);
    CHECK(parseCustomConnection("192.168.1.50/api").error == CustomAddressError::InvalidAddress);
    CHECK(parseCustomConnection("user@192.168.1.50").error == CustomAddressError::InvalidAddress);
    CHECK(parseCustomConnection("192.168.1.50?udp=9877").error ==
          CustomAddressError::InvalidAddress);
    CHECK(parseCustomConnection("192.168.1.50 9443").error == CustomAddressError::InvalidAddress);
    CHECK(parseCustomConnection("2001:db8::1").error == CustomAddressError::BareIpv6);
    CHECK(parseCustomConnection("[2001:db8::1]", CustomTransport::Satellite).error ==
          CustomAddressError::SatelliteIpv6);
    CHECK(parseCustomConnection("192.168.1.50:0").error == CustomAddressError::InvalidPort);
    CHECK(parseCustomConnection("192.168.1.50:70000").error == CustomAddressError::InvalidPort);
    CHECK(parseCustomConnection("192.168.1.50:abc").error == CustomAddressError::InvalidPort);
    CHECK(parseCustomConnection("[").error == CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("[]").error == CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("[fd00::1]foo").error == CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("192.168.1.50]").error == CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("[192.168.1.50]:9443").error ==
          CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("[192.168.1.50]").error == CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("[gaming-pc.ts.net]:9443").error ==
          CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("[gaming-pc.ts.net]").error ==
          CustomAddressError::MalformedBrackets);
    CHECK(parseCustomConnection("[fd00:garbage]").error == CustomAddressError::InvalidAddress);

    // ParallelHostProbe timeout budget treats Tailscale CGNAT and IPv6 ULA as local/fast.
    CHECK(dish::source::connection::probeTimeoutMsForAddress(QStringLiteral("100.64.0.1")) == 800);
    CHECK(dish::source::connection::probeTimeoutMsForAddress(QStringLiteral("fd00::1")) == 800);
    CHECK(dish::source::connection::probeTimeoutMsForAddress(QStringLiteral("8.8.8.8")) == 2500);

    // Tailscale IP literals and MagicDNS hostnames parse cleanly for Satellite.
    {
        const auto p = parseCustomConnection("100.80.1.2:9444", CustomTransport::Satellite);
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Satellite);
        CHECK(p.host == "100.80.1.2");
        CHECK(p.port == 9444);
    }
    {
        const auto p = parseCustomConnection("gaming-pc.ts.net");
        CHECK(p.ok);
        CHECK(p.transport == CustomTransport::Satellite);
        CHECK(p.host == "gaming-pc.ts.net");
        CHECK(p.port == 0);
    }

    // Optional UDP streaming port validation (default 9876, range 1..65535).
    {
        int port = 0;
        CHECK(parseOptionalPort("", 9876, port));
        CHECK(port == 9876);
        CHECK(parseOptionalPort("   ", 9876, port));
        CHECK(port == 9876);
        CHECK(parseOptionalPort("1", 9876, port));
        CHECK(port == 1);
        CHECK(parseOptionalPort(" 9900 ", 9876, port));
        CHECK(port == 9900);
        CHECK(parseOptionalPort("65535", 9876, port));
        CHECK(port == 65535);
        CHECK_FALSE(parseOptionalPort("0", 9876, port));
        CHECK_FALSE(parseOptionalPort("65536", 9876, port));
        CHECK_FALSE(parseOptionalPort("-1", 9876, port));
        CHECK_FALSE(parseOptionalPort("abc", 9876, port));
        CHECK_FALSE(parseOptionalPort("100000", 9876, port));
    }
}

TEST_CASE("Linux platform policy separates Flatpak sandbox from native udev and BT settings",
          "[platform][flatpak][d84]") {
    using dish::reducer::BluetoothSettingsRoute;
    using dish::reducer::resolveBluetoothSettingsRoute;
    using dish::reducer::resolveUdevRuleStatus;
    using dish::reducer::shouldProbeHostUdevPaths;
    using dish::reducer::UdevRuleStatus;

    // Flatpak never probes container /etc/udev/rules.d or claims "Not detected".
    CHECK_FALSE(shouldProbeHostUdevPaths(/*runningInFlatpak=*/true));
    CHECK(resolveUdevRuleStatus(/*runningInFlatpak=*/true, /*hostRuleExists=*/false) ==
          UdevRuleStatus::FlatpakHostManaged);
    CHECK(resolveUdevRuleStatus(/*runningInFlatpak=*/true, /*hostRuleExists=*/true) ==
          UdevRuleStatus::FlatpakHostManaged);
    CHECK(resolveBluetoothSettingsRoute(/*runningInFlatpak=*/true) ==
          BluetoothSettingsRoute::FlatpakManualGuidance);

    // Native installs probe host paths dynamically and launch desktop Bluetooth panels.
    CHECK(shouldProbeHostUdevPaths(/*runningInFlatpak=*/false));
    CHECK(resolveUdevRuleStatus(/*runningInFlatpak=*/false, /*hostRuleExists=*/false) ==
          UdevRuleStatus::NotDetected);
    CHECK(resolveUdevRuleStatus(/*runningInFlatpak=*/false, /*hostRuleExists=*/true) ==
          UdevRuleStatus::Installed);
    CHECK(resolveBluetoothSettingsRoute(/*runningInFlatpak=*/false) ==
          BluetoothSettingsRoute::NativeDesktopSettings);
}

TEST_CASE("D-84 Home and Connections CTA visibility and connecting Cancel policy",
          "[ui][connections][home][d84]") {
    using dish::reducer::applyCancelRevertsToStandard;
    using dish::reducer::canCancelConnectingPc;
    using dish::reducer::reduceApply;
    using dish::reducer::showConnectionsEmptyCanvas;
    using dish::reducer::showConnectionsEmptyFoundNote;
    using dish::reducer::showConnectionsTopActionBar;
    using dish::reducer::showHomeCustomConnection;
    using dish::reducer::showHomeManageConnections;
    using dish::reducer::apply_event::Start;

    // Home Single-Route Rule: hide Manage connections while empty, keep Custom connection.
    CHECK_FALSE(showHomeManageConnections(0));
    CHECK(showHomeManageConnections(1));
    CHECK(showHomeCustomConnection(0));
    CHECK_FALSE(showHomeCustomConnection(1));

    // Connections page owns Custom connection + Scan again in one persistent top bar.
    CHECK(showConnectionsTopActionBar());
    CHECK(showConnectionsEmptyCanvas(/*savedCount=*/0, /*foundCount=*/0));
    CHECK_FALSE(showConnectionsEmptyCanvas(/*savedCount=*/1, /*foundCount=*/0));
    CHECK_FALSE(showConnectionsEmptyCanvas(/*savedCount=*/0, /*foundCount=*/1));

    CHECK(showConnectionsEmptyFoundNote(/*savedCount=*/1, /*foundCount=*/0,
                                        /*discoveryLive=*/false));
    CHECK_FALSE(
        showConnectionsEmptyFoundNote(/*savedCount=*/1, /*foundCount=*/0, /*discoveryLive=*/true));
    CHECK_FALSE(
        showConnectionsEmptyFoundNote(/*savedCount=*/0, /*foundCount=*/0, /*discoveryLive=*/false));
    CHECK_FALSE(
        showConnectionsEmptyFoundNote(/*savedCount=*/1, /*foundCount=*/1, /*discoveryLive=*/false));

    // Connecting PCs always expose Cancel.
    CHECK(canCancelConnectingPc(true));
    CHECK_FALSE(canCancelConnectingPc(false));

    // Cancelling during Direct claim reverts to Standard.
    const auto activeDirect = reduceApply(dish::reducer::ApplyState{},
                                          Start{/*needsPathSwitch=*/true, /*wantsDirect=*/true});
    CHECK(applyCancelRevertsToStandard(activeDirect));
}
