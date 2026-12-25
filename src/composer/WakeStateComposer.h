// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// How far Dish should hold the machine awake right now. The derive half of the
// wake subsystem; WakeStateController owns the effect. WakeState is
// ==-comparable, so distinct-until-changed gives the no-thrash contract for
// free.

#pragma once

#include "architecture/Composer.h"
#include "architecture/Observable.h"
#include "core/reducer/KeepAwake.h"

namespace dish::composer {

// The controller acts on `reach` and `lid`; `streamingSlotCount` rides along so
// a count change that doesn't move the hold still reads as a distinct value.
struct WakeState {
    reducer::KeepAwakeReach reach = reducer::KeepAwakeReach::None;
    int streamingSlotCount = 0;
    bool lid = false;

    reducer::KeepAwakeHold hold() const { return reducer::KeepAwakeHold{reach, lid}; }

    bool operator==(const WakeState& o) const {
        return reach == o.reach && streamingSlotCount == o.streamingSlotCount && lid == o.lid;
    }
    bool operator!=(const WakeState& o) const { return !(*this == o); }
};

inline WakeState deriveWakeState(int streamingSlotCount, bool controllerActive,
                                 const reducer::KeepAwakePreferences& prefs,
                                 bool screenPictureAwake = false) {
    const reducer::KeepAwakeHold hold = reducer::deriveKeepAwakeHold(
        prefs, streamingSlotCount, controllerActive, screenPictureAwake);
    return WakeState{hold.reach, streamingSlotCount, hold.lid};
}

namespace detail {
struct DefaultScreenPictureAwake {
    arch::Observable<bool> off{false};
};
} // namespace detail

class WakeStateComposer
    : private detail::DefaultScreenPictureAwake,
      public arch::Composer<WakeState, int, bool, reducer::KeepAwakePreferences, bool> {
  public:
    WakeStateComposer(const arch::Observable<int>& streamingSlotCount,
                      const arch::Observable<bool>& controllerActive,
                      const arch::Observable<reducer::KeepAwakePreferences>& preferences)
        : arch::Composer<WakeState, int, bool, reducer::KeepAwakePreferences, bool>(
              streamingSlotCount, controllerActive, preferences, off, deriveWakeState) {}

    WakeStateComposer(const arch::Observable<int>& streamingSlotCount,
                      const arch::Observable<bool>& controllerActive,
                      const arch::Observable<reducer::KeepAwakePreferences>& preferences,
                      const arch::Observable<bool>& screenPictureAwake)
        : arch::Composer<WakeState, int, bool, reducer::KeepAwakePreferences, bool>(
              streamingSlotCount, controllerActive, preferences, screenPictureAwake,
              deriveWakeState) {}
};

} // namespace dish::composer
