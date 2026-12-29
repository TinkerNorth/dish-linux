// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Strict allowlist parser for dish:// deep links (N-12) and launch CLI arguments,
// backed by QUrl / QUrlQuery / QCommandLineParser.
//
// Zero-auto-mutation security law: deep links may only navigate to read-only
// destinations, trigger a read-only LAN discovery rescan, or open the Custom
// connection dialog prefilled for explicit user review.

#pragma once

#include "core/reducer/DeepLink.h"

#include <QStringList>

#include <optional>
#include <string_view>

namespace dish::net {

std::optional<reducer::DeepLink> parseDeepLink(std::string_view rawUri);
reducer::LaunchOptions parseLaunchArgs(const QStringList& args);

} // namespace dish::net
