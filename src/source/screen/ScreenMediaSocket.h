// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Raw POSIX IPv4 UDP media-lane socket for Protocol 6 screen & sound streaming.
// Configured with DSCP AF41 (IP_TOS = 0x88), IP_MTU_DISCOVER = IP_PMTUDISC_DO,
// SO_RCVBUF = 4 MiB, SOCK_CLOEXEC | SOCK_NONBLOCK, recvmmsg batch receive, and
// ppoll + eventfd wake so the MediaReceive thread performs zero locks and zero
// heap allocations.

#pragma once

#include "core/screen/ScreenWire.h"

#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace dish::source::screen {

// DSCP AF41 (0x22 << 2), the class Wi-Fi WMM queues as video.
inline constexpr int kMediaTosAf41 = 0x88;

// Requested kernel receive/send buffer sizes; kernel clamps to rmem_max/wmem_max.
inline constexpr int kMediaReceiveBufferBytes = 4 * 1024 * 1024;
inline constexpr int kMediaSendBufferBytes = 512 * 1024;

// Applies Dish's low-latency UDP socket tuning (4 MiB SO_RCVBUFFORCE/SO_RCVBUF,
// 512 KiB SO_SNDBUF, SO_BUSY_POLL=50, DSCP AF41 IP_TOS/IPV6_TCLASS, DF/PMTUDISC_DO)
// to any open IPv4 or IPv6 UDP media socket.
void tuneMediaSocket(int sock, int family) noexcept;

// Opens an ephemeral IPv4 or IPv6 UDP socket tuned via tuneMediaSocket().
// Returns -1 on failure.
int openMediaSocket(int family = AF_INET) noexcept;

// Returns the locally bound port of `sock`, or 0 on error.
std::uint16_t mediaSocketPort(int sock) noexcept;

// Parses a dotted IPv4 literal and port into a sockaddr_in.
std::optional<sockaddr_in> makeIpv4Peer(std::string_view hostIp, std::uint16_t port) noexcept;

// Address-family agnostic UDP peer endpoint supporting both IPv4 and IPv6.
struct MediaPeer {
    sockaddr_storage addr{};
    socklen_t len = 0;

    bool valid() const noexcept { return len > 0; }
};

std::optional<MediaPeer> makeMediaPeer(std::string_view hostIp, std::uint16_t port) noexcept;

// Pre-allocated recvmmsg receive batch; zero heap allocations once constructed.
class DatagramBatch {
  public:
    static constexpr std::size_t kMessages = 32;

    DatagramBatch() noexcept;
    DatagramBatch(const DatagramBatch&) = delete;
    DatagramBatch& operator=(const DatagramBatch&) = delete;

    // Non-blocking batch read; returns number of datagrams received [0..kMessages].
    std::size_t read(int sock) noexcept;

    std::uint8_t* bytes(std::size_t index) noexcept { return buffers_[index].data(); }
    // One extra byte allows distinguishing oversized datagrams from valid ones.
    std::size_t length(std::size_t index) const noexcept { return headers_[index].msg_len; }

  private:
    static constexpr std::size_t kBufferBytes = dish::screen::kMediaDatagramMaxBytes + 1U;

    std::array<std::array<std::uint8_t, kBufferBytes>, kMessages> buffers_{};
    std::array<iovec, kMessages> vectors_{};
    std::array<mmsghdr, kMessages> headers_{};
};

// Sleeps until `sock` is readable, `wakeFd` is signalled, or `waitUs` elapses
// (UINT64_MAX waits indefinitely). Returns true if `wakeFd` was signalled and
// drained.
bool waitForMedia(int sock, int wakeFd, std::uint64_t waitUs) noexcept;

// Non-blocking close-on-exec eventfd used to wake waitForMedia or decoder loops.
int openWakeFd() noexcept;
bool signalWakeFd(int wakeFd) noexcept;
bool drainWakeFd(int wakeFd) noexcept;

} // namespace dish::source::screen
