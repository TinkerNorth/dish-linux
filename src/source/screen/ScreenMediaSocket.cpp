// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenMediaSocket.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <limits>
#include <string>

namespace dish::source::screen {

namespace {

constexpr std::uint64_t kUsPerSecond = 1'000'000ULL;
constexpr long kNsPerUs = 1'000L;

bool trySetSockOpt(int sock, int level, int name, int value) noexcept {
    return ::setsockopt(sock, level, name, &value, sizeof(value)) == 0;
}

} // namespace

int openMediaSocket() noexcept {
    const int sock = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_UDP);
    if (sock < 0) { return -1; }
    trySetSockOpt(sock, IPPROTO_IP, IP_TOS, kMediaTosAf41);
    trySetSockOpt(sock, IPPROTO_IP, IP_MTU_DISCOVER, IP_PMTUDISC_DO);
#ifdef SO_RCVBUFFORCE
    if (!trySetSockOpt(sock, SOL_SOCKET, SO_RCVBUFFORCE, kMediaReceiveBufferBytes)) {
        trySetSockOpt(sock, SOL_SOCKET, SO_RCVBUF, kMediaReceiveBufferBytes);
    }
#else
    trySetSockOpt(sock, SOL_SOCKET, SO_RCVBUF, kMediaReceiveBufferBytes);
#endif
#ifdef SO_BUSY_POLL
    constexpr int kMediaBusyPollUs = 50;
    trySetSockOpt(sock, SOL_SOCKET, SO_BUSY_POLL, kMediaBusyPollUs);
#endif

    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    any.sin_port = 0U;
    if (::bind(sock, reinterpret_cast<const sockaddr*>(&any), sizeof(any)) != 0) {
        ::close(sock);
        return -1;
    }
    return sock;
}

std::uint16_t mediaSocketPort(int sock) noexcept {
    if (sock < 0) { return 0U; }
    sockaddr_in bound{};
    socklen_t len = sizeof(bound);
    if (::getsockname(sock, reinterpret_cast<sockaddr*>(&bound), &len) != 0) { return 0U; }
    return ntohs(bound.sin_port);
}

std::optional<sockaddr_in> makeIpv4Peer(std::string_view hostIp, std::uint16_t port) noexcept {
    if (hostIp.empty() || port == 0U || hostIp.size() >= INET_ADDRSTRLEN) { return std::nullopt; }
    std::array<char, INET_ADDRSTRLEN> buf{};
    std::memcpy(buf.data(), hostIp.data(), hostIp.size());
    buf[hostIp.size()] = '\0';
    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = htons(port);
    if (::inet_pton(AF_INET, buf.data(), &peer.sin_addr) != 1) { return std::nullopt; }
    return peer;
}

DatagramBatch::DatagramBatch() noexcept {
    for (std::size_t i = 0; i < kMessages; ++i) {
        vectors_[i].iov_base = buffers_[i].data();
        vectors_[i].iov_len = kBufferBytes;
        headers_[i].msg_hdr.msg_iov = &vectors_[i];
        headers_[i].msg_hdr.msg_iovlen = 1;
    }
}

std::size_t DatagramBatch::read(int sock) noexcept {
    if (sock < 0) { return 0U; }
    const int count = ::recvmmsg(sock, headers_.data(), static_cast<unsigned int>(kMessages),
                                 MSG_DONTWAIT, nullptr);
    return count > 0 ? static_cast<std::size_t>(count) : 0U;
}

bool waitForMedia(int sock, int wakeFd, std::uint64_t waitUs) noexcept {
    std::array<pollfd, 2> watched{};
    watched[0].fd = sock;
    watched[0].events = POLLIN;
    watched[1].fd = wakeFd;
    watched[1].events = POLLIN;

    timespec timeout{};
    const timespec* limit = nullptr;
    if (waitUs != std::numeric_limits<std::uint64_t>::max()) {
        timeout.tv_sec = static_cast<time_t>(waitUs / kUsPerSecond);
        timeout.tv_nsec = static_cast<long>(waitUs % kUsPerSecond) * kNsPerUs;
        limit = &timeout;
    }

    const int ready = ::ppoll(watched.data(), watched.size(), limit, nullptr);
    if (ready <= 0) { return false; }
    if ((static_cast<unsigned>(watched[1].revents) & static_cast<unsigned>(POLLIN)) == 0U) {
        return false;
    }
    return drainWakeFd(wakeFd);
}

int openWakeFd() noexcept { return ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); }

bool signalWakeFd(int wakeFd) noexcept {
    if (wakeFd < 0) { return false; }
    const std::uint64_t one = 1ULL;
    return ::write(wakeFd, &one, sizeof(one)) == static_cast<ssize_t>(sizeof(one));
}

bool drainWakeFd(int wakeFd) noexcept {
    if (wakeFd < 0) { return false; }
    std::uint64_t value = 0ULL;
    return ::read(wakeFd, &value, sizeof(value)) == static_cast<ssize_t>(sizeof(value));
}

} // namespace dish::source::screen
