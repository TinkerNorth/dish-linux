// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A PC's name has the time one request has to become an address. Time here is
// virtual for budget tests; the one lookup the OS really does is for loopback.

#include "source/net/HostLookup.h"

#include "TestEventLoop.h"

#include <catch2/catch_test_macros.hpp>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

using dish::source::net::kLookupMs;
using dish::source::net::LookupDone;

namespace {

const QString kName = QStringLiteral("study-pc");
const QStringList kFound{QStringLiteral("192.168.1.20")};

struct VirtualLookup {
    QString lastHost;
    QPointer<QObject> askContext;
    LookupDone pendingLookup;
    int scheduledDelayMs = -1;
    QPointer<QObject> timerContext;
    std::function<void()> pendingTimer;
    std::vector<QStringList> answers;

    void start(QObject* context) {
        auto ask = [this](const QString& host, QObject* ctx, LookupDone done) {
            lastHost = host;
            askContext = ctx;
            pendingLookup = std::move(done);
        };
        auto after = [this](int delayMs, QObject* ctx, std::function<void()> fn) {
            scheduledDelayMs = delayMs;
            timerContext = ctx;
            pendingTimer = std::move(fn);
        };
        const auto bounded = dish::source::net::withinBudget(std::move(ask), std::move(after));
        bounded(kName, context, [this](const QStringList& found) { answers.push_back(found); });
    }

    void resolveWith(const QStringList& addresses) {
        if (askContext && pendingLookup) {
            const LookupDone fn = std::exchange(pendingLookup, nullptr);
            fn(addresses);
        }
    }

    void fireTimeout() {
        if (timerContext && pendingTimer) {
            const auto fn = std::exchange(pendingTimer, nullptr);
            fn();
        }
    }
};

} // namespace

TEST_CASE("host lookup: an answer that comes in time is the only one", "[net][lookup][budget]") {
    QObject asker;
    VirtualLookup lookup;
    lookup.start(&asker);
    CHECK(lookup.lastHost == kName);
    CHECK(lookup.scheduledDelayMs == kLookupMs);
    CHECK(lookup.answers.empty());

    lookup.resolveWith(kFound);
    CHECK(lookup.answers == std::vector<QStringList>{kFound});

    lookup.fireTimeout();
    CHECK(lookup.answers.size() == 1U);
}

TEST_CASE("host lookup: a name still being looked for when its time is up has no address",
          "[net][lookup][budget]") {
    QObject asker;
    VirtualLookup lookup;
    lookup.start(&asker);
    lookup.fireTimeout();
    CHECK(lookup.answers == std::vector<QStringList>{QStringList{}});

    lookup.resolveWith(kFound);
    CHECK(lookup.answers.size() == 1U);
}

TEST_CASE("host lookup: destroying the context suppresses both timeout and late answer",
          "[net][lookup][budget]") {
    auto asker = std::make_unique<QObject>();
    VirtualLookup lookup;
    lookup.start(asker.get());
    asker.reset();

    lookup.fireTimeout();
    lookup.resolveWith(kFound);
    CHECK(lookup.answers.empty());
}

TEST_CASE("host lookup: localhost resolves through the OS resolver within the budget",
          "[net][lookup]") {
    QObject asker;
    std::optional<QStringList> found;
    dish::source::net::lookUpHost(QStringLiteral("localhost"), &asker,
                                  [&found](const QStringList& addresses) { found = addresses; });
    REQUIRE(dish::test::spinFor([&found] { return found.has_value(); }, 5000));
    const bool hasLoopback =
        found->contains(QStringLiteral("127.0.0.1")) || found->contains(QStringLiteral("::1"));
    CHECK(hasLoopback);
}
