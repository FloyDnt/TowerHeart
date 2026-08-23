#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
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

/// Progress report of a long running job (0..1 plus a short message).
struct JobProgress
{
    float fraction = 0.0f;
    std::string message;
};

using ProgressCallback = std::function<void(const JobProgress&)>;

/// Fixed size worker pool for background work (pack indexing, thumbnail
/// generation, exports). UI code never blocks on it; results come back
/// through futures or callbacks marshalled to the UI thread by the caller.
class JobSystem
{
public:
    explicit JobSystem(unsigned workerCount = 0);
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    template <typename Fn>
    auto submit(Fn&& fn) -> std::future<decltype(fn())>
    {
        using R = decltype(fn());
        auto task = std::make_shared<std::packaged_task<R()>>(std::forward<Fn>(fn));
        std::future<R> future = task->get_future();
        enqueue([task]() { (*task)(); });
        return future;
    }

    [[nodiscard]] unsigned workerCount() const { return static_cast<unsigned>(m_workers.size()); }
    [[nodiscard]] size_t pending() const;

    /// Blocks until the queue is empty and every worker is idle.
    void waitIdle();

private:
    void enqueue(std::function<void()> fn);
    void workerLoop();

    std::vector<std::thread> m_workers;
    std::deque<std::function<void()>> m_queue;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    unsigned m_active = 0;
    bool m_stopping = false;
};

} // namespace th
