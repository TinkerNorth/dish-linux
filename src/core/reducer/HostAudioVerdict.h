// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The host's controller-audio verdict, folded from GET /api/server/capabilities.
// Pure Qt-free C++20; Models/CatalogAdapters.h provides the CapabilitiesDto bridge.

#pragma once

namespace dish::reducer {

// The facts the fold reads, lifted out of the DTO so the rule is testable as a
// truth table rather than through JSON.
struct HostAudioFacts {
    // The top-level `controllerAudio` block. ABSENT is unknown, not off.
    bool blockPresent = false;
    bool enabled = false;
    bool mic = false;
    bool speaker = false;
    // Protocol 3. Absent on an older block reads false.
    bool hapticAudio = false;
    // The fallback: any backends[] entry that is available AND carries audio.
    bool anyBackendAudio = false;
};

struct HostAudioVerdict {
    bool mic = false;
    bool speaker = false;
    bool hapticAudio = false;
};

inline HostAudioVerdict resolveHostControllerAudio(const HostAudioFacts& f) {
    if (f.blockPresent) {
        return {f.enabled && f.mic, f.enabled && f.speaker, f.enabled && f.hapticAudio};
    }
    return {f.anyBackendAudio, f.anyBackendAudio, false};
}

} // namespace dish::reducer
