// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the tray item should be showing right now. The derive half; TrayController
// owns the effect.

#pragma once

#include "architecture/Composer.h"
#include "architecture/Observable.h"
#include "core/reducer/TrayPresentation.h"

#include <string>

namespace dish::composer {

namespace detail {
struct DefaultSoundAlonePcName {
    arch::Observable<std::string> none{std::string{}};
};
} // namespace detail

class TrayComposer : private detail::DefaultSoundAlonePcName,
                     public arch::Composer<reducer::TrayPresentation, bool, int, int, int, bool,
                                           reducer::MicIndicatorState, std::string> {
  public:
    TrayComposer(const arch::Observable<bool>& windowVisible,
                 const arch::Observable<int>& streamingSlotCount,
                 const arch::Observable<int>& onlinePcs, const arch::Observable<int>& troublePcs,
                 const arch::Observable<bool>& scanning,
                 const arch::Observable<reducer::MicIndicatorState>& micState)
        : arch::Composer<reducer::TrayPresentation, bool, int, int, int, bool,
                         reducer::MicIndicatorState, std::string>(
              windowVisible, streamingSlotCount, onlinePcs, troublePcs, scanning, micState, none,
              reducer::deriveTrayPresentation) {}

    TrayComposer(const arch::Observable<bool>& windowVisible,
                 const arch::Observable<int>& streamingSlotCount,
                 const arch::Observable<int>& onlinePcs, const arch::Observable<int>& troublePcs,
                 const arch::Observable<bool>& scanning,
                 const arch::Observable<reducer::MicIndicatorState>& micState,
                 const arch::Observable<std::string>& soundAlonePcName)
        : arch::Composer<reducer::TrayPresentation, bool, int, int, int, bool,
                         reducer::MicIndicatorState, std::string>(
              windowVisible, streamingSlotCount, onlinePcs, troublePcs, scanning, micState,
              soundAlonePcName, reducer::deriveTrayPresentation) {}
};

} // namespace dish::composer
