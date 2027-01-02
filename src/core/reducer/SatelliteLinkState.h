// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Session presence and trust to the UI LinkState chip a connection row renders.
// Owned here rather than in a composer so the dashboard and the connections
// screen agree by construction. Emits an enum, never localized text.

#pragma once

#include <cstdint>

namespace dish::reducer {

// Mirrors dish::net::SessionState's live/linking presence, restated here so
// this header needs no Qt or Network dependency. The manager maps its enum on
// at the call boundary.
//   Idle      no live session, paired or not
//   Linking   session PUT / auth handshake in flight
//   Live      UDP socket open, heartbeat acks flowing
//   Faltering live, missing heartbeats, still below the death threshold
enum class SessionPresence : std::uint8_t { Idle, Linking, Live, Faltering };

// What the two are to each other.
//   NotPaired this device holds no key of the satellite's. Nobody refused it:
//             they never paired, or the key did not come along with the rest
//             (a backup, a different keyring, or a config copy).
//   Paired    it holds one, and nobody has refused it.
//   Refused   the satellite answered NOT_PAIRED or BAD_PROOF to it, or closed
//             the session as unpaired. The key is gone, and only a new pairing
//             changes this.
enum class SatelliteTrust : std::uint8_t { NotPaired, Paired, Refused };

// The UI turns this into a localized chip; dish::models::LinkState is another name for it.
enum class UiLinkState : std::uint8_t {
    Found,
    Stale,
    Saved,
    Ready,
    Connecting,
    Connected,
    Unstable
};

// `isSeen`: the satellite answered the last scan. A session that is up or
// coming up outranks the rest. "Needs pairing" (Stale) is for a satellite that
// refused this device and for no other.
constexpr UiLinkState satelliteLinkState(SessionPresence presence, SatelliteTrust trust,
                                         bool isSeen) {
    switch (presence) {
    case SessionPresence::Live:
        return UiLinkState::Connected;
    case SessionPresence::Linking:
        return UiLinkState::Connecting;
    case SessionPresence::Faltering:
        return UiLinkState::Unstable;
    case SessionPresence::Idle:
        break;
    }
    if (trust == SatelliteTrust::Refused) { return UiLinkState::Stale; }
    if (!isSeen) { return UiLinkState::Saved; }
    return trust == SatelliteTrust::Paired ? UiLinkState::Ready : UiLinkState::Found;
}

} // namespace dish::reducer
