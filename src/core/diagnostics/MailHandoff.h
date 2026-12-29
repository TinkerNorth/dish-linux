// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Diagnostics by email (docs/controller-db.md section 8,
// docs/diagnostics-bundle.md "The mail"): the file is saved under the app's
// data folder, then handed to the person's own mail client through
// `xdg-email --attach <file> --subject <s> --body <b> support@tinkernorth.com`;
// when xdg-email is missing or does not take it, a mailto: link opens with the
// subject and the body. Either way the folder is revealed, so the person can
// attach the file when the mail app leaves it out. Nothing leaves the machine
// until they press Send. The decisions are here; starting the processes is the
// system layer's.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dish::diagnostics {

inline constexpr std::string_view kSupportAddress = "support@tinkernorth.com";
inline constexpr std::string_view kAppName = "dish-linux";
inline constexpr std::string_view kAppDisplayName = "Dish for Linux";
inline constexpr std::string_view kXdgEmail = "xdg-email";
inline constexpr std::size_t kMailtoMaxLength = 2000U;

// RevealFolder follows a hand-off that went: xdg-utils 1.1.3 attaches the file for Thunderbird
// only and hands every other mail app a mailto: link without it, exiting 0 all the same.
enum class MailStep : std::uint8_t { RunXdgEmail, RevealFolder, OpenMailtoAndRevealFolder };

// The first step: xdg-email where it is on the PATH (xdg-utils is no hard dependency of any
// package, and a minimal desktop or a sandbox may not have it), the mailto: fallback where it is
// not.
inline MailStep firstMailStep(bool xdgEmailFound) {
    return xdgEmailFound ? MailStep::RunXdgEmail : MailStep::OpenMailtoAndRevealFolder;
}

// How the xdg-email process ended: it never started, it exited with a code, or it is still
// running when the grace period ends, which a mail client launched in the foreground does.
enum class XdgEmailEnd : std::uint8_t { FailedToStart, Exited, StillRunning };

// xdg-email's exit codes (xdg-utils): 0 the mail client took the message; 1 a syntax error, 2 a
// file that does not exist, 3 a tool it needs is missing, 4 the action failed, 5 no permission
// to read the file. Only 0 hands the mail over; everything else falls back. A process still
// running has a compose window open, so it is handed over too. 0 does not mean the file is
// attached (see RevealFolder).
inline constexpr int kXdgEmailSuccess = 0;

inline MailStep nextStepAfterXdgEmail(XdgEmailEnd end, int exitCode) {
    switch (end) {
    case XdgEmailEnd::FailedToStart:
        return MailStep::OpenMailtoAndRevealFolder;
    case XdgEmailEnd::Exited:
        return exitCode == kXdgEmailSuccess ? MailStep::RevealFolder
                                            : MailStep::OpenMailtoAndRevealFolder;
    case XdgEmailEnd::StillRunning:
        return MailStep::RevealFolder;
    }
    return MailStep::OpenMailtoAndRevealFolder;
}

// xdg-email's arguments, in the order the contract names them; each is one argv entry, so
// nothing in the subject or body is ever read by a shell.
inline std::vector<std::string> xdgEmailArguments(std::string_view attachmentPath,
                                                  std::string_view subject, std::string_view body,
                                                  std::string_view to) {
    return {"--attach", std::string(attachmentPath), "--subject",    std::string(subject),
            "--body",   std::string(body),           std::string(to)};
}

} // namespace dish::diagnostics
