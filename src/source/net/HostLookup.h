// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The addresses behind a PC's name. With a silent DNS server or slow mDNS
// resolver the OS can go on asking for ten seconds, so here a lookup has the
// same budget one control-plane request to the PC has.

#pragma once

#include <QString>
#include <QStringList>

#include <functional>

class QObject;

namespace dish::source::net {

// Gets a name's IPv4/IPv6 addresses as text, none when it has none or timed out.
using LookupDone = std::function<void(const QStringList& addresses)>;
// Looks `host` up off the calling thread and calls `done` on `context`'s, never once `context` is
// destroyed.
using HostLookup = std::function<void(const QString& host, QObject* context, LookupDone done)>;
// Calls `fn` once after `delayMs`, unless `context` is destroyed first.
using After = std::function<void(int delayMs, QObject* context, std::function<void()> fn)>;

inline constexpr int kLookupMs = 5000;

// `ask`, but a name still being looked for after kLookupMs has no address. `done` is called once.
HostLookup withinBudget(HostLookup ask, After after);

// The running app's lookup: OS resolver, bounded by kLookupMs.
void lookUpHost(const QString& host, QObject* context, LookupDone done);

} // namespace dish::source::net
