// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Turns an HTTP status plus the protocol-relevant body fields into a decision the
// session FSM acts on. The single encoding of the contract's error model.

#pragma once

#include <cstdint>
#include <string>

namespace dish::reducer {

// Why the transport failed, when it failed before any HTTP status existed.
// `classifyRest` still folds every one of these into RestVerdict::Unreachable —
// the retry decision is deliberately unchanged — but the cause survives so the
// UI can say which of "that machine is off" and "Dish is not running on it" it
// is looking at, and so the log stops being a wall of identical lines.
enum class TransportFailure : std::uint8_t {
    None,        // the transport produced a response, whatever its status
    Unreachable, // no route, DNS failure, host down
    Refused,     // the host answered and closed the port: nothing listening
    TimedOut,    // the host swallowed the SYN, or stalled mid-request
    Tls,         // handshake failed for a reason that is NOT the TOFU pin
    Aborted,     // we hung up: pin mismatch, shutdown, or a superseded attempt
    Other,       // classified so the switch stays total; treated as Unreachable
};

// A cause worth telling the user about once, rather than every backoff tick.
// Refused and Unreachable are the ordinary "satellite is off" pair and repeat
// forever; the rest are unusual enough that each occurrence is worth a line.
inline bool transportFailureIsRoutine(TransportFailure f) {
    return f == TransportFailure::Unreachable || f == TransportFailure::Refused;
}

enum class RestVerdict : std::uint8_t {
    Ok,              // 2xx with the fields we need
    Unauthorized,    // 401 NOT_PAIRED|BAD_PROOF; terminal, drop key and re-pair
    VersionMismatch, // 409; terminal, client/server protocol skew
    ShuttingDown,    // 503
    Unreachable,     // transport failure or empty body
    ServerError,     // any other non-2xx with a body
    IdentityChanged, // TOFU pin mismatch; terminal, forget and pair again
};

inline bool restVerdictTerminal(RestVerdict v) {
    return v == RestVerdict::Unauthorized || v == RestVerdict::VersionMismatch ||
           v == RestVerdict::IdentityChanged;
}

inline bool restVerdictRetryable(RestVerdict v) {
    return v == RestVerdict::Unreachable || v == RestVerdict::ShuttingDown ||
           v == RestVerdict::ServerError;
}

// A status of 0 is the gateway's sentinel for "the transport never produced a
// response".
struct RestReply {
    int status = 0;
    bool bodyParsed = false;
    std::string code; // NOT_PAIRED | BAD_PROOF on a 401, else empty
    // The TOFU gate aborted the handshake over a CHANGED cert, so the reply also
    // arrives statusless. Carried separately because retrying cannot fix it.
    bool pinMismatch = false;
    // Only meaningful when status == 0. Diagnostic: never an input to the
    // verdict, so adding a cause can never change a retry decision.
    TransportFailure failure = TransportFailure::None;
};

inline RestVerdict classifyRest(const RestReply& r) {
    if (r.pinMismatch) { return RestVerdict::IdentityChanged; }
    if (r.status == 0 || !r.bodyParsed) { return RestVerdict::Unreachable; }
    if (r.status >= 200 && r.status <= 299) { return RestVerdict::Ok; }
    if (r.status == 401) { return RestVerdict::Unauthorized; }
    if (r.status == 409) { return RestVerdict::VersionMismatch; }
    if (r.status == 503) { return RestVerdict::ShuttingDown; }
    return RestVerdict::ServerError;
}

// ── Pairing classification ──────────────────────────────────────────────────
// POST /api/pair always answers 200 on the PIN paths, so the dish classifies on
// the body's ok/pending fields rather than the HTTP status.

enum class PairVerdict : std::uint8_t {
    Success,             // ok with a sharedKey: adopt it and open the session
    Pending,             // Path B {ok:false, pending:true}: poll /api/pair/status
    AuthRequired,        // reachable but no key: first-time pair, or it forgot us
    PairingWindowClosed, // 403 / error=="pairingWindowClosed": Pair a device window closed on PC
    RateLimited,         // 429 / error=="rateLimited"|"pinBurned": too many attempts
    VersionMismatch,     // 409
    Unreachable,         // transport failure or empty body
    IdentityChanged,     // TOFU pin mismatch; terminal, forget and pair again
};

struct PairReply {
    int status = 0;
    bool bodyParsed = false;
    bool ok = false;
    bool pending = false;
    bool hasSharedKey = false; // sharedKey present AND non-empty
    bool pinMismatch = false;  // see RestReply::pinMismatch
    std::string error;         // wire error token: "pairingWindowClosed"|"rateLimited"|"pinBurned"
    bool pinBurned = false;
};

inline PairVerdict classifyPair(const PairReply& r) {
    // Ahead of the status ladder: the abort means no PIN or proof ever transited,
    // so nothing below it can be trusted to describe the peer.
    if (r.pinMismatch) { return PairVerdict::IdentityChanged; }
    if (r.status == 409) { return PairVerdict::VersionMismatch; }
    if (r.status == 0 || !r.bodyParsed) { return PairVerdict::Unreachable; }
    if (r.status == 403 || r.error == "pairingWindowClosed") {
        return PairVerdict::PairingWindowClosed;
    }
    if (r.status == 429 || r.pinBurned || r.error == "rateLimited" || r.error == "pinBurned") {
        return PairVerdict::RateLimited;
    }
    if (r.ok && r.hasSharedKey) { return PairVerdict::Success; }
    if (r.pending) { return PairVerdict::Pending; }
    // A server answering ok=true with no key lands here too: caching an empty key
    // would break every subsequent reconnect.
    return PairVerdict::AuthRequired;
}

// ── Path-B approval status (GET /api/pair/status) ────────────────────────────
// There is no wire "denied": an operator deny erases the pending row server-side,
// so the client polls straight to "none". That is terminal exactly when a
// "pending" was seen first; before that, "none" tolerates the POST-to-first-poll
// race. "denied" is still mapped for satellites predating the change.
enum class ApprovalVerdict : std::uint8_t {
    Approved,
    Pending,
    Declined,
    PairingWindowClosed,
    RateLimited,
    Unreachable,
};

struct ApprovalReply {
    int status = 0;
    bool bodyParsed = false;
    std::string statusStr; // "approved"|"pending"|"none" ("denied" legacy)
    bool hasSharedKey = false;
    std::string error; // "pairingWindowClosed" | "rateLimited" | "pinBurned"
    bool pinBurned = false;
};

// `sawPending` is whether any poll in THIS attempt observed "pending"; the caller
// tracks it so this stays a function.
inline ApprovalVerdict classifyApproval(const ApprovalReply& r, bool sawPending = false) {
    if (r.status == 0 || !r.bodyParsed) { return ApprovalVerdict::Unreachable; }
    if (r.status == 403 || r.error == "pairingWindowClosed") {
        return ApprovalVerdict::PairingWindowClosed;
    }
    if (r.status == 429 || r.pinBurned || r.error == "rateLimited" || r.error == "pinBurned") {
        return ApprovalVerdict::RateLimited;
    }
    if (r.statusStr == "approved" && r.hasSharedKey) { return ApprovalVerdict::Approved; }
    if (r.statusStr == "denied") { return ApprovalVerdict::Declined; }
    // A "none" after a pending means the deny erased the row. Terminal for this
    // attempt; polling on would burn the whole budget.
    if (r.statusStr == "none" && sawPending) { return ApprovalVerdict::Declined; }
    return ApprovalVerdict::Pending;
}

} // namespace dish::reducer
