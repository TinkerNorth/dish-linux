// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "core/diagnostics/ReportCapture.h"

#include <utility>

namespace dish::diagnostics {

std::vector<RestReport> restReportsOf(const std::vector<CapturedReport>& kept,
                                      std::int64_t loopClockNowMs, std::int64_t wallClockNowMs) {
    std::vector<RestReport> out;
    out.reserve(kept.size());
    for (const CapturedReport& report : kept) {
        const std::int64_t ageMs = loopClockNowMs - report.atMs;
        DescriptorBytes bytes(report.bytes.begin(), report.bytes.begin() + report.length);
        out.push_back(RestReport{wallClockNowMs - ageMs, std::move(bytes)});
    }
    return out;
}

} // namespace dish::diagnostics
