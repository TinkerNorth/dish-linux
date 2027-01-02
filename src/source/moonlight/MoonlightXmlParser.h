// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QXmlStreamReader + QUrl parsers for GameStream / Moonlight HTTP XML replies
// (/serverinfo, /pair, /applist, /launch, /resume, /cancel).

#pragma once

#include "core/moonlight/MoonlightServerInfo.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::moonxml {

std::optional<std::string> tagValue(std::string_view xml, std::string_view tag);
std::optional<int> tagInt(std::string_view xml, std::string_view tag);
std::optional<int> statusCode(std::string_view xml);
std::optional<std::string> statusMessage(std::string_view xml);
std::optional<Status> parseStatus(std::string_view xml);
moonproto::HostVendor detectHostVendor(std::string_view xml, const ServerInfo& info);
std::optional<ServerInfo> parseServerInfo(std::string_view xml);
std::optional<std::vector<AppEntry>> parseAppList(std::string_view xml);
std::optional<LaunchResult> parseLaunch(std::string_view xml);
bool pairedFlag(std::string_view xml);

} // namespace dish::moonxml
