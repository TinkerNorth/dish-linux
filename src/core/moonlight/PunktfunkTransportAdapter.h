// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Isolated protocol adapter seam for Punktfunk (D-98).
// Day-1 connectivity routes through Punktfunk's `--gamestream` compatibility
// front end (`PUNKTFUNK_GAMESTREAM=1`) with accurate `_punktfunk._udp`
// discovery and `Punktfunk · <ip>` identity, while this narrow interface
// isolates post-1.0 native `punktfunk/2` QUIC/MoQ/SPAKE2 transport adoption
// without coupling dish-linux to pre-1.0 Rust ABI churn.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace dish::moonlight {

enum class PunktfunkTransportMode : std::uint8_t {
    GameStreamInterop, // Day-1: Punktfunk --gamestream bridge on 47989/47984
    NativeV2,          // Future: frozen post-1.0 punktfunk/2 transport
};

struct PunktfunkEndpoint {
    std::string name;
    std::string address;
    std::string macAddress;
    std::uint16_t port = 47989U;
    bool gamestreamBridge = true;
    PunktfunkTransportMode mode = PunktfunkTransportMode::GameStreamInterop;
};

class PunktfunkTransportAdapter {
  public:
    virtual ~PunktfunkTransportAdapter() = default;

    virtual PunktfunkTransportMode mode() const noexcept = 0;
    virtual bool supportsNativeProtocol() const noexcept {
        return mode() == PunktfunkTransportMode::NativeV2;
    }
    virtual bool connect(const PunktfunkEndpoint& endpoint) = 0;
    virtual void disconnect() = 0;
};

} // namespace dish::moonlight
