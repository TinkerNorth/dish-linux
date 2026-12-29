// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Shared StatusNotifierItem pixmap value type, split out of
// StatusNotifierTrayIcon.h to break the SniIcon <-> StatusNotifierTrayIcon cycle.

#pragma once

#include <QByteArray>
#include <QList>
#include <QMetaType>

namespace dish::source {

struct SniIconPixmap {
    int width = 0;
    int height = 0;
    QByteArray data;

    bool operator==(const SniIconPixmap& o) const {
        return width == o.width && height == o.height && data == o.data;
    }
};

using SniIconPixmapList = QList<SniIconPixmap>;

} // namespace dish::source

Q_DECLARE_METATYPE(dish::source::SniIconPixmap)
Q_DECLARE_METATYPE(dish::source::SniIconPixmapList)
