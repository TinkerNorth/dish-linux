// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/DiagnosticsSessionCoordinator.h"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <utility>
#include <vector>

using namespace dish::composer;

namespace {

class FakeSnapshotGateway final : public dish::diagnostics::HostSnapshotGateway {
  public:
    struct Pending {
        std::string key;
        Reply cb;
    };

    void fetch(const std::string& connectionKey, Reply reply) override {
        pending.push_back({connectionKey, std::move(reply)});
    }

    std::vector<Pending> pending;
};

} // namespace

TEST_CASE("DiagnosticsSessionCoordinator ignores stale generations, guards H2 teardown, and saves "
          "bundles",
          "[composer][diagnostics]") {
    FakeSnapshotGateway gw;
    QString savedName;
    QByteArray savedBytes;

    DiagnosticsSessionCoordinator::SystemProbes probes;
    probes.readPower = [] { return dish::diagnostics::PowerFacts{}; };
    probes.readThermal = [] { return std::nullopt; };
    probes.saveBundleFile = [&](const QString& name, const QByteArray& bytes) {
        savedName = name;
        savedBytes = bytes;
        return QStringLiteral("/tmp/") + name;
    };

    auto coord = std::make_unique<DiagnosticsSessionCoordinator>(gw, nullptr, probes);
    int readySignals = 0;
    QObject::connect(coord.get(), &DiagnosticsSessionCoordinator::reportReadyChanged,
                     [&] { ++readySignals; });

    // Generation 1 starts.
    coord->prepareReport({"pc-1"});
    REQUIRE(gw.pending.size() == 1U);
    CHECK_FALSE(coord->reportReady());

    // Generation 2 supersedes generation 1.
    coord->prepareReport({"pc-2"});
    REQUIRE(gw.pending.size() == 2U);

    // Late reply for generation 1 MUST be ignored.
    dish::diagnostics::SnapshotFetchReply r1;
    r1.status = 200;
    r1.snapshot = dish::diagnostics::Json::object();
    gw.pending[0].cb(r1);
    CHECK_FALSE(coord->reportReady());

    // Reply for generation 2 marks report ready.
    dish::diagnostics::SnapshotFetchReply r2;
    r2.status = 200;
    r2.snapshot = dish::diagnostics::Json::object();
    gw.pending[1].cb(r2);
    CHECK(coord->reportReady());
    CHECK(readySignals == 1);
    CHECK(coord->hostSnapshots().count("pc-2") == 1U);

    // Bundle file emission uses injected saveBundleFile (0 disk touches!).
    BundleFacts facts;
    facts.appVersion = "1.0.0";
    const QString outPath = coord->writeBundle(facts);
    CHECK(outPath.startsWith(QStringLiteral("/tmp/")));
    CHECK_FALSE(savedName.isEmpty());
    CHECK_FALSE(savedBytes.isEmpty());

    // H2: Destroying coordinator while a fetch is in flight suppresses late reply safely.
    coord->prepareReport({"pc-3"});
    REQUIRE(gw.pending.size() == 3U);
    coord.reset();
    gw.pending[2].cb(r2); // must not crash or touch freed memory
}
