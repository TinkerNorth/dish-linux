// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Render-key -> QML token-string mappers. One switch per enum, shared by every
// surface that vends these tokens, so the vocabulary cannot drift; QML
// localizes and colours FROM the tokens and never re-derives them.

#pragma once

#include "core/reducer/ApplyBindingMachine.h"
#include "core/reducer/ConnectionRows.h"
#include "core/reducer/DirectClaimFailure.h"
#include "core/reducer/LinkTier.h"
#include "core/reducer/MicIndicatorState.h"
#include "core/reducer/PathChoice.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/SatelliteLinkState.h"
#include "core/reducer/SessionDiagnostics.h"

#include <QString>

namespace dish::qml::tokens {

inline QString applyFailureToken(const reducer::ApplyFailure failure) {
    switch (failure) {
    case reducer::ApplyFailure::SlotGone:
        return QStringLiteral("slotGone");
    case reducer::ApplyFailure::HostUnreachable:
    case reducer::ApplyFailure::PathClaimTimeout:
        return QStringLiteral("hostUnreachable");
    case reducer::ApplyFailure::BindRejected:
        return QStringLiteral("bindRejected");
    case reducer::ApplyFailure::BackendUnavailable:
        return QStringLiteral("backendUnavailable");
    case reducer::ApplyFailure::ReplugFailed:
        return QStringLiteral("replugFailed");
    case reducer::ApplyFailure::NoSlots:
        return QStringLiteral("busy");
    case reducer::ApplyFailure::Cancelled:
        return QStringLiteral("cancelled");
    }
    return {};
}

inline QString bindingFailureToken(const std::optional<std::uint8_t> result) {
    const auto reason = reducer::bindingFailure(result);
    return reason ? applyFailureToken(*reason) : QString();
}

inline QString linkStateToken(reducer::UiLinkState s) {
    switch (s) {
    case reducer::UiLinkState::Found:
        return QStringLiteral("found");
    case reducer::UiLinkState::Stale:
        return QStringLiteral("stale");
    case reducer::UiLinkState::Saved:
        return QStringLiteral("saved");
    case reducer::UiLinkState::Ready:
        return QStringLiteral("ready");
    case reducer::UiLinkState::Connecting:
        return QStringLiteral("connecting");
    case reducer::UiLinkState::Connected:
        return QStringLiteral("connected");
    case reducer::UiLinkState::Unstable:
        return QStringLiteral("unstable");
    }
    return {};
}

inline QString satelliteTrustToken(reducer::SatelliteTrust t) {
    switch (t) {
    case reducer::SatelliteTrust::NotPaired:
        return QStringLiteral("notPaired");
    case reducer::SatelliteTrust::Paired:
        return QStringLiteral("paired");
    case reducer::SatelliteTrust::Refused:
        return QStringLiteral("refused");
    }
    return {};
}

inline QString chipToken(reducer::StatusChipKey c) {
    switch (c) {
    case reducer::StatusChipKey::Found:
        return QStringLiteral("found");
    case reducer::StatusChipKey::NeedsPairing:
        return QStringLiteral("needsPairing");
    case reducer::StatusChipKey::Offline:
        return QStringLiteral("offline");
    case reducer::StatusChipKey::Ready:
        return QStringLiteral("ready");
    case reducer::StatusChipKey::Connecting:
        return QStringLiteral("connecting");
    case reducer::StatusChipKey::Online:
        return QStringLiteral("online");
    case reducer::StatusChipKey::Unstable:
        return QStringLiteral("unstable");
    case reducer::StatusChipKey::DriverUnavailable:
        return QStringLiteral("driverUnavailable");
    }
    return {};
}

inline QString dotToken(reducer::DotColor d) {
    switch (d) {
    case reducer::DotColor::Success:
        return QStringLiteral("success");
    case reducer::DotColor::Primary:
        return QStringLiteral("primary");
    case reducer::DotColor::Warning:
        return QStringLiteral("warning");
    case reducer::DotColor::Muted:
        return QStringLiteral("muted");
    }
    return {};
}

inline QString glyphToken(reducer::ConnectionGlyph g) {
    switch (g) {
    case reducer::ConnectionGlyph::SatelliteBase:
        return QStringLiteral("satelliteBase");
    case reducer::ConnectionGlyph::SatelliteConnected:
        return QStringLiteral("satelliteConnected");
    case reducer::ConnectionGlyph::SatelliteOff:
        return QStringLiteral("satelliteOff");
    }
    return {};
}

inline QString tierToken(reducer::LinkTier t) {
    switch (t) {
    case reducer::LinkTier::Fastest:
        return QStringLiteral("fastest");
    case reducer::LinkTier::Fast:
        return QStringLiteral("fast");
    case reducer::LinkTier::Basic:
        return QStringLiteral("basic");
    }
    return {};
}

// "unknown" and "current" both render as no chip; they are distinct tokens so
// a test can tell "never negotiated" from "negotiated and fine".
inline QString compatToken(reducer::ProtocolCompat c) {
    switch (c) {
    case reducer::ProtocolCompat::Unknown:
        return QStringLiteral("unknown");
    case reducer::ProtocolCompat::Current:
        return QStringLiteral("current");
    case reducer::ProtocolCompat::SatelliteUpdateAvailable:
        return QStringLiteral("satelliteUpdateAvailable");
    case reducer::ProtocolCompat::SatelliteUpdateRequired:
        return QStringLiteral("satelliteUpdateRequired");
    case reducer::ProtocolCompat::DishUpdateRequired:
        return QStringLiteral("dishUpdateRequired");
    }
    return {};
}

// Only two strings appear: the value is always the FSM's RESOLVED choice.
// "auto" is an input to setSlotPath, never a reflected desired path. The slot
// card and the capability rows of a diagnosed binding read the same one.
inline QString desiredPathToken(reducer::PathChoice choice) {
    switch (choice) {
    case reducer::PathChoice::Direct:
        return QStringLiteral("direct");
    case reducer::PathChoice::Standard:
        return QStringLiteral("standard");
    }
    return {};
}

// "vvvv:pppp" for a pad whose transport reported its USB identity, empty otherwise.
inline QString usbIdToken(int vendorId, int productId) {
    if (vendorId == 0 && productId == 0) { return {}; }
    return QStringLiteral("%1:%2")
        .arg(vendorId, 4, 16, QLatin1Char('0'))
        .arg(productId, 4, 16, QLatin1Char('0'));
}

// Why a Direct claim did not complete. The slot card and the diagnostics log
// name the same failures, so they read the one switch.
inline QString directFailureToken(reducer::DirectClaimFailure f) {
    switch (f) {
    case reducer::DirectClaimFailure::PermissionDenied:
        return QStringLiteral("permissionDenied");
    case reducer::DirectClaimFailure::Busy:
        return QStringLiteral("busy");
    case reducer::DirectClaimFailure::InitFailed:
        return QStringLiteral("initFailed");
    case reducer::DirectClaimFailure::Dropped:
        return QStringLiteral("dropped");
    }
    return {};
}

inline QString micIndicatorToken(reducer::MicIndicatorState s) {
    switch (s) {
    case reducer::MicIndicatorState::Hidden:
        return QStringLiteral("hidden");
    case reducer::MicIndicatorState::Live:
        return QStringLiteral("live");
    case reducer::MicIndicatorState::Muted:
        return QStringLiteral("muted");
    }
    return {};
}

inline QString hostBackendToken(reducer::HostBackend backend) {
    switch (backend) {
    case reducer::HostBackend::Unknown:
        return QStringLiteral("unknown");
    case reducer::HostBackend::Available:
        return QStringLiteral("available");
    case reducer::HostBackend::Idle:
        return QStringLiteral("idle");
    case reducer::HostBackend::Unavailable:
        return QStringLiteral("unavailable");
    }
    return {};
}

} // namespace dish::qml::tokens
