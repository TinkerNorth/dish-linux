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
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <latch>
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
    if (fd < 0) {
        worker.join();
        return std::nullopt;
    }
    Calls calls;
    bool failed = false;
    // The descriptor hangs up once the thread has ended.
    for (;;) {
        pollfd next{fd, POLLIN, 0};
        const int ready = ::poll(&next, 1, -1);
        if (ready < 0) {
            if (errno == EINTR) { continue; }
            failed = true;
            break;
        }
        if (ready == 0) { continue; }
        const auto revents = static_cast<unsigned>(next.revents);
        if ((revents & static_cast<unsigned>(POLLIN)) == 0U) { break; }
        seccomp_notif call{};
        if (::ioctl(fd, SECCOMP_IOCTL_NOTIF_RECV, &call) != 0) {
            if (errno == EINTR || errno == ENOENT) { continue; }
            failed = true;
            break;
        }
        const bool isSendto = call.data.nr == __NR_sendto;
        if (working.load() && isSendto) { ++calls.sendto; }
        if (working.load() && !isSendto) { calls.others.insert(call.data.nr); }
        seccomp_notif_resp goOn{};
        goOn.id = call.id;
        goOn.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
        if (::ioctl(fd, SECCOMP_IOCTL_NOTIF_SEND, &goOn) != 0 && errno != ENOENT) {
            failed = true;
            break;
        }
    }
    // Close the listener before joining so any worker still paused in SECCOMP_RET_USER_NOTIF on
    // early exit is unblocked by the kernel instead of deadlocking worker.join().
    ::close(fd);
    worker.join();
    if (failed) { return std::nullopt; }
    return calls;
}

Calls requireCalls(const std::optional<Calls>& calls) {
    if (!calls.has_value()) {
        if (std::getenv("CI") != nullptr) { REQUIRE(calls.has_value()); }
        SKIP("this kernel does not report system calls to a test");
    }
    return *calls;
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

    const Calls observed = requireCalls(calls);
    CHECK(observed.others == std::set<int>{});
    CHECK(observed.sendto == kRounds * kReportsARound);
}

TEST_CASE("syscall law 2: a report left while another thread has the turn makes zero system calls",
          "[syscall][laws][net]") {
    REQUIRE(sodium_init() >= 0);
    std::latch holderInside{1};
    std::latch releaseHolder{1};
    std::atomic<bool> holdFirst{true};
    std::atomic<int> delivered{0};

    dish::net::SatelliteClient client(
        [&](int, const std::uint8_t*, std::size_t size, const sockaddr_in&) -> ssize_t {
            delivered.fetch_add(1, std::memory_order_relaxed);
            if (holdFirst.exchange(false, std::memory_order_acq_rel)) {
                holderInside.count_down();
                releaseHolder.wait();
            }
            return static_cast<ssize_t>(size);
        });
    REQUIRE(client.openSocket("127.0.0.1", 9));
    std::array<std::uint8_t, 32> key{};
    key.fill(0x42U);
    client.setConnectionParams({1, 2, 3, 4}, key, dish::proto::kProtocolVersion);

    // Park a thread inside sendDatagram so taken_ stays true for the entire producer burst.
    std::thread holder([&client] { client.sendReport(0, 0x1000U, 0, 0, 1, 0, 0, 0, 0); });
    holderInside.wait();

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

    releaseHolder.count_down();
    holder.join();
    client.closeSocket();

    const Calls observed = requireCalls(calls);
    CHECK(observed.sendto == 0);
    CHECK(observed.others == std::set<int>{});
    CHECK(delivered.load() == 1 + kRounds * kReportsARound);
}
