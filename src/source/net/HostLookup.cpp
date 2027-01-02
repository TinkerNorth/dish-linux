// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/net/HostLookup.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QHostInfo>
#include <QObject>
#include <QTimer>

#include <memory>
#include <utility>

namespace dish::source::net {

namespace {

void askSystem(const QString& host, QObject* context, LookupDone done) {
    QHostInfo::lookupHost(host, context, [done = std::move(done)](const QHostInfo& info) {
        QStringList addresses;
        if (info.error() == QHostInfo::NoError) {
            for (const QHostAddress& address : info.addresses()) {
                if (address.protocol() == QAbstractSocket::IPv4Protocol ||
                    address.protocol() == QAbstractSocket::IPv6Protocol) {
                    addresses.append(address.toString());
                }
            }
        }
        done(addresses);
    });
}

} // namespace

HostLookup withinBudget(HostLookup ask, After after) {
    return [ask = std::move(ask), after = std::move(after)](const QString& host, QObject* context,
                                                            LookupDone done) {
        const auto waiting = std::make_shared<LookupDone>(std::move(done));
        const auto answer = [waiting](const QStringList& addresses) {
            if (const LookupDone first = std::exchange(*waiting, nullptr)) { first(addresses); }
        };
        after(kLookupMs, context, [answer] { answer({}); });
        ask(host, context, answer);
    };
}

void lookUpHost(const QString& host, QObject* context, LookupDone done) {
    const HostLookup bounded =
        withinBudget(&askSystem, [](int delayMs, QObject* waiting, std::function<void()> fn) {
            QTimer::singleShot(delayMs, waiting, std::move(fn));
        });
    bounded(host, context, std::move(done));
}

} // namespace dish::source::net
