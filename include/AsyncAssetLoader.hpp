#ifndef ASYNC_ASSET_LOADER_HPP_INCLUDED
#define ASYNC_ASSET_LOADER_HPP_INCLUDED

#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// Loads scene assets on background worker threads while the render loop keeps
// running: tasks do pure CPU work (I/O, parsing, decode) and hand plain data
// back to the main thread, which delivers it through Poll. Every GL call —
// buffer storage, texture upload, shader compile — stays on the main thread;
// a task never touches an object that holds a GL handle.
//
// The loader reads like its sibling SimulationThread: jthread + stop_token
// workers, mutex-guarded state, failures kept as std::exception_ptr, and the
// workers declared last so the destructor joins them before the state they
// touch is destroyed. Anything a task or callback touches must outlive this
// object; declare it before the AsyncAssetLoader member so it is destroyed
// after the workers are joined.
//
// All public methods are called from the main thread. Workers only touch
// internals under the mutex; onDone callbacks run on the main thread from
// Poll, so they may call the loader back (for example Enqueue from inside a
// completion callback).
class AsyncAssetLoader {
public:
    // Default per-Poll completion budget: a task can mean a large GL upload,
    // and two per frame bounds the hitch.
    static constexpr std::size_t kDefaultPollBudget = 2;
    // Upper bound on the worker pool; decode is CPU-bound and more workers do
    // not help past a few. The pool is std::min(kMaxPoolSize,
    // hardware_concurrency).
    static constexpr std::size_t kMaxPoolSize = 4;

    // Progress snapshot for the status line. `label` is the oldest task that
    // has not completed yet, in enqueue order; empty when nothing is pending.
    // `done` counts tasks Poll has delivered and `total` counts tasks
    // enqueued since the loader was created or last Cancelled. The label
    // follows FIFO order while done follows completion order, so under
    // out-of-order completion the two can disagree; that is fine for a status
    // line.
    struct Status {
        std::string label;
        std::uint64_t done{};
        std::uint64_t total{};
    };

    AsyncAssetLoader();
    ~AsyncAssetLoader();
    AsyncAssetLoader(const AsyncAssetLoader&) = delete;
    AsyncAssetLoader& operator=(const AsyncAssetLoader&) = delete;
    AsyncAssetLoader(AsyncAssetLoader&&) = delete;
    AsyncAssetLoader& operator=(AsyncAssetLoader&&) = delete;

    // Queues one load. `task` is a pure-CPU callable returning the payload and
    // runs on a worker; `onDone` receives the payload or, when the task threw,
    // the std::exception_ptr, and runs on the main thread from Poll. If the
    // task throws, the failure is delivered per asset like
    // SimulationThread::GetFailure does, and the app decides what to fall
    // back to. Enqueue works again after Cancel.
    template <typename Task, typename OnDone>
        requires std::invocable<Task> &&
                 std::invocable<OnDone,
                                std::expected<std::invoke_result_t<Task>,
                                              std::exception_ptr>>
    void Enqueue(std::string label, Task task, OnDone onDone) {
        EnqueueImpl(std::move(label), std::move(task), std::move(onDone));
    }

    // Delivers up to `budget` finished tasks, calling their onDone callbacks
    // in completion order. Call once per frame from the render loop, before
    // rendering; an exception thrown by onDone propagates out of Poll and the
    // remaining results wait for the next call.
    void Poll(std::size_t budget = kDefaultPollBudget);

    [[nodiscard]] Status GetStatus() const;

    // Discards pending tasks and queued results: a cancelled task's onDone
    // never runs, so stale assets cannot reach a new scene's callbacks.
    // In-flight tasks cannot be interrupted (decoders do not check the stop
    // token), so cancellation takes effect at task boundaries and their
    // results are dropped when the tasks finish. The loader stays reusable:
    // Enqueue works again, which is what a menu re-pick needs.
    void Cancel();

private:
    struct PendingTask {
        std::uint64_t sequence{};
        std::string label;
        // Runs the task on a worker and queues its delivery closure;
        // CompleteTask drops the result when the generation was cancelled.
        std::function<void()> start;
    };
    // A finished task's delivery, bound to its payload or failure; called by
    // Poll on the main thread.
    using Delivery = std::function<void()>;

    template <typename Task, typename OnDone>
    void EnqueueImpl(std::string label, Task task, OnDone onDone);

    void CompleteTask(std::uint64_t sequence, std::uint64_t taskGeneration,
                      Delivery delivery);
    [[nodiscard]] bool CanStartTaskLocked() const;

    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    // Queues pending tasks and finished results, guarded by mutex_. Workers
    // take the oldest pending task and push deliveries; Poll consumes up to
    // its budget of them.
    std::vector<PendingTask> pending_;
    std::vector<Delivery> results_;
    // In-flight tasks, guarded by mutex_; at most one entry per worker.
    std::vector<std::pair<std::uint64_t, std::string>> running_;
    // Bumped by Cancel so results of tasks started before it are dropped.
    std::uint64_t generation_{0};
    std::uint64_t nextSequence_{0};
    std::uint64_t done_{0};
    std::uint64_t total_{0};
    std::size_t poolSize_{0};

    // Declared last so it is joined before the members above are destroyed.
    std::vector<std::jthread> workers_;
};

template <typename Task, typename OnDone>
void AsyncAssetLoader::EnqueueImpl(std::string label, Task task,
                                   OnDone onDone) {
    using Payload = std::invoke_result_t<Task>;
    const std::uint64_t sequence = nextSequence_++;
    const std::uint64_t generation = generation_;
    auto start = [this, sequence, generation, task = std::move(task),
                  onDone = std::move(onDone)]() mutable {
        // Run the task outside the mutex; failures land in the result queue
        // as std::exception_ptr for onDone to see.
        Delivery delivery;
        try {
            Payload payload = task();
            delivery = [onDone, payload = std::move(payload)]() mutable {
                // Runs exactly once, so the payload moves into the callback.
                onDone(std::move(payload));
            };
        } catch (...) {
            std::exception_ptr failure = std::current_exception();
            delivery = [onDone, failure]() mutable {
                onDone(std::unexpected(std::move(failure)));
            };
        }
        CompleteTask(sequence, generation, std::move(delivery));
    };
    {
        const std::scoped_lock lock(mutex_);
        if (generation != generation_) {
            // Cancelled between the call and the lock; never starts.
            return;
        }
        pending_.push_back(PendingTask{.sequence = sequence,
                                       .label = std::move(label),
                                       .start = std::move(start)});
        ++total_;
    }
    // Enqueue may run from inside Poll (an onDone callback); wake the workers
    // that are waiting for tasks.
    wake_.notify_all();
}

#endif  // ASYNC_ASSET_LOADER_HPP_INCLUDED