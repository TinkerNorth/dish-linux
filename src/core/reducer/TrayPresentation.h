// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What the tray item shows. The status is deliberately absent: a StatusNotifier
// host may hide a Passive item, and a hidden item is a running Dish the user can
// neither reach nor quit, so the gateway pins Active for as long as it is
// registered.

#pragma once

#include "core/reducer/MicIndicatorState.h"

#include <cstdint>

namespace dish::reducer {

enum class TrayActivity : std::uint8_t { Idle, Streaming };

struct TrayPresentation {
    TrayActivity activity = TrayActivity::Idle;
    int streamingSlots = 0;
    bool windowVisible = true;
    int onlinePcs = 0;
    int troublePcs = 0;
    bool scanning = false;
    MicIndicatorState micState = MicIndicatorState::Hidden;

    bool operator==(const TrayPresentation& o) const {
        return activity == o.activity && streamingSlots == o.streamingSlots &&
               windowVisible == o.windowVisible && onlinePcs == o.onlinePcs &&
               troublePcs == o.troublePcs && scanning == o.scanning && micState == o.micState;
    }
    bool operator!=(const TrayPresentation& o) const { return !(*this == o); }
};

inline TrayPresentation
deriveTrayPresentation(bool windowVisible, int streamingSlots, int onlinePcs = 0,
                       int troublePcs = 0, bool scanning = false,
                       MicIndicatorState micState = MicIndicatorState::Hidden) {
    const int active = streamingSlots > 0 ? streamingSlots : 0;
    const int online = onlinePcs > 0 ? onlinePcs : 0;
    const int trouble = troublePcs > 0 ? troublePcs : 0;
    return TrayPresentation{active > 0 ? TrayActivity::Streaming : TrayActivity::Idle,
                            active,
                            windowVisible,
                            online,
                            trouble,
                            scanning,
                            micState};
}

} // namespace dish::reducer
