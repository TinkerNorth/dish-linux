// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Who sends a datagram, when, and under which key, with the system call played by the test:
// `during` runs inside it, so a case can hold a thread there or have others arrive while it is
// there. The same path over a real socket is test_satellite_client_send_path.cpp.

#include "Network/SatelliteSender.h"
#include "core/Bits.h"
#include "core/diagnostics/WireCounters.h"
#include "core/model/Protocol.h"
#include "core/wire/SessionCrypto.h"
#include "satellite_client_test_access.h"

#include <catch2/catch_test_macros.hpp>

#include <arpa/inet.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <latch>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using dish::net::SatelliteSender;
using namespace std::chrono_literals;
namespace bits = dish::bits;
namespace proto = dish::proto;

namespace {

using Key = std::array<std::uint8_t, dish::wire::kCryptoKeySize>;
using Token = std::array<std::uint8_t, 4>;

constexpr Token kToken{0x11, 0x22, 0x33, 0x44};
constexpr int kSocket = 41;
constexpr int kOtherSocket = 42;
constexpr std::uint16_t kPort = 9876;
constexpr std::uint16_t kOtherPort = 9877;
constexpr std::size_t kHeader = 8;
constexpr std::size_t kInnerHeader = 4;
// Only a broken build waits this long.
constexpr auto kNever = 10s;
constexpr auto kLongEnoughToMisbehave = 20ms;

Key keyOf(int n) {
    Key key{};
    key.fill(static_cast<std::uint8_t>(n));
    return key;
}

sockaddr_in addressOf(std::uint16_t port) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return to;
}

template <typename Done> bool soon(const Done& done) {
    const auto deadline = std::chrono::steady_clock::now() + kNever;
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline) { return false; }
        std::this_thread::sleep_for(100us);
    }
    return true;
}

struct Handed {
    std::thread::id by;
    int socket = -1;
    std::uint16_t port = 0;
    std::vector<std::uint8_t> datagram;
};

// What a datagram says once it is opened: the report's own number, under the counter it left with.
struct Opened {
    std::uint32_t counter = 0;
    std::uint32_t report = 0;
    bool operator==(const Opened&) const = default;
};

std::optional<Opened> openWith(const Key& key, const std::vector<std::uint8_t>& datagram) {
    std::array<std::uint8_t, proto::kUdpDatagramMaxBytes> plain{};
    unsigned long long size = 0;
    const std::uint32_t counter = bits::loadBe32(datagram.data() + 4);
    const bool opens = dish::wire::decryptPacket(
        key.data(), dish::wire::kDirClientToServer, counter, bits::loadBe32(datagram.data()),
        datagram.data() + kHeader, datagram.size() - kHeader, plain.data(), &size);
    if (!opens || size != kInnerHeader + 4) { return std::nullopt; }
    return Opened{counter, bits::loadBe32(plain.data() + kInnerHeader)};
}

// The system's side of a send, as the test plays it.
class System {
  public:
    // Runs inside the first system call, on the thread that makes it.
    std::function<void()> duringTheFirst;
    std::atomic<int> refusals{0};

    SatelliteSender::SendDatagram sendto() {
        return [this](int socket, const std::uint8_t* datagram, std::size_t size,
                      const sockaddr_in& to) { return take(socket, datagram, size, to); };
    }

    std::vector<Handed> handed() const {
        const std::lock_guard lock(mtx_);
        return handed_;
    }
    std::size_t count() const { return handed().size(); }
    void clear() {
        const std::lock_guard lock(mtx_);
        handed_.clear();
    }

  private:
    ssize_t take(int socket, const std::uint8_t* datagram, std::size_t size,
                 const sockaddr_in& to) {
        if (refusals.load() > 0) {
            refusals.fetch_sub(1);
            errno = EAGAIN;
            return -1;
        }
        bool isFirst = false;
        {
            const std::lock_guard lock(mtx_);
            isFirst = handed_.empty();
            handed_.push_back({std::this_thread::get_id(), socket, ntohs(to.sin_port),
                               std::vector<std::uint8_t>(datagram, datagram + size)});
        }
        if (isFirst && duringTheFirst) { duringTheFirst(); }
        return static_cast<ssize_t>(size);
    }

    mutable std::mutex mtx_;
    std::vector<Handed> handed_;
};

struct Rig {
    System system;
    dish::diagnostics::WireCounters counters;
    SatelliteSender sender{counters, system.sendto()};

    Rig() {
        sender.rekey(kToken, keyOf(1));
        sender.open(kSocket, addressOf(kPort));
    }

    bool reportIn(std::uint32_t session, std::uint32_t report) {
        std::array<std::uint8_t, 4> body{};
        bits::storeBe32(body.data(), report);
        return sender.send(session, proto::kMsgInput, nullptr, 0, body.data(), body.size());
    }
    bool report(std::uint32_t number) { return reportIn(sender.session(), number); }

    std::vector<Opened> openedWith(const Key& key) const {
        std::vector<Opened> out;
        for (const Handed& h : system.handed()) {
            if (const auto opened = openWith(key, h.datagram)) { out.push_back(*opened); }
        }
        return out;
    }
};

std::vector<Opened> numbered(std::uint32_t first, std::uint32_t last) {
    std::vector<Opened> out;
    for (std::uint32_t n = first; n <= last; ++n) { out.push_back({n, n}); }
    return out;
}

// A thread that is inside its first system call and stays there until it is let go: the scheduler
// has taken it off the processor in the middle of it.
class HeldInItsSystemCall {
  public:
    explicit HeldInItsSystemCall(Rig& rig) {
        rig.system.duringTheFirst = [this] {
            inside_.count_down();
            letGo_.wait();
        };
        thread_ = std::thread([&rig] { rig.report(1); });
        inside_.wait();
    }
    ~HeldInItsSystemCall() { letGo(); }
    HeldInItsSystemCall(const HeldInItsSystemCall&) = delete;
    HeldInItsSystemCall& operator=(const HeldInItsSystemCall&) = delete;
    HeldInItsSystemCall(HeldInItsSystemCall&&) = delete;
    HeldInItsSystemCall& operator=(HeldInItsSystemCall&&) = delete;

    std::thread::id id() const { return thread_.get_id(); }

    // Returns once the thread's own call has.
    void letGo() {
        if (!thread_.joinable()) { return; }
        letGo_.count_down();
        thread_.join();
    }

  private:
    std::latch inside_{1};
    std::latch letGo_{1};
    std::thread thread_;
};

// Runs one call on a thread of its own and says whether it has returned.
class Call {
  public:
    explicit Call(std::function<void()> body)
        : thread_([this, call = std::move(body)] {
              call();
              returned_.store(true);
          }) {}
    ~Call() { thread_.join(); }
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;
    Call(Call&&) = delete;
    Call& operator=(Call&&) = delete;

    bool returned() const { return returned_.load(); }
    bool returnsSoon() const {
        return soon([this] { return returned(); });
    }

  private:
    std::atomic<bool> returned_{false};
    std::thread thread_;
};

} // namespace

TEST_CASE("when a report's call returns the thread that made it has handed it to the system",
          "[satellite-sender]") {
    Rig rig;
    REQUIRE(rig.report(1));
    const auto handed = rig.system.handed();
    REQUIRE(handed.size() == 1);
    CHECK(handed[0].by == std::this_thread::get_id());
    CHECK(handed[0].socket == kSocket);
    CHECK(handed[0].port == kPort);
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, 1));
}

TEST_CASE("a report never waits for a thread held up inside its system call, which then sends it",
          "[satellite-sender]") {
    Rig rig;
    HeldInItsSystemCall holder(rig);
    const auto holderId = holder.id();
    {
        const Call second([&rig] { rig.report(2); });
        CHECK(second.returnsSoon());
        CHECK(rig.system.count() == 1);
        holder.letGo();
    }
    const auto handed = rig.system.handed();
    REQUIRE(handed.size() == 2);
    CHECK(handed[1].by == holderId);
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, 2));
}

namespace {

constexpr auto kMost = static_cast<std::uint32_t>(SatelliteSender::kMostPerCall);

std::size_t handedBy(const std::vector<Handed>& handed, std::thread::id id) {
    return static_cast<std::size_t>(
        std::count_if(handed.begin(), handed.end(), [id](const Handed& h) { return h.by == id; }));
}

} // namespace

TEST_CASE("a thread sends what others left while it was sending, up to its bound",
          "[satellite-sender]") {
    Rig rig;
    rig.system.duringTheFirst = [&rig] {
        for (std::uint32_t n = 2; n <= kMost; ++n) { rig.report(n); }
    };
    REQUIRE(rig.report(1));
    CHECK(handedBy(rig.system.handed(), std::this_thread::get_id()) == kMost);
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, kMost));
}

TEST_CASE("past its bound a thread leaves the rest to the sender thread, which needs no report",
          "[satellite-sender]") {
    constexpr std::uint32_t kAll = kMost * 3;
    Rig rig;
    rig.system.duringTheFirst = [&rig] {
        for (std::uint32_t n = 2; n <= kAll; ++n) { rig.report(n); }
    };
    REQUIRE(rig.report(1));
    const auto byThisThread = handedBy(rig.system.handed(), std::this_thread::get_id());
    CHECK(byThisThread == kMost);
    CHECK(soon([&rig] { return rig.system.count() == kAll; }));
    CHECK(handedBy(rig.system.handed(), std::this_thread::get_id()) == byThisThread);
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, kAll));
}

TEST_CASE("a report that finds the ring full is refused, and every one before it leaves",
          "[satellite-sender]") {
    Rig rig;
    std::uint32_t accepted = 1;
    rig.system.duringTheFirst = [&] {
        while (rig.report(accepted + 1)) { ++accepted; }
    };
    REQUIRE(rig.report(1));
    CHECK(accepted > kMost);
    CHECK(soon([&] { return rig.system.count() == accepted; }));
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, accepted));
    CHECK(rig.report(accepted + 1));
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, accepted + 1));
}

TEST_CASE(
    "a re-key waits for a thread inside its system call and for what that thread goes on to send",
    "[satellite-sender]") {
    Rig rig;
    HeldInItsSystemCall holder(rig);
    CHECK(rig.report(2));
    {
        const Call rekey([&rig] { rig.sender.rekey(kToken, keyOf(2)); });
        std::this_thread::sleep_for(kLongEnoughToMisbehave);
        CHECK_FALSE(rekey.returned());
        holder.letGo();
    }
    CHECK(rig.report(3));
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, 2));
    CHECK(rig.openedWith(keyOf(2)) == std::vector<Opened>{{1, 3}});
}

TEST_CASE("a report made before a re-key is dropped, never sealed under the key that followed",
          "[satellite-sender]") {
    Rig rig;
    const std::uint32_t before = rig.sender.session();
    rig.sender.rekey(kToken, keyOf(2));
    rig.reportIn(before, 1);
    CHECK(rig.system.count() == 0);
    CHECK(rig.report(2));
    CHECK(rig.openedWith(keyOf(2)) == std::vector<Opened>{{1, 2}});
}

TEST_CASE("a close waits for a thread inside its system call, and nothing is sent after it",
          "[satellite-sender]") {
    Rig rig;
    HeldInItsSystemCall holder(rig);
    CHECK(rig.report(2));
    {
        const Call close([&rig] { rig.sender.close(); });
        std::this_thread::sleep_for(kLongEnoughToMisbehave);
        CHECK_FALSE(close.returned());
        holder.letGo();
    }
    CHECK_FALSE(rig.report(3));
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, 2));
}

TEST_CASE("a close sends what was left before it", "[satellite-sender]") {
    constexpr std::uint32_t kAll = kMost * 20;
    Rig rig;
    rig.system.duringTheFirst = [&rig] {
        for (std::uint32_t n = 2; n <= kAll; ++n) { rig.report(n); }
    };
    REQUIRE(rig.report(1));
    rig.sender.close();
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, kAll));
}

TEST_CASE("a socket change comes after what was left for the old one, and the counters go on",
          "[satellite-sender]") {
    Rig rig;
    HeldInItsSystemCall holder(rig);
    CHECK(rig.report(2));
    {
        const Call open([&rig] { rig.sender.open(kOtherSocket, addressOf(kOtherPort)); });
        std::this_thread::sleep_for(kLongEnoughToMisbehave);
        CHECK_FALSE(open.returned());
        holder.letGo();
    }
    CHECK(rig.report(3));
    const auto handed = rig.system.handed();
    REQUIRE(handed.size() == 3);
    CHECK(handed[0].socket == kSocket);
    CHECK(handed[1].socket == kSocket);
    CHECK(handed[2].socket == kOtherSocket);
    CHECK(handed[2].port == kOtherPort);
    CHECK(rig.openedWith(keyOf(1)) == numbered(1, 3));
}

TEST_CASE("a datagram the system refuses is gone with its counter value, and is not counted",
          "[satellite-sender]") {
    Rig rig;
    rig.system.refusals.store(1);
    CHECK(rig.report(1));
    CHECK(rig.report(2));
    CHECK(rig.openedWith(keyOf(1)) == std::vector<Opened>{{2, 2}});
    const auto input = static_cast<std::size_t>(dish::diagnostics::SentKind::Input);
    CHECK(rig.counters.counts().sent[input] == 1);
}

namespace {

std::set<std::string> threadsNow() {
    std::set<std::string> ids;
    for (const auto& task : std::filesystem::directory_iterator("/proc/self/task")) {
        ids.insert(task.path().filename().string());
    }
    return ids;
}

// How often the kernel has taken the thread off a processor: it moves whenever the thread has run.
long timesSwitchedOut(const std::string& thread) {
    std::ifstream status("/proc/self/task/" + thread + "/status");
    long total = 0;
    for (std::string line; std::getline(status, line);) {
        if (line.find("ctxt_switches:") == std::string::npos) { continue; }
        total += std::stol(line.substr(line.find(':') + 1));
    }
    return total;
}

} // namespace

TEST_CASE("the sender thread sleeps until a thread leaves it something past its bound",
          "[satellite-sender]") {
    Rig rig;
    rig.sender.close();
    const auto before = threadsNow();
    rig.sender.open(kSocket, addressOf(kPort));
    std::string senderThread;
    for (const std::string& id : threadsNow()) {
        if (before.count(id) == 0) { senderThread = id; }
    }
    REQUIRE_FALSE(senderThread.empty());
    long asleepAt = -1;
    REQUIRE(soon([&] {
        const long last = std::exchange(asleepAt, timesSwitchedOut(senderThread));
        std::this_thread::sleep_for(kLongEnoughToMisbehave);
        return asleepAt > 0 && asleepAt == last;
    }));

    for (std::uint32_t n = 1; n <= 1000; ++n) { rig.report(n); }
    std::this_thread::sleep_for(kLongEnoughToMisbehave * 10);
    CHECK(timesSwitchedOut(senderThread) == asleepAt);
}

TEST_CASE("open without rekey refuses sends and transmits nothing under the all-zeros key",
          "[satellite-sender]") {
    System system;
    dish::diagnostics::WireCounters counters;
    SatelliteSender sender{counters, system.sendto()};
    sender.open(kSocket, addressOf(kPort));

    CHECK(sender.session() == 0U);
    std::array<std::uint8_t, 4> body{};
    bits::storeBe32(body.data(), 1U);
    CHECK_FALSE(
        sender.send(sender.session(), proto::kMsgInput, nullptr, 0, body.data(), body.size()));
    CHECK_FALSE(sender.sendDeferred(sender.session(), proto::kMsgInput, nullptr, 0, body.data(),
                                    body.size()));
    // Defense in depth: even a fabricated non-zero session before the first rekey must never seal
    // or transmit under the all-zeros key.
    CHECK(sender.send(1U, proto::kMsgInput, nullptr, 0, body.data(), body.size()));
    CHECK(system.count() == 0);
    CHECK(sender.nextCounter() == 1U);

    sender.rekey(kToken, keyOf(1));
    CHECK(sender.session() != 0U);
    CHECK(sender.send(sender.session(), proto::kMsgInput, nullptr, 0, body.data(), body.size()));
    const auto handed = system.handed();
    REQUIRE(handed.size() == 1);
    const auto opened = openWith(keyOf(1), handed[0].datagram);
    REQUIRE(opened.has_value());
    CHECK(*opened == Opened{1, 1});
}

TEST_CASE("destroying a sender wipes its session key from memory", "[satellite-sender]") {
    System system;
    dish::diagnostics::WireCounters counters;
    Key secret{};
    for (std::size_t i = 0; i < secret.size(); ++i) {
        secret[i] = static_cast<std::uint8_t>(0xA1U + i);
    }

    alignas(SatelliteSender) std::array<unsigned char, sizeof(SatelliteSender)> storage{};
    auto* sender = new (storage.data()) SatelliteSender(counters, system.sendto());
    sender->rekey(kToken, secret);

    const auto found = std::search(storage.begin(), storage.end(), secret.begin(), secret.end());
    REQUIRE(found != storage.end());
    const auto keyOffset = static_cast<std::size_t>(found - storage.begin());

    // close() preserves the key across socket re-opens; only destruction wipes it.
    sender->close();
    CHECK(std::equal(secret.begin(), secret.end(),
                     storage.begin() + static_cast<std::ptrdiff_t>(keyOffset)));

    sender->~SatelliteSender();
    const bool allZero =
        std::all_of(storage.begin() + static_cast<std::ptrdiff_t>(keyOffset),
                    storage.begin() + static_cast<std::ptrdiff_t>(keyOffset + secret.size()),
                    [](unsigned char b) { return b == 0U; });
    CHECK(allZero);
}

TEST_CASE("pre-close stragglers and >8 residual items across close then open transmit nothing",
          "[satellite-sender]") {
    Rig rig;
    const std::uint32_t beforeClose = rig.sender.session();
    rig.sender.close();

    // Simulate >kMostPerCall pre-close stragglers that passed open_.load() before close() and
    // finished leave() into the ring after close() returned.
    constexpr std::uint32_t kStale = kMost * 3;
    for (std::uint32_t n = 1; n <= kStale; ++n) {
        std::array<std::uint8_t, 4> body{};
        bits::storeBe32(body.data(), n);
        REQUIRE(dish::net::SatelliteClientTestAccess::leaveInRing(
            rig.sender, beforeClose, proto::kMsgInput, body.data(), body.size()));
    }

    // Re-open on a new socket without rekey(): residual ring items must be discarded, and any late
    // straggler still carrying the pre-close session must also be dropped.
    rig.sender.open(kOtherSocket, addressOf(kOtherPort));
    CHECK(rig.system.count() == 0);
    CHECK(rig.reportIn(beforeClose, kStale + 1));
    CHECK(rig.system.count() == 0);

    REQUIRE(rig.report(99));
    const auto handed = rig.system.handed();
    REQUIRE(handed.size() == 1);
    CHECK(handed[0].socket == kOtherSocket);
    CHECK(handed[0].port == kOtherPort);
    CHECK(rig.openedWith(keyOf(1)) == std::vector<Opened>{{1, 99}});
}

TEST_CASE("repeated open/close cycles after bursts drain handover tokens and avoid spurious wakes",
          "[satellite-sender]") {
    Rig rig;
    for (int cycle = 0; cycle < 5; ++cycle) {
        rig.system.clear();
        rig.system.duringTheFirst = [&rig] {
            for (std::uint32_t n = 2; n <= kMost * 3; ++n) {
                std::array<std::uint8_t, 4> body{};
                bits::storeBe32(body.data(), n);
                static_cast<void>(rig.sender.sendDeferred(rig.sender.session(), proto::kMsgInput,
                                                          nullptr, 0, body.data(), body.size()));
            }
        };
        REQUIRE(rig.report(1));
        rig.sender.close();
        CHECK_FALSE(dish::net::SatelliteClientTestAccess::tryAcquireHandover(rig.sender));
        rig.system.duringTheFirst = nullptr;
        rig.sender.open(kSocket, addressOf(kPort));
    }

    rig.sender.close();
    CHECK_FALSE(dish::net::SatelliteClientTestAccess::tryAcquireHandover(rig.sender));
    const auto before = threadsNow();
    rig.sender.open(kSocket, addressOf(kPort));
    std::string senderThread;
    for (const std::string& id : threadsNow()) {
        if (before.count(id) == 0) { senderThread = id; }
    }
    REQUIRE_FALSE(senderThread.empty());
    long asleepAt = -1;
    REQUIRE(soon([&] {
        const long last = std::exchange(asleepAt, timesSwitchedOut(senderThread));
        std::this_thread::sleep_for(kLongEnoughToMisbehave);
        return asleepAt > 0 && asleepAt == last;
    }));

    for (std::uint32_t n = 1; n <= 500; ++n) { REQUIRE(rig.report(n)); }
    std::this_thread::sleep_for(kLongEnoughToMisbehave * 10);
    CHECK(timesSwitchedOut(senderThread) == asleepAt);
}

TEST_CASE("rekey discards >8 queued old-session items immediately without waking the sender thread",
          "[satellite-sender]") {
    Rig rig;
    rig.sender.close();
    const auto before = threadsNow();
    rig.sender.open(kSocket, addressOf(kPort));
    std::string senderThread;
    for (const std::string& id : threadsNow()) {
        if (before.count(id) == 0) { senderThread = id; }
    }
    REQUIRE_FALSE(senderThread.empty());
    long asleepAt = -1;
    REQUIRE(soon([&] {
        const long last = std::exchange(asleepAt, timesSwitchedOut(senderThread));
        std::this_thread::sleep_for(kLongEnoughToMisbehave);
        return asleepAt > 0 && asleepAt == last;
    }));

    const std::uint32_t oldSession = rig.sender.session();
    constexpr std::uint32_t kStale = kMost * 3;
    for (std::uint32_t n = 1; n <= kStale; ++n) {
        std::array<std::uint8_t, 4> body{};
        bits::storeBe32(body.data(), n);
        REQUIRE(dish::net::SatelliteClientTestAccess::leaveInRing(
            rig.sender, oldSession, proto::kMsgInput, body.data(), body.size()));
    }

    rig.sender.rekey(kToken, keyOf(2));
    std::this_thread::sleep_for(kLongEnoughToMisbehave * 5);
    CHECK(rig.system.count() == 0);
    CHECK(timesSwitchedOut(senderThread) == asleepAt);

    REQUIRE(rig.report(1));
    CHECK(rig.openedWith(keyOf(1)).empty());
    CHECK(rig.openedWith(keyOf(2)) == std::vector<Opened>{{1, 1}});
    CHECK(timesSwitchedOut(senderThread) == asleepAt);
}

TEST_CASE("sendDeferred hands off to the sender thread without taking the turn on the caller",
          "[satellite-sender]") {
    SECTION("on an idle sender, the sender thread seals and sends the datagram") {
        Rig rig;
        const auto callerId = std::this_thread::get_id();
        std::array<std::uint8_t, 4> body{};
        bits::storeBe32(body.data(), 1U);
        REQUIRE(rig.sender.sendDeferred(rig.sender.session(), proto::kMsgInput, nullptr, 0,
                                        body.data(), body.size()));
        REQUIRE(soon([&rig] { return rig.system.count() == 1; }));
        const auto handed = rig.system.handed();
        REQUIRE(handed.size() == 1);
        CHECK(handed[0].by != callerId);
        CHECK(rig.openedWith(keyOf(1)) == numbered(1, 1));
    }

    SECTION("under contention, sendDeferred returns immediately and the datagram leaves in order") {
        Rig rig;
        HeldInItsSystemCall holder(rig);
        std::array<std::uint8_t, 4> body{};
        bits::storeBe32(body.data(), 2U);
        {
            const Call deferred([&rig, body] {
                CHECK(rig.sender.sendDeferred(rig.sender.session(), proto::kMsgInput, nullptr, 0,
                                              body.data(), body.size()));
            });
            CHECK(deferred.returnsSoon());
            holder.letGo();
        }
        REQUIRE(soon([&rig] { return rig.system.count() == 2; }));
        CHECK(rig.openedWith(keyOf(1)) == numbered(1, 2));
    }
}

TEST_CASE("oversize payloads and null buffers are refused, and rekey resets the log latch",
          "[satellite-sender]") {
    Rig rig;
    CHECK_FALSE(rig.sender.send(rig.sender.session(), proto::kMsgInput, nullptr, 1, nullptr, 0));
    CHECK_FALSE(rig.sender.send(rig.sender.session(), proto::kMsgInput, nullptr, 0, nullptr, 1));

    const std::vector<std::uint8_t> huge(proto::kUdpMaxInnerPayloadBytes + 1U, 0xABU);
    CHECK_FALSE(dish::net::SatelliteClientTestAccess::oversizeLogged(rig.sender));
    CHECK_FALSE(rig.sender.send(rig.sender.session(), proto::kMsgInput, nullptr, 0, huge.data(),
                                huge.size()));
    CHECK(dish::net::SatelliteClientTestAccess::oversizeLogged(rig.sender));
    CHECK(rig.system.count() == 0);

    rig.sender.rekey(kToken, keyOf(2));
    CHECK_FALSE(dish::net::SatelliteClientTestAccess::oversizeLogged(rig.sender));
}

namespace {

constexpr std::uint32_t kProducers = 3;
constexpr std::uint32_t kReportsAfterTheLastKey = 200;
constexpr int kKeys = 40;

// Producers that report as fast as they can while the owner re-keys, and every datagram that left.
// What the thread with the turn writes is plain memory on purpose: ThreadSanitizer is the judge of
// whether two threads ever have it at once.
class Crossfire {
  public:
    void run() {
        sender_.rekey(kToken, keyOf(1));
        sender_.open(kSocket, addressOf(kPort));
        std::vector<std::thread> producers;
        for (std::uint32_t p = 0; p < kProducers; ++p) {
            producers.emplace_back([this, p] { produce(p); });
        }
        for (int key = 2; key <= kKeys; ++key) {
            std::this_thread::sleep_for(500us);
            sender_.rekey(kToken, keyOf(key));
        }
        lastKeyIsIn_.store(true);
        for (std::thread& producer : producers) { producer.join(); }
        sender_.close();
    }

    const std::vector<std::vector<std::uint8_t>>& datagrams() const { return datagrams_; }
    bool overlapped() const { return overlapped_; }
    std::uint32_t lastReportOf(std::uint32_t producer) const { return last_[producer]; }

  private:
    void produce(std::uint32_t producer) {
        std::uint32_t n = 0;
        while (!lastKeyIsIn_.load()) { report(producer, ++n); }
        for (std::uint32_t i = 0; i < kReportsAfterTheLastKey; ++i) { report(producer, ++n); }
        last_[producer] = n;
    }

    // Again until the ring has room: a refused report is not one the run may lose.
    void report(std::uint32_t producer, std::uint32_t n) {
        std::array<std::uint8_t, 4> body{};
        bits::storeBe32(body.data(), (producer << 24U) | n);
        while (!sender_.send(sender_.session(), proto::kMsgInput, nullptr, 0, body.data(),
                             body.size())) {
            std::this_thread::yield();
        }
    }

    ssize_t take(const std::uint8_t* datagram, std::size_t size) {
        overlapped_ = overlapped_ || inside_;
        inside_ = true;
        datagrams_.emplace_back(datagram, datagram + size);
        inside_ = false;
        return static_cast<ssize_t>(size);
    }

    dish::diagnostics::WireCounters counters_;
    std::vector<std::vector<std::uint8_t>> datagrams_;
    bool inside_ = false;
    bool overlapped_ = false;
    std::atomic<bool> lastKeyIsIn_{false};
    std::array<std::uint32_t, kProducers> last_{};
    SatelliteSender sender_{counters_, [this](int, const std::uint8_t* datagram, std::size_t size,
                                              const sockaddr_in&) { return take(datagram, size); }};
};

} // namespace

TEST_CASE("under crossfire each key's counters leave as 1, 2, 3 and each producer's reports in "
          "their order, to the last one",
          "[satellite-sender]") {
    Crossfire crossfire;
    crossfire.run();
    CHECK_FALSE(crossfire.overlapped());

    int key = 1;
    std::uint32_t counter = 0;
    std::array<std::uint32_t, kProducers> reached{};
    std::size_t outOfTurn = 0;
    for (const auto& datagram : crossfire.datagrams()) {
        auto opened = openWith(keyOf(key), datagram);
        while (!opened.has_value() && key < kKeys) {
            counter = 0;
            opened = openWith(keyOf(++key), datagram);
        }
        REQUIRE(opened.has_value());
        const std::uint32_t producer = opened->report >> 24U;
        const std::uint32_t report = opened->report & 0xFFFFFFU;
        const bool isNext = opened->counter == counter + 1 && report > reached[producer];
        if (!isNext) { ++outOfTurn; }
        counter = opened->counter;
        reached[producer] = report;
    }
    CHECK(outOfTurn == 0);
    CHECK(key == kKeys);
    for (std::uint32_t p = 0; p < kProducers; ++p) {
        CHECK(reached[p] == crossfire.lastReportOf(p));
    }
}
