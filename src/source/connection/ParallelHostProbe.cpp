// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/connection/ParallelHostProbe.h"

#include "Models/Models.h"
#include "Network/HTTPClient.h"
#include "source/moonlight/MoonlightHttp.h"
#include "source/moonlight/MoonlightXmlParser.h"
#include "source/net/HostAddressParser.h"

#include <QPointer>

#include <algorithm>
#include <utility>

namespace dish::source::connection {

namespace {

reducer::HostProtocol hostProtocolFromVendor(moonproto::HostVendor v) noexcept {
    switch (v) {
    case moonproto::HostVendor::Punktfunk:
        return reducer::HostProtocol::Punktfunk;
    case moonproto::HostVendor::Apollo:
        return reducer::HostProtocol::Apollo;
    case moonproto::HostVendor::Vibepollo:
        return reducer::HostProtocol::Vibepollo;
    case moonproto::HostVendor::Sunshine:
        return reducer::HostProtocol::Sunshine;
    case moonproto::HostVendor::Wolf:
        return reducer::HostProtocol::Wolf;
    case moonproto::HostVendor::Unknown:
        return reducer::HostProtocol::MoonlightUnknown;
    }
    return reducer::HostProtocol::MoonlightUnknown;
}

} // namespace

int probeTimeoutMsForAddress(const QString& host) {
    return net::isPrivateOrLocalHost(host) ? 800 : 2500;
}

ParsedHostPort splitHostAndPort(const QString& raw) {
    const QString s = raw.trimmed();
    if (s.isEmpty()) { return {}; }
    if (const auto parsed = net::parseCustomConnection(s.toStdString()); parsed.ok) {
        return {QString::fromStdString(parsed.host), parsed.port};
    }
    return {s, 0};
}

std::optional<ProbeMatch> ParallelProbeResult::bestMatch() const {
    if (matches.empty()) { return std::nullopt; }
    auto best = matches.begin();
    for (auto it = matches.begin() + 1; it != matches.end(); ++it) {
        if (reducer::protocolPriorityRank(it->protocol) <
            reducer::protocolPriorityRank(best->protocol)) {
            best = it;
        }
    }
    return *best;
}

ParallelHostProbe::ParallelHostProbe(net::HTTPClient* satelliteHttp,
                                     moon::MoonlightHttp* moonlightHttp, QObject* parent)
    : QObject(parent), satelliteHttp_(satelliteHttp), moonlightHttp_(moonlightHttp) {}

void ParallelHostProbe::cancel() {
    ++generation_;
    pending_ = 0;
    done_ = {};
}

void ParallelHostProbe::start(const QString& rawAddress, const QString& protocolHint,
                              int explicitPort, DoneCallback done) {
    cancel();
    done_ = std::move(done);
    result_ = ParallelProbeResult{};

    const ParsedHostPort parsed = splitHostAndPort(rawAddress);
    const QString host = parsed.host;
    const int port = explicitPort > 0 ? explicitPort : parsed.port;
    if (host.isEmpty()) {
        finishIfReady();
        return;
    }

    const int timeoutMs = probeTimeoutMsForAddress(host);
    const quint64 gen = ++generation_;

    bool probeSat = false;
    bool probeMoon = false;
    int satPort = models::kDefaultHttpPort;
    int moonPort = moonproto::kDefaultHttpPort;

    if (protocolHint == QLatin1String("satellite")) {
        probeSat = true;
        if (port > 0) { satPort = port; }
    } else if (protocolHint == QLatin1String("moonlight") ||
               protocolHint == QLatin1String("punktfunk")) {
        probeMoon = true;
        if (port > 0) { moonPort = port; }
    } else if (port == models::kDefaultHttpPort) {
        probeSat = true;
        satPort = port;
    } else if (port == moonproto::kDefaultHttpPort || port == moonproto::kDefaultHttpsPort) {
        probeMoon = true;
        moonPort = port == moonproto::kDefaultHttpsPort ? moonproto::kDefaultHttpPort : port;
    } else {
        // Auto-probe BOTH Satellite and GameStream/Apollo/Vibepollo/Punktfunk in parallel.
        probeSat = satelliteHttp_ != nullptr;
        probeMoon = moonlightHttp_ != nullptr;
        if (port > 0) {
            satPort = port;
            moonPort = port;
        }
    }

    if (probeSat && satelliteHttp_ != nullptr) {
        ++pending_;
        QPointer<ParallelHostProbe> self(this);
        satelliteHttp_->getHost(
            host, satPort,
            [self, gen, host, satPort](const models::HostProbeDto& probe) {
                auto* probeSelf = self.data();
                if (probeSelf == nullptr || gen != probeSelf->generation_) { return; }
                if (probe.ok()) {
                    ProbeMatch m;
                    m.protocol = reducer::HostProtocol::Satellite;
                    m.host = host;
                    m.name = probe.hostName.isEmpty() ? host : probe.hostName;
                    m.machineIdOrUuid = probe.machineId;
                    m.macAddress = probe.macAddress;
                    m.port = satPort;
                    m.secondaryPort = models::kDefaultUdpPort;
                    probeSelf->result_.matches.push_back(std::move(m));
                    --probeSelf->pending_;
                    probeSelf->finishIfReady();
                    return;
                }
                // Fallback for pre-Protocol-7 Satellites lacking /api/host: try
                // /api/server/capabilities.
                if (probe.reachable && probe.httpStatus == 404 &&
                    probeSelf->satelliteHttp_ != nullptr) {
                    probeSelf->satelliteHttp_->getCapabilities(
                        host, satPort,
                        [self, gen, host, satPort](const models::CapabilitiesDto& caps) {
                            auto* innerSelf = self.data();
                            if (innerSelf == nullptr || gen != innerSelf->generation_) { return; }
                            if (caps.reachable && caps.httpStatus >= 200 &&
                                caps.httpStatus <= 299) {
                                ProbeMatch m;
                                m.protocol = reducer::HostProtocol::Satellite;
                                m.host = host;
                                m.name = host;
                                m.macAddress = caps.macAddress;
                                m.port = satPort;
                                m.secondaryPort = models::kDefaultUdpPort;
                                innerSelf->result_.matches.push_back(std::move(m));
                            }
                            --innerSelf->pending_;
                            innerSelf->finishIfReady();
                        });
                    return;
                }
                --probeSelf->pending_;
                probeSelf->finishIfReady();
            },
            timeoutMs);
    }

    if (probeMoon && moonlightHttp_ != nullptr) {
        ++pending_;
        QPointer<ParallelHostProbe> self(this);
        moonlightHttp_->getPlain(
            host, moonPort, QStringLiteral("/serverinfo"), {},
            [self, gen, host, moonPort](int status, const QByteArray& body) {
                auto* probeSelf = self.data();
                if (probeSelf == nullptr || gen != probeSelf->generation_) { return; }
                if (status == 200) {
                    if (const auto info = moonxml::parseServerInfo(body.toStdString())) {
                        ProbeMatch m;
                        m.protocol = hostProtocolFromVendor(info->vendor);
                        m.host = host;
                        m.name = QString::fromStdString(info->hostname);
                        m.machineIdOrUuid = QString::fromStdString(info->uuid);
                        m.macAddress = QString::fromStdString(info->mac);
                        m.port = moonPort;
                        m.secondaryPort =
                            info->httpsPort > 0 ? info->httpsPort : moonproto::kDefaultHttpsPort;
                        m.moonlightVendor = info->vendor;
                        probeSelf->result_.matches.push_back(std::move(m));
                    }
                }
                --probeSelf->pending_;
                probeSelf->finishIfReady();
            },
            timeoutMs);
    }

    finishIfReady();
}

void ParallelHostProbe::finishIfReady() {
    if (pending_ > 0) { return; }
    auto cb = std::move(done_);
    done_ = {};
    if (cb) { cb(result_); }
}

} // namespace dish::source::connection
