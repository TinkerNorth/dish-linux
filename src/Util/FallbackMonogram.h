// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The one or two characters a tile shows for a title without cover art. Every Dish client gives the
// same ones: the golden vectors are in tests/test_app_library_model.cpp. Not beside the palette in
// core/library/FallbackArt.h, because the case mapping, the whitespace class and the grapheme
// clusters are Qt's.

#pragma once

#include <QString>

namespace dish::library {

QString fallbackMonogram(const QString& title);

} // namespace dish::library
