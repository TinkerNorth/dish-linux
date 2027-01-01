// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "Network/SatelliteClient.h"

#include <cstdint>

namespace dish::net {

// The one definition of the test-only friend seam declared in SatelliteClient.h,
// shared by every test TU that needs it (ODR).
class SatelliteClientTestAccess {
  public:
    // Parks the send counter so nonce exhaustion is reachable without 2^64 sends.
    // `next` is the value the next datagram takes.
    static void seedSendCounter(SatelliteClient& client, std::uint64_t next) {
        client.sender_.nextCounter_.store(next, std::memory_order_relaxed);
    }

    // Parks the missed-ack count where heartbeats the satellite never answered would leave it.
    static void seedMissedAcks(SatelliteClient& client, int missed) {
        client.missedAcks_.store(missed, std::memory_order_relaxed);
    }

    // Drives the receive dispatch with a fully framed datagram, so the wire
    // tests exercise decrypt + replay-guard + dispatch without a socket.
    static void processIncoming(SatelliteClient& client, const std::uint8_t* buf, std::size_t n) {
        client.processIncoming(buf, n);
    }

    // Direct line to the send framing, for the payload-ceiling tests: the
    // public senders each guard their own payloads before this, so the generic
    // ceiling would otherwise be unreachable at its exact boundary.
    static bool sendEncrypted(SatelliteClient& client, std::uint16_t msgType,
                              const std::uint8_t* payload, std::size_t len) {
        return client.sendEncrypted(msgType, payload, len);
    }

    // Stamps an in-flight heartbeat ping the way the heartbeat thread does, so
    // an ack fed through processIncoming lands a round trip in the window.
    static void armPing(SatelliteClient& client, std::int64_t sentUs) {
        client.pingSentUs_.store(sentUs, std::memory_order_relaxed);
    }

    // Places a framed datagram directly into the sender's ring without taking the turn:
    // deterministically reproduces the race window where producers finished leave() (or passed
    // open_.load() before close()) and were preempted before takeTurn().
    static bool leaveInRing(SatelliteSender& sender, std::uint32_t session, std::uint16_t msgType,
                            const std::uint8_t* body, std::size_t bodySize) {
        return sender.writeToRing(session, msgType, nullptr, 0, body, bodySize);
    }

    // Inspects whether any leftover token remains on the handover semaphore after close().
    static bool tryAcquireHandover(SatelliteSender& sender) {
        return sender.handedOver_.try_acquire();
    }

    // Inspects whether an oversize refusal has already been logged in the current session.
    static bool oversizeLogged(const SatelliteSender& sender) {
        return sender.oversizeLogged_.load(std::memory_order_relaxed);
    }
};

} // namespace dish::net
