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

void tuneMediaSocket(int sock, int family) noexcept {
    if (sock < 0) { return; }
    if (family == AF_INET) {
        trySetSockOpt(sock, IPPROTO_IP, IP_TOS, kMediaTosAf41);
        trySetSockOpt(sock, IPPROTO_IP, IP_MTU_DISCOVER, IP_PMTUDISC_DO);
    } else if (family == AF_INET6) {
#ifdef IPV6_TCLASS
        trySetSockOpt(sock, IPPROTO_IPV6, IPV6_TCLASS, kMediaTosAf41);
#endif
#ifdef IPV6_MTU_DISCOVER
        trySetSockOpt(sock, IPPROTO_IPV6, IPV6_MTU_DISCOVER, IPV6_PMTUDISC_DO);
#endif
    }
#ifdef SO_RCVBUFFORCE
    if (!trySetSockOpt(sock, SOL_SOCKET, SO_RCVBUFFORCE, kMediaReceiveBufferBytes)) {
        trySetSockOpt(sock, SOL_SOCKET, SO_RCVBUF, kMediaReceiveBufferBytes);
    }
#else
    trySetSockOpt(sock, SOL_SOCKET, SO_RCVBUF, kMediaReceiveBufferBytes);
#endif
    trySetSockOpt(sock, SOL_SOCKET, SO_SNDBUF, kMediaSendBufferBytes);
#ifdef SO_BUSY_POLL
    constexpr int kMediaBusyPollUs = 50;
    trySetSockOpt(sock, SOL_SOCKET, SO_BUSY_POLL, kMediaBusyPollUs);
#endif
}

int openMediaSocket(int family) noexcept {
    const int af = (family == AF_INET6) ? AF_INET6 : AF_INET;
    const int sock = ::socket(af, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_UDP);
    if (sock < 0) { return -1; }
    tuneMediaSocket(sock, af);

    if (af == AF_INET6) {
        sockaddr_in6 any6{};
        any6.sin6_family = AF_INET6;
        any6.sin6_addr = in6addr_any;
        any6.sin6_port = 0U;
        if (::bind(sock, reinterpret_cast<const sockaddr*>(&any6), sizeof(any6)) != 0) {
            ::close(sock);
            return -1;
        }
        return sock;
    }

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
    sockaddr_storage bound{};
    socklen_t len = sizeof(bound);
    if (::getsockname(sock, reinterpret_cast<sockaddr*>(&bound), &len) != 0) { return 0U; }
    if (bound.ss_family == AF_INET) {
        return ntohs(reinterpret_cast<const sockaddr_in*>(&bound)->sin_port);
    }
    if (bound.ss_family == AF_INET6) {
        return ntohs(reinterpret_cast<const sockaddr_in6*>(&bound)->sin6_port);
    }
    return 0U;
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

std::optional<MediaPeer> makeMediaPeer(std::string_view hostIp, std::uint16_t port) noexcept {
    if (hostIp.empty() || port == 0U || hostIp.size() >= INET6_ADDRSTRLEN) { return std::nullopt; }
    std::array<char, INET6_ADDRSTRLEN> buf{};
    std::memcpy(buf.data(), hostIp.data(), hostIp.size());
    buf[hostIp.size()] = '\0';

    MediaPeer out{};
    in_addr v4{};
    if (::inet_pton(AF_INET, buf.data(), &v4) == 1) {
        auto* a4 = reinterpret_cast<sockaddr_in*>(&out.addr);
        a4->sin_family = AF_INET;
        a4->sin_addr = v4;
        a4->sin_port = htons(port);
        out.len = sizeof(sockaddr_in);
        return out;
    }
    in6_addr v6{};
    if (::inet_pton(AF_INET6, buf.data(), &v6) == 1) {
        auto* a6 = reinterpret_cast<sockaddr_in6*>(&out.addr);
        a6->sin6_family = AF_INET6;
        a6->sin6_addr = v6;
        a6->sin6_port = htons(port);
        out.len = sizeof(sockaddr_in6);
        return out;
    }
    return std::nullopt;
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
