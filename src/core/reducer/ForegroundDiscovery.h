// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure continuous foreground LAN discovery policy, host-diff equivalence, and
// loader state rules (D-83). Qt-free so the scheduler and view-model gating are
// deterministic and testable in plain C++20.

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dish::reducer {

// Periodic sweep cadence while continuous foreground discovery is active.
inline constexpr int kForegroundDiscoveryIntervalMs = 12'000;

struct DiscoveryPolicyInput {
    bool started = false;
    bool windowVisible = true;
    bool sleeping = false;
    bool streamingActive = false;
    bool onDiscoverySurface = false;
    bool localNetworkPermitted = true;

    bool operator==(const DiscoveryPolicyInput& o) const = default;
};

enum class DiscoveryTransition : std::uint8_t { NoOp, StartOrResume, Pause };

struct DiscoveryGateReduction {
    bool nextActive = false;
    DiscoveryTransition transition = DiscoveryTransition::NoOp;

    bool operator==(const DiscoveryGateReduction& o) const = default;
};

// Foreground discovery runs for both Satellite and Moonlight whenever the app
// has started, LAN browsing is permitted, the window is visible, the system is
// awake, and either no controller streaming session is active or the person is
// explicitly on Connections or Setup Stage 2 (Destination).
inline bool shouldRunContinuousDiscovery(const DiscoveryPolicyInput& in) {
    return in.started && in.localNetworkPermitted && in.windowVisible && !in.sleeping &&
           (!in.streamingActive || in.onDiscoverySurface);
}

inline DiscoveryGateReduction reduceDiscoveryGate(bool currentlyActive,
                                                  const DiscoveryPolicyInput& in) {
    const bool next = shouldRunContinuousDiscovery(in);
    if (!currentlyActive && next) {
        return DiscoveryGateReduction{true, DiscoveryTransition::StartOrResume};
    }
    if (currentlyActive && !next) {
        return DiscoveryGateReduction{false, DiscoveryTransition::Pause};
    }
    return DiscoveryGateReduction{next, DiscoveryTransition::NoOp};
}

// Canonical host identity + reachability + trust fingerprint used to diff
// discovery sweeps (D-82 / D-83.1) so idle sweeps emit zero UI churn.
struct DiscoveredHostSignature {
    std::string id;
    std::string name;
    std::string address;
    int port = 0;
    bool reachable = true;
    bool paired = false;
    int trustRank = 0;

    bool operator==(const DiscoveredHostSignature& o) const = default;
};

inline bool discoveredHostListsEqual(std::vector<DiscoveredHostSignature> a,
                                     std::vector<DiscoveredHostSignature> b) {
    if (a.size() != b.size()) { return false; }
    auto key = [](const DiscoveredHostSignature& s) {
        return std::tie(s.id, s.address, s.port, s.name, s.reachable, s.paired, s.trustRank);
    };
    std::sort(a.begin(), a.end(), [&](const auto& x, const auto& y) { return key(x) < key(y); });
    std::sort(b.begin(), b.end(), [&](const auto& x, const auto& y) { return key(x) < key(y); });
    return a == b;
}

// Consecutive missed sweeps before an offline unpaired discovered host is pruned.
inline constexpr int kDiscoveryPruneMissLimit = 2;

// Advances missed-sweep counters for tracked discovered hosts.
// Any host present in `seenIds` or `pinnedIds` resets its miss counter to 0;
// missing unpinned hosts increment their miss counter and are erased + returned
// once they reach `missLimit` consecutive missed sweeps.
inline std::vector<std::string>
advanceDiscoveryGrace(std::unordered_map<std::string, int>& missesById,
                      const std::vector<std::string>& seenIds,
                      const std::unordered_set<std::string>& pinnedIds,
                      int missLimit = kDiscoveryPruneMissLimit) {
    std::unordered_set<std::string> seen(seenIds.begin(), seenIds.end());
    std::vector<std::string> pruned;
    for (auto it = missesById.begin(); it != missesById.end();) {
        if (seen.contains(it->first) || pinnedIds.contains(it->first)) {
            it->second = 0;
            ++it;
            continue;
        }
        ++it->second;
        if (it->second >= missLimit) {
            pruned.push_back(it->first);
            it = missesById.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& id : seenIds) {
        if (!id.empty()) { missesById[id] = 0; }
    }
    return pruned;
}

// Inputs driving Home and Connections indeterminate loader visibility (D-83.3).
struct DiscoveryUiStateInput {
    int totalPcCount = 0;
    int foundSatelliteCount = 0;
    bool discoveryActive = false;
    bool satelliteScanning = false;
    bool moonlightScanning = false;
    bool localNetworkPermitted = true;

    bool operator==(const DiscoveryUiStateInput& o) const = default;
};

inline bool showHomeEmptyLoader(const DiscoveryUiStateInput& in) {
    return in.localNetworkPermitted && in.totalPcCount == 0 && in.foundSatelliteCount == 0 &&
           in.discoveryActive;
}

inline bool showConnectionsEmptyLoader(const DiscoveryUiStateInput& in) {
    return in.localNetworkPermitted && in.totalPcCount == 0 && in.foundSatelliteCount == 0 &&
           (in.discoveryActive || in.satelliteScanning || in.moonlightScanning);
}

inline bool showConnectionsFoundSearching(const DiscoveryUiStateInput& in) {
    return in.localNetworkPermitted && (in.totalPcCount > 0 || in.foundSatelliteCount > 0) &&
           (in.discoveryActive || in.satelliteScanning || in.moonlightScanning);
}

// Home screen Single-Route Rule (D-84.3): hide Manage connections while empty,
// and keep Custom connection beside/below the empty PcCard.
inline bool showHomeManageConnections(int totalPcCount) { return totalPcCount > 0; }

inline bool showHomeCustomConnection(int totalPcCount) { return totalPcCount == 0; }

// Connections screen card boundary rules (D-84.4): single top page action bar
// across all states, unboxed zero-state canvas when empty, and quiet unboxed note
// when populated with zero new PCs and scanning is idle.
inline bool showConnectionsTopActionBar() { return true; }

inline bool showConnectionsEmptyCanvas(int savedCount, int foundCount) {
    return savedCount == 0 && foundCount == 0;
}

inline bool showConnectionsEmptyFoundNote(int savedCount, int foundCount, bool discoveryLive) {
    return savedCount > 0 && foundCount == 0 && !discoveryLive;
}

// Connecting destinations always expose an enabled Cancel CTA (D-84.1).
inline bool canCancelConnectingPc(bool connecting) { return connecting; }

} // namespace dish::reducer
