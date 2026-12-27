// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Parallel <800 ms LAN / 2500 ms WAN protocol auto-prober for D-98:
// Given a single `host[:port]` input (with NO upfront protocol picker!), fires
// concurrent probes for Satellite (:9443/api/host fallback /api/server/capabilities)
// and GameStream / Apollo / Vibepollo / Sunshine / Wolf / Punktfunk (:47989/serverinfo),
// or directly probes the explicit protocol implied by a user-supplied port.

#pragma once

#include "core/moonlight/MoonlightProtocol.h"
#include "core/reducer/HostDedup.h"

#include <QObject>
#include <QString>

#include <functional>
#include <optional>
#include <vector>

namespace dish::net {
class HTTPClient;
} // namespace dish::net

namespace dish::source::moon {
class MoonlightHttp;
} // namespace dish::source::moon

namespace dish::source::connection {

struct ProbeMatch {
    reducer::HostProtocol protocol = reducer::HostProtocol::Satellite;
    QString host;
    QString name;
    QString machineIdOrUuid;
    QString macAddress;
    int port = 9443;
    int secondaryPort = 0; // HTTPS port for GameStream, UDP port for Satellite
    moonproto::HostVendor moonlightVendor = moonproto::HostVendor::Unknown;
};

struct ParallelProbeResult {
    std::vector<ProbeMatch> matches;

    bool anyFound() const noexcept { return !matches.empty(); }
    // Highest-precedence match according to D-98 (Satellite > Punktfunk > Apollo/Vibepollo >
    // Sunshine/Wolf).
    std::optional<ProbeMatch> bestMatch() const;
};

// Pure helper: determines LAN vs WAN probe budget (800 ms RFC1918/link-local,
// 2500 ms public/Tailscale/DNS).
int probeTimeoutMsForAddress(const QString& host);

// Pure helper: parses `host[:port]` into `(host, explicitPort)` handling IPv6 `[::1]:port`.
struct ParsedHostPort {
    QString host;
    int port = 0; // 0 = omitted
};
ParsedHostPort splitHostAndPort(const QString& raw);

class ParallelHostProbe : public QObject {
    Q_OBJECT

  public:
    ParallelHostProbe(net::HTTPClient* satelliteHttp, moon::MoonlightHttp* moonlightHttp,
                      QObject* parent = nullptr);

    using DoneCallback = std::function<void(const ParallelProbeResult& result)>;

    // Starts a parallel auto-probe. `protocolHint` is "auto" | "satellite" | "moonlight" |
    // "punktfunk".
    void start(const QString& rawAddress, const QString& protocolHint, int explicitPort,
               DoneCallback done);
    void cancel();

  private:
    void finishIfReady();

    net::HTTPClient* satelliteHttp_ = nullptr;
    moon::MoonlightHttp* moonlightHttp_ = nullptr;
    quint64 generation_ = 0ULL;
    int pending_ = 0;
    ParallelProbeResult result_;
    DoneCallback done_;
};

} // namespace dish::source::connection
