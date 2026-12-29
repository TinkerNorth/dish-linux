// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure port for toggling crash-report uploading without coupling composer/ to
// Sentry SDK headers or OS storage (ERR-R4-09).

#pragma once

namespace dish::diagnostics {

class ICrashReportingBackend {
  public:
    virtual ~ICrashReportingBackend() = default;
    virtual void setEnabled(bool enabled) = 0;
};

} // namespace dish::diagnostics

namespace dish::composer {

using CrashReportingBackend = diagnostics::ICrashReportingBackend;

} // namespace dish::composer
