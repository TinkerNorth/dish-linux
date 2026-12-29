// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "UI/DesktopShellCopy.h"

namespace dish::ui {

QString DesktopShellCopy::backgroundAutostartReason() {
    return tr("Start Dish in the background when you sign in so controllers can stream "
              "without opening the window.");
}

QString DesktopShellCopy::backgroundPortalStatus(const reducer::TrayPresentation& p) {
    if (p.activity == reducer::TrayActivity::Streaming) {
        return tr("Streaming · %n controller(s)", "", p.streamingSlots);
    }
    if (!p.soundAlonePcName.empty()) {
        return tr("Sound on %1").arg(QString::fromStdString(p.soundAlonePcName));
    }
    if (p.onlinePcs > 0) { return tr("%n PC(s) online", "", p.onlinePcs); }
    return tr("Running in background");
}

std::pair<QString, QString> DesktopShellCopy::backgroundStillRunningNotice() {
    return {tr("Dish is still running"),
            tr("Controllers keep streaming. Quit from the tray icon.")};
}

} // namespace dish::ui
