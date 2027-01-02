// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Models/Models.h"
#include "Network/ConnectionStore.h"
#include "Util/LocalizedCopy.h"
#include "core/reducer/ForegroundDiscovery.h"
#include "core/reducer/ProtocolNegotiation.h"
#include "core/reducer/Reconcile.h"
#include "core/reducer/RestOutcome.h"

#include <QLoggingCategory>
#include <QString>

#include <cstdint>
#include <vector>

namespace dish::net {

Q_DECLARE_LOGGING_CATEGORY(lcNet)

inline std::vector<reducer::DesiredSlot>
descriptorsToDesired(const QList<models::ControllerDescriptor>& descriptors) {
    std::vector<reducer::DesiredSlot> out;
    out.reserve(static_cast<std::size_t>(descriptors.size()));
    for (const auto& d : descriptors) {
        out.push_back({static_cast<std::uint8_t>(d.ctrlIdx), d.type});
    }
    return out;
}

inline reducer::RestReply restReplyOf(const models::SessionResponse& resp, bool pinMismatch) {
    reducer::RestReply rr;
    rr.status = resp.httpStatus;
    rr.bodyParsed = resp.reachable;
    rr.code = resp.code.value_or(QString()).toStdString();
    rr.pinMismatch = pinMismatch;
    rr.failure = resp.failure;
    return rr;
}

inline QString unreachableMsg() {
    return util::localizedCopy(util::CopyKey::WifiServerUnreachable);
}

inline const char* failureName(reducer::TransportFailure failure) {
    switch (failure) {
    case reducer::TransportFailure::None:
        return "none";
    case reducer::TransportFailure::Unreachable:
        return "unreachable";
    case reducer::TransportFailure::Refused:
        return "connection refused";
    case reducer::TransportFailure::TimedOut:
        return "timed out";
    case reducer::TransportFailure::Tls:
        return "TLS failure";
    case reducer::TransportFailure::Aborted:
        return "aborted";
    case reducer::TransportFailure::Other:
        return "other";
    }
    return "other";
}

inline QString unreachableMsgFor(reducer::TransportFailure failure) {
    switch (failure) {
    case reducer::TransportFailure::Refused:
        return util::localizedCopy(util::CopyKey::WifiConnectionRefused);
    case reducer::TransportFailure::TimedOut:
        return util::localizedCopy(util::CopyKey::WifiTimedOut);
    case reducer::TransportFailure::Tls:
        return util::localizedCopy(util::CopyKey::WifiTlsFailed);
    case reducer::TransportFailure::None:
    case reducer::TransportFailure::Unreachable:
    case reducer::TransportFailure::Aborted:
    case reducer::TransportFailure::Other:
        break;
    }
    return unreachableMsg();
}

inline QString linkFailedMsg() { return util::localizedCopy(util::CopyKey::WifiLinkFailed); }
inline QString ipv6Msg() { return util::localizedCopy(util::CopyKey::WifiIpv6Unsupported); }
inline QString rePairMsg() { return util::localizedCopy(util::CopyKey::WifiRePairNeeded); }
inline QString versionMsg() { return util::localizedCopy(util::CopyKey::WifiProtocolMismatch); }

inline QString versionMsgFor(reducer::ProtocolVerdict verdict) {
    switch (verdict) {
    case reducer::ProtocolVerdict::UpdateDish:
        return util::localizedCopy(util::CopyKey::WifiUpdateDish);
    case reducer::ProtocolVerdict::UpdateSatellite:
        return util::localizedCopy(util::CopyKey::WifiUpdateSatellite);
    case reducer::ProtocolVerdict::Settled:
    case reducer::ProtocolVerdict::RetryLower:
    case reducer::ProtocolVerdict::Unusable:
        break;
    }
    return versionMsg();
}

inline QString identityChangedMsg() {
    return util::localizedCopy(util::CopyKey::WifiIdentityChanged);
}
inline QString wrongPinMsg() { return util::localizedCopy(util::CopyKey::WifiWrongPin); }
inline QString pairPendingMsg() { return util::localizedCopy(util::CopyKey::WifiPairPending); }
inline QString installIdentityResetIncompleteMsg() {
    return util::localizedCopy(util::CopyKey::InstallIdentityResetIncomplete);
}
inline QString reverseDeclinedMsg() {
    return util::localizedCopy(util::CopyKey::WifiReverseDeclined);
}
inline QString reverseTimedOutMsg() {
    return util::localizedCopy(util::CopyKey::WifiReverseTimedOut);
}
inline QString reverseWindowClosedMsg() {
    return util::localizedCopy(util::CopyKey::WifiReverseWindowClosed);
}
inline QString reverseRateLimitedMsg(int retryAfterSec) {
    if (retryAfterSec > 0) {
        return util::localizedCopy(util::CopyKey::WifiReverseRateLimitedSec,
                                   QString::number(retryAfterSec));
    }
    return util::localizedCopy(util::CopyKey::WifiReverseRateLimitedGeneric);
}

inline constexpr int kReversePollIntervalMs = 1000;
inline constexpr std::int64_t kReverseDeadlineMs = 120'000;

inline std::vector<reducer::DiscoveredHostSignature>
satelliteSignatures(const QList<models::DiscoveredServer>& servers, const ConnectionStore& store) {
    std::vector<reducer::DiscoveredHostSignature> out;
    out.reserve(static_cast<std::size_t>(servers.size()));
    for (const auto& s : servers) {
        const bool paired = store.sharedKey(s.id()).has_value();
        out.push_back(reducer::DiscoveredHostSignature{
            s.id().toStdString(),
            s.name.toStdString(),
            s.ip.toStdString(),
            s.udpPort,
            true,
            paired,
            paired ? 2 : 0,
        });
    }
    return out;
}

} // namespace dish::net
