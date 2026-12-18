#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "AsyncAssetLoader.hpp"

using namespace std::chrono_literals;

namespace {
constexpr auto kWaitTimeout = 5s;

// Polls a condition the worker threads make true, failing after a timeout
// instead of hanging the test run.
template <typename Predicate>
bool WaitFor(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + kWaitTimeout;
    while (!predicate()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

// Holds a fake task until the test opens it, so task completion is pinned by
// the test rather than left to worker interleaving.
class Gate {
public:
    void Wait() {
        std::unique_lock lock(mutex_);
        openedWait_.wait(lock, [this] { return opened_; });
    }

    void Open() {
        {
            const std::scoped_lock lock(mutex_);
            opened_ = true;
        }
        openedWait_.notify_all();
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable openedWait_;
    bool opened_{false};
};
}  // namespace

TEST(AsyncAssetLoader, DeliversPayloadsAndCountsProgress) {
    AsyncAssetLoader loader;
    std::mutex mutex;
    std::vector<int> delivered;
    for (int index = 0; index < 10; ++index) {
        loader.Enqueue(
            "asset" + std::to_string(index), [index] { return index * 2; },
            [&mutex,
             &delivered](std::expected<int, std::exception_ptr> result) {
                const std::scoped_lock lock(mutex);
                EXPECT_TRUE(result.has_value());
                if (result.has_value()) {
                    delivered.push_back(*result);
                }
            });
    }

    ASSERT_TRUE(WaitFor([&] {
        loader.Poll(100);
        return loader.GetStatus().done == 10;
    }));
    const AsyncAssetLoader::Status status = loader.GetStatus();
    EXPECT_EQ(status.done, 10U);
    EXPECT_EQ(status.total, 10U);
    EXPECT_TRUE(status.label.empty());

    const std::scoped_lock lock(mutex);
    ASSERT_EQ(delivered.size(), 10U);
    // Completion order can differ from enqueue order; the set must not.
    std::sort(delivered.begin(), delivered.end());
    for (int index = 0; index < 10; ++index) {
        EXPECT_EQ(delivered[index], index * 2);
    }
}

TEST(AsyncAssetLoader, DefaultBudgetDeliversAtMostTwoPerPoll) {
    AsyncAssetLoader loader;
    std::atomic<int> delivered{0};
    for (int index = 0; index < 5; ++index) {
        loader.Enqueue(
            "asset", [index] { return index; },
            [&delivered](std::expected<int, std::exception_ptr>) {
                ++delivered;
            });
    }

    std::vector<int> gainedPerPoll;
    int frames = 0;
    while (loader.GetStatus().done < 5 && frames < 500) {
        const int before = delivered.load();
        loader.Poll();  // Default budget.
        gainedPerPoll.push_back(delivered.load() - before);
        ++frames;
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_EQ(loader.GetStatus().done, 5U);
    EXPECT_EQ(delivered.load(), 5);
    for (const int gained : gainedPerPoll) {
        // The default budget caps deliveries per frame at two.
        EXPECT_LE(gained, 2);
    }
}

TEST(AsyncAssetLoader, LabelFollowsEnqueueOrderNotCompletionOrder) {
    AsyncAssetLoader loader;
    Gate firstGate;
    Gate secondGate;
    std::mutex mutex;
    std::vector<int> delivered;
    auto record = [&mutex,
                   &delivered](std::expected<int, std::exception_ptr> result) {
        const std::scoped_lock lock(mutex);
        EXPECT_TRUE(result.has_value());
        if (result.has_value()) {
            delivered.push_back(*result);
        }
    };

    // The first two tasks are gated; the third finishes whenever the workers
    // get to it. The oldest incomplete task stays "first" no matter how the
    // workers interleave or whether "third" has already finished.
    loader.Enqueue(
        "first",
        [&firstGate] {
            firstGate.Wait();
            return 1;
        },
        record);
    loader.Enqueue(
        "second",
        [&secondGate] {
            secondGate.Wait();
            return 2;
        },
        record);
    loader.Enqueue("third", [] { return 3; }, record);
    EXPECT_EQ(loader.GetStatus().label, "first");

    firstGate.Open();
    // Once "first" is delivered, "second" is the oldest incomplete task even
    // though "third" completed first.
    ASSERT_TRUE(WaitFor([&] {
        loader.Poll(10);
        const std::scoped_lock lock(mutex);
        return std::find(delivered.begin(), delivered.end(), 1) !=
               delivered.end();
    }));
    EXPECT_EQ(loader.GetStatus().label, "second");

    secondGate.Open();
    ASSERT_TRUE(WaitFor([&] {
        loader.Poll(10);
        const std::scoped_lock lock(mutex);
        return delivered.size() == 3;
    }));
    const AsyncAssetLoader::Status status = loader.GetStatus();
    EXPECT_EQ(status.done, 3U);
    EXPECT_EQ(status.total, 3U);
    EXPECT_TRUE(status.label.empty());
}

TEST(AsyncAssetLoader, FailureReachesItsOwnCallback) {
    AsyncAssetLoader loader;
    std::mutex mutex;
    std::vector<std::string> outcomes;

    loader.Enqueue(
        "good", [] { return 42; },
        [&mutex, &outcomes](std::expected<int, std::exception_ptr> result) {
            const std::scoped_lock lock(mutex);
            EXPECT_TRUE(result.has_value());
            if (result.has_value()) {
                outcomes.push_back("good:" + std::to_string(*result));
            }
        });
    loader.Enqueue(
        "bad", []() -> int { throw std::runtime_error("decode failed"); },
        [&mutex, &outcomes](std::expected<int, std::exception_ptr> result) {
            const std::scoped_lock lock(mutex);
            if (result.has_value()) {
                outcomes.push_back("bad:unexpected-value");
            } else {
                try {
                    std::rethrow_exception(result.error());
                } catch (const std::exception& error) {
                    outcomes.push_back(std::string("bad:") + error.what());
                }
            }
        });

    ASSERT_TRUE(WaitFor([&] {
        loader.Poll(10);
        const std::scoped_lock lock(mutex);
        return outcomes.size() == 2;
    }));
    const std::scoped_lock lock(mutex);
    ASSERT_EQ(outcomes.size(), 2U);
    std::sort(outcomes.begin(), outcomes.end());
    EXPECT_EQ(outcomes[0], "bad:decode failed");
    EXPECT_EQ(outcomes[1], "good:42");
    // A failed asset still counts as progress: done reaches total.
    const AsyncAssetLoader::Status status = loader.GetStatus();
    EXPECT_EQ(status.done, 2U);
    EXPECT_EQ(status.total, 2U);
}

TEST(AsyncAssetLoader, OnDoneExceptionPropagatesOutOfPoll) {
    AsyncAssetLoader loader;
    Gate goodGate;
    std::atomic<int> delivered{0};
    // "good" is gated, so "poison" always finishes first and Poll hits the
    // throwing callback before any other result.
    loader.Enqueue(
        "poison", [] { return 1; },
        [](std::expected<int, std::exception_ptr>) {
            throw std::runtime_error("callback bug");
        });
    loader.Enqueue(
        "good",
        [&goodGate] {
            goodGate.Wait();
            return 2;
        },
        [&delivered](std::expected<int, std::exception_ptr>) { ++delivered; });

    bool threw = false;
    const auto deadline = std::chrono::steady_clock::now() + kWaitTimeout;
    while (!threw && std::chrono::steady_clock::now() < deadline) {
        try {
            loader.Poll();
        } catch (const std::runtime_error& error) {
            EXPECT_STREQ(error.what(), "callback bug");
            threw = true;
        }
        if (!threw) {
            std::this_thread::sleep_for(1ms);
        }
    }
    ASSERT_TRUE(threw);

    // The loader stays usable: the gated task completes later and a
    // subsequent Poll delivers it.
    goodGate.Open();
    ASSERT_TRUE(WaitFor([&] {
        loader.Poll(10);
        return delivered.load() == 1;
    }));
    const AsyncAssetLoader::Status status = loader.GetStatus();
    EXPECT_EQ(status.done, 2U);
    EXPECT_EQ(status.total, 2U);
}

TEST(AsyncAssetLoader, CancelDiscardsPendingAndQueuedResults) {
    AsyncAssetLoader loader;
    Gate gate;
    std::atomic<int> started{0};
    std::atomic<int> delivered{0};
    for (int index = 0; index < 6; ++index) {
        loader.Enqueue(
            "asset" + std::to_string(index),
            [&gate, &started, index] {
                ++started;
                gate.Wait();
                return index;
            },
            [&delivered](std::expected<int, std::exception_ptr>) {
                ++delivered;
            });
    }
    // At least one task is in flight. The gate holds every started worker,
    // so once all workers have taken their task `started` stops growing.
    ASSERT_TRUE(WaitFor([&] { return started.load() > 0; }));
    std::this_thread::sleep_for(50ms);
    const int startedAtCancel = started.load();

    loader.Cancel();
    // In-flight tasks cannot be interrupted; they finish when the gate opens
    // and their results are dropped. Pending tasks never start.
    gate.Open();
    std::this_thread::sleep_for(100ms);
    EXPECT_EQ(started.load(), startedAtCancel);
    EXPECT_EQ(delivered.load(), 0);

    // The loader stays reusable: Enqueue works again after Cancel.
    std::atomic<int> afterCancelDelivered{0};
    loader.Enqueue(
        "after-cancel", [] { return 7; },
        [&afterCancelDelivered](std::expected<int, std::exception_ptr>) {
            ++afterCancelDelivered;
        });
    ASSERT_TRUE(WaitFor([&] {
        loader.Poll(10);
        return afterCancelDelivered.load() == 1;
    }));
    const AsyncAssetLoader::Status status = loader.GetStatus();
    EXPECT_EQ(status.done, 1U);
    EXPECT_EQ(status.total, 1U);
    EXPECT_TRUE(status.label.empty());
}

TEST(AsyncAssetLoader, CallbackMayEnqueueMoreWork) {
    AsyncAssetLoader loader;
    std::atomic<int> delivered{0};
    loader.Enqueue(
        "first", [] { return 1; },
        [&loader, &delivered](std::expected<int, std::exception_ptr>) {
            ++delivered;
            // Re-enter the loader from a main-thread callback;
            // Poll must not hold its mutex while delivering.
            loader.Enqueue(
                "second", [] { return 2; },
                [&delivered](std::expected<int, std::exception_ptr>) {
                    ++delivered;
                });
        });

    ASSERT_TRUE(WaitFor([&] {
        loader.Poll(10);
        return delivered.load() == 2;
    }));
    const AsyncAssetLoader::Status status = loader.GetStatus();
    EXPECT_EQ(status.done, 2U);
    EXPECT_EQ(status.total, 2U);
}