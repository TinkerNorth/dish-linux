// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Most cases play a second thread on the first one: they call the queue again from inside an item's
// removal or its writing, which is where that thread would arrive. The queue never waits for the
// turn, so the inner call returns; a queue that waited would hang there.

#include "core/thread/MpscQueue.h"
#include "core/thread/TurnQueue.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <thread>
#include <utility>
#include <vector>

using dish::thread::MpscQueue;
using dish::thread::TurnQueue;
using namespace std::chrono_literals;

namespace {

constexpr std::size_t kCapacity = 8;
constexpr std::size_t kNoLimit = 1000;

using Queue = TurnQueue<MpscQueue<int, kCapacity>>;

auto writing(int value) {
    return [value](int& item) { item = value; };
}

auto into(std::vector<int>& out) {
    return [&out](const int& item) { out.push_back(item); };
}

} // namespace

TEST_CASE("an item left while nobody has the turn is taken out by the thread that left it",
          "[turn-queue]") {
    Queue queue;
    std::vector<int> out;
    REQUIRE(queue.leave(writing(1)));
    CHECK(queue.takeTurn(kNoLimit, into(out)));
    CHECK(out == std::vector<int>{1});
}

TEST_CASE("a thread that finds the turn taken goes on, and the one that has it takes its item out",
          "[turn-queue]") {
    Queue queue;
    std::vector<int> out;
    std::vector<int> outByTheSecond;
    const auto takeOut = [&](const int& item) {
        out.push_back(item);
        if (item != 1) { return; }
        CHECK(queue.leave(writing(2)));
        CHECK(queue.takeTurn(kNoLimit, into(outByTheSecond)));
    };
    REQUIRE(queue.leave(writing(1)));
    CHECK(queue.takeTurn(kNoLimit, takeOut));
    CHECK(out == std::vector<int>{1, 2});
    CHECK(outByTheSecond.empty());
}

namespace {

struct ItemWithAFollower {
    int value = 0;
    std::function<void()> followedBy;
};

// A ring that runs an item's `followedBy` in the first look that finds nothing after it: the one
// moment, between that look and the turn given back, at which no real thread can be made to arrive.
class RingWithALateArrival {
  public:
    template <typename Fill> bool push(Fill&& fill) {
        fill(items_.emplace_back());
        return true;
    }

    template <typename Use> bool consume(Use&& use) {
        if (items_.empty()) {
            if (const auto arrival = std::exchange(next_, nullptr)) { arrival(); }
            return false;
        }
        use(items_.front());
        next_ = std::move(items_.front().followedBy);
        items_.pop_front();
        return true;
    }

    bool empty() const { return items_.empty(); }

  private:
    std::deque<ItemWithAFollower> items_;
    std::function<void()> next_;
};

} // namespace

TEST_CASE("an item left after the last look and before the turn is given back is taken out too",
          "[turn-queue]") {
    TurnQueue<RingWithALateArrival> queue;
    std::vector<int> out;
    std::vector<int> outByTheSecond;
    const auto theSecondThread = [&] {
        queue.leave([](ItemWithAFollower& item) { item.value = 2; });
        CHECK(queue.takeTurn(kNoLimit, [&](const ItemWithAFollower& item) {
            outByTheSecond.push_back(item.value);
        }));
    };
    REQUIRE(queue.leave([&](ItemWithAFollower& item) { item = {1, theSecondThread}; }));
    CHECK(queue.takeTurn(kNoLimit,
                         [&](const ItemWithAFollower& item) { out.push_back(item.value); }));
    CHECK(outByTheSecond.empty());
    CHECK(out == std::vector<int>{1, 2});
}

TEST_CASE("an item whose writer is held up halfway keeps nobody waiting", "[turn-queue]") {
    Queue queue;
    std::vector<int> out;
    const bool left = queue.leave([&](int& item) {
        CHECK(queue.leave(writing(2)));
        CHECK(queue.takeTurn(kNoLimit, into(out)));
        CHECK(out.empty());
        item = 1;
    });
    REQUIRE(left);
    CHECK(queue.takeTurn(kNoLimit, into(out)));
    CHECK(out == std::vector<int>{1, 2});
}

TEST_CASE("one call takes out no more than it is asked to, and says when it left some",
          "[turn-queue]") {
    Queue queue;
    for (int i = 1; i <= 5; ++i) { REQUIRE(queue.leave(writing(i))); }
    std::vector<int> out;
    CHECK_FALSE(queue.takeTurn(3, into(out)));
    CHECK(out == std::vector<int>{1, 2, 3});

    SECTION("the next call takes out the rest") {
        CHECK(queue.takeTurn(3, into(out)));
        CHECK(out == std::vector<int>{1, 2, 3, 4, 5});
    }
    SECTION("exactly as many as it may leaves nothing to pass on") {
        CHECK(queue.takeTurn(2, into(out)));
        CHECK(out == std::vector<int>{1, 2, 3, 4, 5});
    }
}

TEST_CASE("the limit holds over items that keep arriving while the call has the turn",
          "[turn-queue]") {
    Queue queue;
    int taken = 0;
    const auto takeOut = [&](const int&) {
        ++taken;
        CHECK(queue.leave(writing(0)));
    };
    REQUIRE(queue.leave(writing(0)));
    CHECK_FALSE(queue.takeTurn(4, takeOut));
    CHECK(taken == 4);
}

TEST_CASE("the limit holds over all the turns one call takes", "[turn-queue]") {
    TurnQueue<RingWithALateArrival> queue;
    int left = 0;
    int taken = 0;
    const auto takeOut = [&](const ItemWithAFollower&) { ++taken; };
    // Each item comes after the last look of the turn that took the one before it out, so each is
    // taken out in a turn of its own.
    std::function<void()> another = [&] {
        if (++left > 10) { return; }
        CHECK(queue.leave([&](ItemWithAFollower& item) { item.followedBy = another; }));
        CHECK(queue.takeTurn(kNoLimit, takeOut));
    };
    REQUIRE(queue.leave([&](ItemWithAFollower& item) { item.followedBy = another; }));
    CHECK(queue.takeTurn(3, takeOut));
    CHECK(taken == 3);
}

TEST_CASE("a full ring refuses the item and keeps the ones it holds", "[turn-queue]") {
    Queue queue;
    for (int i = 0; i < static_cast<int>(kCapacity); ++i) { REQUIRE(queue.leave(writing(i))); }
    CHECK_FALSE(queue.leave(writing(99)));
    std::vector<int> out;
    CHECK(queue.takeTurn(kNoLimit, into(out)));
    CHECK(out == std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7});
}

TEST_CASE("a change has the ring to itself, and what is left meanwhile is taken out after it",
          "[turn-queue]") {
    Queue queue;
    std::vector<int> out;
    REQUIRE(queue.leave(writing(1)));
    const bool drained = queue.alone(
        [&](auto& ring) {
            CHECK(queue.leave(writing(2)));
            CHECK(queue.takeTurn(kNoLimit, into(out)));
            CHECK(out.empty());
            CHECK(ring.consume(into(out)));
            CHECK(out == std::vector<int>{1});
        },
        kNoLimit, into(out));
    CHECK(drained);
    CHECK(out == std::vector<int>{1, 2});
}

TEST_CASE("a change enforces the trailing drain bound and reports remaining items",
          "[turn-queue]") {
    Queue queue;
    std::vector<int> out;
    const bool drained = queue.alone(
        [&](auto&) {
            for (int i = 1; i <= 5; ++i) { CHECK(queue.leave(writing(i))); }
        },
        3, into(out));
    CHECK_FALSE(drained);
    CHECK(out == std::vector<int>{1, 2, 3});
    CHECK(queue.takeTurn(kNoLimit, into(out)));
    CHECK(out == std::vector<int>{1, 2, 3, 4, 5});
}

TEST_CASE("a change waits for the thread that has the turn", "[turn-queue]") {
    Queue queue;
    std::vector<int> out;
    std::vector<int> outByOwner;
    std::atomic<bool> changed{false};
    bool changedTooEarly = false;
    std::thread owner;
    const auto takeOut = [&](const int& item) {
        owner = std::thread([&] {
            CHECK(queue.alone([&](auto&) { changed.store(true); }, kNoLimit, into(outByOwner)));
        });
        std::this_thread::sleep_for(20ms);
        changedTooEarly = changed.load();
        out.push_back(item);
    };
    REQUIRE(queue.leave(writing(1)));
    CHECK(queue.takeTurn(kNoLimit, takeOut));
    owner.join();
    CHECK_FALSE(changedTooEarly);
    CHECK(changed.load());
    CHECK(out == std::vector<int>{1});
    CHECK(outByOwner.empty());
}

namespace {

constexpr int kRounds = 200'000;

struct Numbered {
    std::size_t thread = 0;
    int number = 0;
};

// Two threads that meet once a round: each leaves an item and takes its turn, and the round is over
// when both calls have returned. What the one with the turn writes is plain memory, so only the
// queue's own ordering keeps the two apart, and ThreadSanitizer says so if it does not.
class TwoThreads {
  public:
    void run() {
        std::thread second([this] {
            for (int n = 0; n < kRounds; ++n) {
                await(firstAt_, n + 1);
                call(1, n);
                secondAt_.store(n + 1, std::memory_order_release);
            }
        });
        for (int n = 0; n < kRounds; ++n) {
            firstAt_.store(n + 1, std::memory_order_release);
            call(0, n);
            await(secondAt_, n + 1);
            if (out_[0] != n + 1 || out_[1] != n + 1) { ++roundsWithAnItemLeft_; }
        }
        second.join();
    }

    int roundsWithAnItemLeft() const { return roundsWithAnItemLeft_; }
    bool eachInItsOwnOrder() const { return inOrder_; }

  private:
    static void await(const std::atomic<int>& at, int round) {
        while (at.load(std::memory_order_acquire) != round) { std::this_thread::yield(); }
    }

    void call(std::size_t thread, int number) {
        queue_.leave([=](Numbered& item) { item = {thread, number}; });
        if (!queue_.takeTurn(kNoLimit, [this](const Numbered& item) {
                inOrder_ = inOrder_ && item.number == out_[item.thread];
                ++out_[item.thread];
            })) {
            inOrder_ = false;
        }
    }

    TurnQueue<MpscQueue<Numbered, kCapacity>> queue_;
    std::array<int, 2> out_{};
    bool inOrder_ = true;
    std::atomic<int> firstAt_{0};
    std::atomic<int> secondAt_{0};
    int roundsWithAnItemLeft_ = 0;
};

} // namespace

// An item still in the ring once both calls have returned would lie there until the next one, which
// may never come. An optimised build finds a turn given back by a plain store within a few hundred
// rounds, on x86 too.
TEST_CASE("nothing is left lying once every call has returned", "[turn-queue]") {
    TwoThreads threads;
    threads.run();
    CHECK(threads.roundsWithAnItemLeft() == 0);
    CHECK(threads.eachInItsOwnOrder());
}

TEST_CASE("takeTurn calls finish once per acquired batch that consumed items", "[turn-queue]") {
    Queue queue;
    int flushes = 0;
    std::vector<int> out;

    // Empty ring: finish is not invoked.
    CHECK(queue.takeTurn(kNoLimit, into(out), [&flushes]() noexcept { ++flushes; }));
    CHECK(flushes == 0);
    CHECK(out.empty());

    // Batch of 5 items coalesces into exactly one finish call.
    for (int i = 1; i <= 5; ++i) { REQUIRE(queue.leave(writing(i))); }
    CHECK(queue.takeTurn(kNoLimit, into(out), [&flushes]() noexcept { ++flushes; }));
    CHECK(flushes == 1);
    CHECK(out == std::vector<int>{1, 2, 3, 4, 5});
}

TEST_CASE("takeTurn accounts weighted items against the turn bound", "[turn-queue]") {
    Queue queue;
    // Negative values represent a 2-packet atomic command (like Moonlight Replug).
    REQUIRE(queue.leave(writing(1)));
    REQUIRE(queue.leave(writing(-2)));
    REQUIRE(queue.leave(writing(3)));
    REQUIRE(queue.leave(writing(4)));

    std::vector<int> out;
    int flushes = 0;
    // Bound of 3: item 1 (weight 1 -> total 1) + item -2 (weight 2 -> total 3) stops at 3,
    // flushes once, and reports that items 3 and 4 remain.
    CHECK_FALSE(queue.takeTurn(
        3,
        [&out](const int& v) noexcept -> std::size_t {
            out.push_back(v);
            return v < 0 ? 2U : 1U;
        },
        [&flushes]() noexcept { ++flushes; }));
    CHECK(flushes == 1);
    CHECK(out == std::vector<int>{1, -2});

    CHECK(queue.takeTurn(
        3,
        [&out](const int& v) noexcept -> std::size_t {
            out.push_back(v);
            return v < 0 ? 2U : 1U;
        },
        [&flushes]() noexcept { ++flushes; }));
    CHECK(flushes == 2);
    CHECK(out == std::vector<int>{1, -2, 3, 4});
}
