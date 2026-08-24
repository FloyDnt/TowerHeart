#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace th {

/// Cooperative cancellation token shared between a job and its owner.
class CancelToken
{
public:
    void cancel() { m_cancelled.store(true); }
    [[nodiscard]] bool cancelled() const { return m_cancelled.load(); }

private:
    std::atomic<bool> m_cancelled{false};
};

/// Set on the future of a job that was dropped before it started, so a waiter
/// can tell cancellation apart from a result or a failure of the job itself.
class JobCancelled : public std::runtime_error
{
public:
    JobCancelled() : std::runtime_error("job cancelled") {}
};

/// Queue a job is picked from. Workers always take the highest priority
/// available; within one priority the order is first in, first out.
enum class JobPriority
{
    High,
    Normal,
    Low
};

/// Progress report of a long running job (0..1 plus a short message).
struct JobProgress
{
    float fraction = 0.0f;
    std::string message;
};

using ProgressCallback = std::function<void(const JobProgress&)>;

/// Turns one progress callback into several independent ones, so parallel jobs
/// can report into a single bar. The total fraction is the average of the
/// parts; the message is the one reported last.
class ProgressSplitter
{
public:
    ProgressSplitter(ProgressCallback total, size_t parts);

    /// Callback for one part. An index past the end reports nowhere.
    [[nodiscard]] ProgressCallback part(size_t index) const;

    [[nodiscard]] size_t parts() const { return m_state->fractions.size(); }

private:
    struct State
    {
        std::mutex mutex;
        ProgressCallback total;
        std::vector<float> fractions;
        std::string message;
    };

    std::shared_ptr<State> m_state;
};

/// Fixed size worker pool for background work (pack indexing, thumbnail
/// generation, exports). UI code never blocks on it; results come back
/// through futures or callbacks marshalled to the UI thread by the caller.
class JobSystem
{
public:
    explicit JobSystem(unsigned workerCount = 0);

    /// Drops whatever is still queued (those futures get JobCancelled) and
    /// waits only for the jobs already running.
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    template <typename Fn>
    auto submit(Fn&& fn) -> std::future<decltype(fn())>
    {
        return submit(JobPriority::Normal, nullptr, std::forward<Fn>(fn));
    }

    template <typename Fn>
    auto submit(JobPriority priority, Fn&& fn) -> std::future<decltype(fn())>
    {
        return submit(priority, nullptr, std::forward<Fn>(fn));
    }

    /// The token is checked once more right before the job starts: an already
    /// cancelled job is dropped instead of run. A running job keeps checking
    /// the token itself.
    template <typename Fn>
    auto submit(JobPriority priority, std::shared_ptr<CancelToken> cancel, Fn&& fn) -> std::future<decltype(fn())>
    {
        using R = decltype(fn());
        auto promise = std::make_shared<std::promise<R>>();
        auto call = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(fn));
        std::future<R> future = promise->get_future();

        Job job;
        job.cancel = std::move(cancel);
        job.run = [promise, call](bool dropped) {
            if (dropped) {
                promise->set_exception(std::make_exception_ptr(JobCancelled()));
                return;
            }
            try {
                if constexpr (std::is_void_v<R>) {
                    (*call)();
                    promise->set_value();
                } else {
                    promise->set_value((*call)());
                }
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
        };
        enqueue(priority, std::move(job));
        return future;
    }

    [[nodiscard]] unsigned workerCount() const { return static_cast<unsigned>(m_workers.size()); }
    [[nodiscard]] size_t pending() const;

    /// Blocks until the queues are empty and every worker is idle.
    void waitIdle();

private:
    static constexpr size_t kPriorityCount = 3;

    struct Job
    {
        std::function<void(bool)> run; // argument: dropped before it started
        std::shared_ptr<CancelToken> cancel;
    };

    void enqueue(JobPriority priority, Job job);
    void workerLoop();
    [[nodiscard]] size_t queuedLocked() const;
    [[nodiscard]] bool takeLocked(Job& job);

    std::vector<std::thread> m_workers;
    std::array<std::deque<Job>, kPriorityCount> m_queues;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    unsigned m_active = 0;
    bool m_stopping = false;
};

} // namespace th
