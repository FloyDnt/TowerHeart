#pragma once

#include <th/core/job_system.hpp>
#include <th/core/types.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace th::app {

/// How a tracked job ended. Cancelled is a normal outcome, not a failure.
enum class JobState
{
    Running,
    Finished,
    Cancelled,
    Failed
};

[[nodiscard]] const char* jobStateName(JobState state);

/// Snapshot of one tracked job, copied out of the registry so a reader never
/// holds the lock while it builds widgets.
struct JobInfo
{
    u64 id = 0;
    std::string title;
    float fraction = 0.0f; // 0..1
    std::string message;
    JobState state = JobState::Running;
    std::shared_ptr<CancelToken> cancel;

    [[nodiscard]] bool done() const { return state != JobState::Running; }
};

/// Bookkeeping for the long running jobs of the application: the job system
/// runs them, this records only what to show and how to stop them. Free of Qt
/// so it can be exercised without a UI; the owner turns the notifications into
/// signals on its own thread.
class JobRegistry
{
public:
    enum class Event
    {
        Started,
        Updated,
        Finished
    };

    /// Called from whatever thread reported the change, always outside the
    /// lock, so a listener may call back into the registry.
    using Listener = std::function<void(Event, u64)>;

    /// Finished jobs kept for a reader that has not dropped them yet; the
    /// oldest fall out beyond this so the list cannot grow without bound.
    static constexpr size_t kFinishedLimit = 64;

    void setListener(Listener listener);

    [[nodiscard]] u64 add(std::string title, std::shared_ptr<CancelToken> cancel);

    /// Ignored once the job is done, and reported only when the message or the
    /// whole percent changed: workers report far more often than a UI can draw.
    void update(u64 id, float fraction, std::string message);
    void finish(u64 id, JobState state, std::string message);

    /// Flags the token; the job itself decides when to notice and stop.
    void cancel(u64 id);
    void cancelAll();

    void remove(u64 id);

    [[nodiscard]] std::optional<JobInfo> find(u64 id) const;
    [[nodiscard]] std::vector<JobInfo> snapshot() const;
    [[nodiscard]] size_t size() const;
    [[nodiscard]] size_t runningCount() const;

private:
    void notify(Event event, u64 id);
    [[nodiscard]] JobInfo* findLocked(u64 id);
    void trimFinishedLocked();

    mutable std::mutex m_mutex;
    std::vector<JobInfo> m_jobs;
    u64 m_nextId = 1;
    Listener m_listener;
};

} // namespace th::app
