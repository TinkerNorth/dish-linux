// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "core/reducer/TrayPresentation.h"
#include "source/tray/StatusNotifierTrayIcon.h"

#include <QImage>
#include <QString>

namespace dish::source {

inline constexpr auto kSniIconName = "com.tinkernorth.Dish";
inline constexpr auto kSniSymbolicIconName = "com.tinkernorth.Dish-symbolic";

QString sniIconName(bool themeHasIcon);
QString sniIconNameForActivity(bool themeHasSymbolicIcon, bool themeHasBrandIcon,
                               reducer::TrayActivity activity);
SniIconPixmapList sniTrayPixmaps(reducer::TrayActivity activity = reducer::TrayActivity::Idle);
SniIconPixmap toSniPixmap(const QImage& source);

} // namespace dish::source
