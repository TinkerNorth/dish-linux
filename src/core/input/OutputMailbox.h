// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "core/input/UsbOutputReports.h"
#include "core/thread/Seqlock.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <thread>

namespace dish::input {

// What a pad's feedback should be now, the newest value of each kind, and whether its controller
// is there as last told.
// The wide fields first, so the struct packs into five words with no padding.
struct OutputState {
    std::uint16_t strong = 0;
    std::uint16_t weak = 0;
    std::uint16_t durationMs = 0;
    // The trigger motors, which only the SDL path drives.
    std::uint16_t leftTriggerMotor = 0;
    std::uint16_t rightTriggerMotor = 0;
    std::uint16_t triggerRumbleMs = 0;
    bool padLinked = false;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t ledMask = 0;
    std::uint8_t micLedState = 0;
    std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes> leftTrigger{};
    std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes> rightTrigger{};
};

namespace output {
inline constexpr std::uint32_t kRumble = 1U << 0U;
inline constexpr std::uint32_t kLightbar = 1U << 1U;
inline constexpr std::uint32_t kTriggerEffects = 1U << 2U;
inline constexpr std::uint32_t kPlayerLeds = 1U << 3U;
inline constexpr std::uint32_t kMicLed = 1U << 4U;
inline constexpr std::uint32_t kPadLink = 1U << 5U;
inline constexpr std::uint32_t kTriggerRumble = 1U << 6U;
} // namespace output

// One pad's feedback on its way to the thread that drives the pad. A producer (a session's
// receive thread, or the GUI for its own actuation) writes the newest value of a kind inside the
// seqlock and sets the kind's pending bit; the owner takes every pending kind with the newest
// state, so a burst collapses to its last value and nothing queues. Producers take turns on a
// flag held for a few stores; the owner never waits.
class OutputMailbox {
  public:
    struct Taken {
        std::uint32_t kinds = 0;
        OutputState state{};
    };

    void postRumble(std::uint16_t strong, std::uint16_t weak, std::uint16_t durationMs) {
        post(output::kRumble, [&](OutputState& s) {
            s.strong = strong;
            s.weak = weak;
            s.durationMs = durationMs;
        });
    }

    void postLightbar(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        post(output::kLightbar, [&](OutputState& s) {
            s.r = r;
            s.g = g;
            s.b = b;
        });
    }

    void
    postTriggerEffects(const std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes>& left,
                       const std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes>& right) {
        post(output::kTriggerEffects, [&](OutputState& s) {
            s.leftTrigger = left;
            s.rightTrigger = right;
        });
    }

    void postPlayerLeds(std::uint8_t ledMask) {
        post(output::kPlayerLeds, [&](OutputState& s) { s.ledMask = ledMask; });
    }

    void postMicLed(std::uint8_t state) {
        post(output::kMicLed, [&](OutputState& s) { s.micLedState = state; });
    }

    void postTriggerRumble(std::uint16_t left, std::uint16_t right, std::uint16_t durationMs) {
        post(output::kTriggerRumble, [&](OutputState& s) {
            s.leftTriggerMotor = left;
            s.rightTriggerMotor = right;
            s.triggerRumbleMs = durationMs;
        });
    }

    void postPadLink(bool linked) {
        post(output::kPadLink, [&](OutputState& s) { s.padLinked = linked; });
    }

    bool pending() const { return pending_.load(std::memory_order_seq_cst) != 0; }

    // The owner's: forgets what is pending and resets remembered output state, as for a device
    // that is gone.
    void clear() {
        lockWriters();
        seq_.beginWrite();
        state_.store(OutputState{});
        seq_.endWrite();
        pending_.store(0, std::memory_order_seq_cst);
        writer_.store(0, std::memory_order_release);
    }

    // Any thread: stops any running body/trigger motors (and optionally releases stiff triggers)
    // when this pad loses its feedback route or rumble is switched off. Returns true only when
    // something was non-zero and a stop was posted, so idle pads do zero work.
    bool stopMotors(bool releaseTriggers = false) {
        lockWriters();
        OutputState next = state_.load();
        std::uint32_t kinds = 0U;
        if (next.strong != 0U || next.weak != 0U) {
            next.strong = 0U;
            next.weak = 0U;
            next.durationMs = 0U;
            kinds |= output::kRumble;
        }
        if (next.leftTriggerMotor != 0U || next.rightTriggerMotor != 0U) {
            next.leftTriggerMotor = 0U;
            next.rightTriggerMotor = 0U;
            next.triggerRumbleMs = 0U;
            kinds |= output::kTriggerRumble;
        }
        constexpr std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes> kOff{};
        if (releaseTriggers && (next.leftTrigger != kOff || next.rightTrigger != kOff)) {
            next.leftTrigger = kOff;
            next.rightTrigger = kOff;
            kinds |= output::kTriggerEffects;
        }
        if (kinds != 0U) {
            seq_.beginWrite();
            state_.store(next);
            seq_.endWrite();
            pending_.fetch_or(kinds, std::memory_order_seq_cst);
        }
        writer_.store(0, std::memory_order_release);
        return kinds != 0U;
    }

    // The owner's: every kind posted since the last take, with the newest state. Empty when
    // nothing is pending, or when a post is being written, in which case the kinds wait for the
    // next take.
    std::optional<Taken> take() {
        const std::uint32_t kinds = pending_.exchange(0, std::memory_order_acq_rel);
        if (kinds == 0) { return std::nullopt; }
        Taken taken;
        taken.kinds = kinds;
        if (!seq_.read([&] { taken.state = state_.load(); })) {
            pending_.fetch_or(kinds, std::memory_order_seq_cst);
            return std::nullopt;
        }
        return taken;
    }

    // The owner's final pass before closing a pad: takes whatever is still pending and forces any
    // running motors or stiff triggers back to rest, so no motor is left running after close.
    std::optional<Taken> takeLast() {
        lockWriters();
        std::uint32_t kinds = pending_.exchange(0, std::memory_order_seq_cst);
        OutputState next = state_.load();
        const bool bodyRunning = next.strong != 0U || next.weak != 0U;
        const bool triggersRunning = next.leftTriggerMotor != 0U || next.rightTriggerMotor != 0U;
        constexpr std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes> kOff{};
        const bool triggersStiff = next.leftTrigger != kOff || next.rightTrigger != kOff;
        if (bodyRunning || (kinds & output::kRumble) != 0U) {
            next.strong = 0U;
            next.weak = 0U;
            next.durationMs = 0U;
            kinds |= output::kRumble;
        }
        if (triggersRunning || (kinds & output::kTriggerRumble) != 0U) {
            next.leftTriggerMotor = 0U;
            next.rightTriggerMotor = 0U;
            next.triggerRumbleMs = 0U;
            kinds |= output::kTriggerRumble;
        }
        if (triggersStiff || (kinds & output::kTriggerEffects) != 0U) {
            next.leftTrigger = kOff;
            next.rightTrigger = kOff;
            kinds |= output::kTriggerEffects;
        }
        if (kinds != 0U) {
            seq_.beginWrite();
            state_.store(next);
            seq_.endWrite();
        }
        writer_.store(0, std::memory_order_release);
        if (kinds == 0U) { return std::nullopt; }
        return Taken{kinds, next};
    }

  private:
    void lockWriters() {
        std::uint32_t free = 0;
        while (!writer_.compare_exchange_weak(free, 1, std::memory_order_acquire,
                                              std::memory_order_relaxed)) {
            free = 0;
            std::this_thread::yield();
        }
    }

    template <typename Edit> void post(std::uint32_t kind, Edit&& edit) {
        lockWriters();
        OutputState next = state_.load();
        edit(next);
        seq_.beginWrite();
        state_.store(next);
        seq_.endWrite();
        pending_.fetch_or(kind, std::memory_order_seq_cst);
        writer_.store(0, std::memory_order_release);
    }

    std::atomic<std::uint32_t> writer_{0};
    thread::Seqlock seq_;
    thread::AtomicWords<OutputState> state_;
    std::atomic<std::uint32_t> pending_{0};
};

} // namespace dish::input
