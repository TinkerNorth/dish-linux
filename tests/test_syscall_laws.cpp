// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// What a report costs the thread that made it, in system calls. A seccomp filter stops that thread
// at each one until the test has counted it and let it go on. Beside the allocation laws, and like
// them not in a sanitizer build, whose runtime makes system calls of its own.

#include "Network/SatelliteClient.h"
#include "core/model/Protocol.h"

#include <catch2/catch_test_macros.hpp>

#include <arpa/inet.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <netinet/in.h>
#include <poll.h>
#include <sodium.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <thread>

namespace {

struct Calls {
    int sendto = 0;
    // The rest by number, which `ausyscall` names.
    std::set<int> others;
};

constexpr int kNotYet = -2;
constexpr int kRefused = -1;

// Stops the calling thread at every system call from here on. The descriptor hears of each one.
int stopAtEverySystemCall() {
    sock_filter tell = BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_USER_NOTIF);
    const sock_fprog filter{1, &tell};
    if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) { return kRefused; }
    return static_cast<int>(::syscall(__NR_seccomp, SECCOMP_SET_MODE_FILTER,
                                      SECCOMP_FILTER_FLAG_NEW_LISTENER, &filter));
}

// Runs `work` on a thread of its own and counts the system calls it makes there; nothing on a
// kernel that cannot tell.
std::optional<Calls> systemCallsOf(const std::function<void()>& work) {
    std::atomic<int> listener{kNotYet};
    std::atomic<bool> working{false};
    std::thread worker([&] {
        listener.store(stopAtEverySystemCall());
        working.store(true);
        work();
        working.store(false);
    });
    while (listener.load() == kNotYet) { std::this_thread::yield(); }
    const int fd = listener.load();
    Calls calls;
    pollfd next{fd, POLLIN, 0};
    // The descriptor hangs up once the thread has ended.
    while (fd >= 0 && ::poll(&next, 1, -1) > 0 &&
           (static_cast<unsigned>(next.revents) & static_cast<unsigned>(POLLIN)) != 0U) {
        seccomp_notif call{};
        if (::ioctl(fd, SECCOMP_IOCTL_NOTIF_RECV, &call) != 0) { continue; }
        const bool isSendto = call.data.nr == __NR_sendto;
        if (working.load() && isSendto) { ++calls.sendto; }
        if (working.load() && !isSendto) { calls.others.insert(call.data.nr); }
        seccomp_notif_resp goOn{};
        goOn.id = call.id;
        goOn.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
        ::ioctl(fd, SECCOMP_IOCTL_NOTIF_SEND, &goOn);
    }
    worker.join();
    if (fd < 0) { return std::nullopt; }
    ::close(fd);
    return calls;
}

int loopbackSocket(std::uint16_t& port) {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(addr);
    REQUIRE(fd >= 0);
    REQUIRE(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    REQUIRE(::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &size) == 0);
    port = ntohs(addr.sin_port);
    return fd;
}

} // namespace

TEST_CASE("syscall law 1: a report costs the thread that made it one sendto and nothing else",
          "[syscall][laws][net]") {
    REQUIRE(sodium_init() >= 0);
    std::uint16_t port = 0;
    const int receiver = loopbackSocket(port);
    dish::net::SatelliteClient client;
    REQUIRE(client.openSocket("127.0.0.1", port));
    std::array<std::uint8_t, 32> key{};
    key.fill(0x42U);
    client.setConnectionParams({1, 2, 3, 4}, key, dish::proto::kProtocolVersion);

    constexpr int kRounds = 50;
    constexpr int kReportsARound = 4;
    const auto calls = systemCallsOf([&client] {
        const std::array<std::uint8_t, 60> opus{0xF8U};
        for (int i = 0; i < kRounds; ++i) {
            const auto n = static_cast<std::int16_t>(i);
            client.sendReport(0, 0x1000U, 0, 0, n, 0, 0, 0, 0);
            client.sendMotion(0, n, 0, 0, 0, 0, 0, 1000U);
            client.sendTouchpad(0, true, 1, n, 0, false, 0, 0, 0, false, 1U);
            client.sendMicAudio(0, static_cast<std::uint16_t>(i), opus.data(), opus.size());
        }
    });
    client.closeSocket();
    ::close(receiver);

    if (!calls.has_value()) { SKIP("this kernel does not report system calls to a test"); }
    CHECK(calls->others == std::set<int>{});
    CHECK(calls->sendto == kRounds * kReportsARound);
}
