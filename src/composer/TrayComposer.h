// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the tray item should be showing right now. The derive half; TrayController
// owns the effect.

#pragma once

#include "architecture/Composer.h"
#include "architecture/Observable.h"
#include "core/reducer/TrayPresentation.h"

namespace dish::composer {

class TrayComposer : public arch::Composer<reducer::TrayPresentation, bool, int, int, int, bool,
                                           reducer::MicIndicatorState> {
  public:
    TrayComposer(const arch::Observable<bool>& windowVisible,
                 const arch::Observable<int>& streamingSlotCount,
                 const arch::Observable<int>& onlinePcs, const arch::Observable<int>& troublePcs,
                 const arch::Observable<bool>& scanning,
                 const arch::Observable<reducer::MicIndicatorState>& micState)
        : arch::Composer<reducer::TrayPresentation, bool, int, int, int, bool,
                         reducer::MicIndicatorState>(windowVisible, streamingSlotCount, onlinePcs,
                                                     troublePcs, scanning, micState,
                                                     reducer::deriveTrayPresentation) {}
};

} // namespace dish::composer
