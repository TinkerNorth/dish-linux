// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// QJsonObject / QJsonDocument serializer for the diagnostics bundle
// (`dish-diagnostics.v1`), USB descriptor hardware sections, and rest-report
// captures (`usb-descriptors-v1`).

#pragma once

#include "core/diagnostics/DiagnosticsBundle.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"

#include <QJsonArray>
#include <QJsonObject>

#include <cstddef>
#include <string>
#include <vector>

namespace dish::diagnostics {

QJsonArray interfacesJson(const std::vector<UsbInterface>& interfaces);

QJsonObject captureJsonObject(const UsbHardwareFacts& hardware,
                              const std::vector<RestReport>& reports);

std::string captureJsonText(const UsbHardwareFacts& hardware,
                            const std::vector<RestReport>& reports);

} // namespace dish::diagnostics

namespace dish::composer {

// "Host 1" for the first host, and so on.
std::string hostAlias(std::size_t index);

std::string buildDiagnosticsBundle(const BundleFacts& facts);

} // namespace dish::composer
