// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "source/moonlight/MoonlightControlStream.h"

#include <cstddef>
#include <cstdint>

namespace dish::source::moon {

// Test-only friend seam for MoonlightControlStream, matching SatelliteClientTestAccess.
class MoonlightControlStreamTestAccess {
  public:
    using FlushHookFn = void (*)(void*) noexcept;

    static void setFlushHook(MoonlightControlStream& stream, FlushHookFn hook, void* ctx) noexcept {
        stream.flushHook_ = hook;
        stream.flushHookCtx_ = ctx;
    }

    static std::uint32_t currentSession(const MoonlightControlStream& stream) noexcept {
        return stream.session_.load(std::memory_order_acquire);
    }

    static bool cipherHasKey(const MoonlightControlStream& stream) noexcept {
        return stream.cipher_.hasKey();
    }

    // Places a CONTROLLER_MULTI command straight into the ring with an explicit session tag
    // without taking the turn: reproduces a producer stalled between reading session_ and calling
    // leave() across stop() -> start().
    static bool leaveMultiInRing(MoonlightControlStream& stream, std::uint32_t session,
                                 std::uint8_t controllerNumber, std::uint16_t activeMask,
                                 std::int16_t rx) noexcept {
        MoonlightControlStream::OutboundCmd cmd;
        cmd.kind = MoonlightControlStream::CmdKind::Multi;
        cmd.controllerNumber = controllerNumber;
        cmd.activeMask = activeMask;
        cmd.rx = rx;
        return stream.leaveWithSession(session, cmd);
    }
};

} // namespace dish::source::moon
