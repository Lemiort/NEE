#include "AsyncAssetLoader.hpp"

#include <algorithm>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

AsyncAssetLoader::AsyncAssetLoader() {
    const unsigned int concurrency = std::thread::hardware_concurrency();
    poolSize_ = std::min<std::size_t>(
        kMaxPoolSize,
        concurrency > 0 ? static_cast<std::size_t>(concurrency) : 1);
    workers_.reserve(poolSize_);
    for (std::size_t index = 0; index < poolSize_; ++index) {
        workers_.emplace_back([this](const std::stop_token& stopToken) {
            while (!stopToken.stop_requested()) {
                PendingTask task;
                {
                    std::unique_lock lock(mutex_);
                    // The pool stops starting tasks while started-but-
                    // undelivered results pile up (capped at twice the pool
                    // size), so a stalled render loop cannot accumulate
                    // decoded payloads in the queue.
                    wake_.wait(lock, stopToken, [this] {
                        return !pending_.empty() && CanStartTaskLocked();
                    });
                    if (stopToken.stop_requested()) {
                        break;
                    }
                    task = std::move(pending_.front());
                    pending_.erase(pending_.begin());
                    running_.emplace_back(task.sequence, task.label);
                }
                // The task runs outside the mutex and reports back through
                // CompleteTask.
                task.start();
            }
        });
    }
}

AsyncAssetLoader::~AsyncAssetLoader() {
    for (std::jthread& worker : workers_) {
        worker.request_stop();
    }
    // Destroying the workers joins them in declaration order; a join may
    // still wait for a running decode because in-flight tasks cannot be
    // interrupted.
    workers_.clear();
}

void AsyncAssetLoader::Poll(std::size_t budget) {
    for (std::size_t index = 0; index < budget; ++index) {
        Delivery delivery;
        {
            const std::scoped_lock lock(mutex_);
            if (results_.empty()) {
                return;
            }
            delivery = std::move(results_.front());
            results_.erase(results_.begin());
            ++done_;
            // Delivering is the only way start capacity is freed, so a worker
            // blocked on the cap can only wake up here. Notify before running
            // the callback: the callback may throw and skip the rest of Poll.
            wake_.notify_all();
        }
        // Called without the mutex: an onDone callback runs app code that may
        // call back into the loader. An exception thrown by the callback
        // propagates out of Poll; the remaining results wait for the next
        // call.
        delivery();
    }
}

AsyncAssetLoader::Status AsyncAssetLoader::GetStatus() const {
    const std::scoped_lock lock(mutex_);
    Status status;
    status.done = done_;
    status.total = total_;
    if (!running_.empty()) {
        // The oldest in-flight task by enqueue order; anything still queued
        // was enqueued after it.
        const auto oldest =
            std::min_element(running_.begin(), running_.end(),
                             [](const auto& left, const auto& right) {
                                 return left.first < right.first;
                             });
        status.label = oldest->second;
    } else if (!pending_.empty()) {
        status.label = pending_.front().label;
    }
    return status;
}

void AsyncAssetLoader::Cancel() {
    const std::scoped_lock lock(mutex_);
    // Bumped first so results of tasks that were in flight are dropped when
    // they finish; a cancelled task's onDone never runs. Clearing running_
    // keeps cancelled tasks out of the status label; their payloads are
    // dropped anyway, so the start cap stays honest.
    ++generation_;
    pending_.clear();
    results_.clear();
    running_.clear();
    // Discarded tasks are no longer progress; the loader starts a fresh
    // generation for the next Enqueue.
    done_ = 0;
    total_ = 0;
}

bool AsyncAssetLoader::CanStartTaskLocked() const {
    // Started-but-undelivered counts in-flight tasks and queued results; the
    // cap is twice the pool size, so a stalled render loop cannot pile
    // undelivered payloads up without bound.
    return running_.size() + results_.size() < poolSize_ * 2;
}

void AsyncAssetLoader::CompleteTask(std::uint64_t sequence,
                                    std::uint64_t taskGeneration,
                                    Delivery delivery) {
    const std::scoped_lock lock(mutex_);
    const auto running = std::find_if(
        running_.begin(), running_.end(),
        [sequence](const auto& entry) { return entry.first == sequence; });
    if (running != running_.end()) {
        running_.erase(running);
    }
    if (taskGeneration != generation_) {
        // Cancelled while the task was in flight; drop the result.
        return;
    }
    results_.push_back(std::move(delivery));
}