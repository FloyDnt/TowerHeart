#include "job_registry.hpp"

#include <algorithm>
#include <utility>

namespace th::app {
namespace {

[[nodiscard]] float clampFraction(float value)
{
    return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
}

[[nodiscard]] int percentOf(float fraction)
{
    return static_cast<int>(fraction * 100.0f);
}

} // namespace

const char* jobStateName(JobState state)
{
    switch (state) {
    case JobState::Running: return "running";
    case JobState::Finished: return "finished";
    case JobState::Cancelled: return "cancelled";
    case JobState::Failed: return "failed";
    }
    return "running";
}

void JobRegistry::setListener(Listener listener)
{
    std::lock_guard lock(m_mutex);
    m_listener = std::move(listener);
}

u64 JobRegistry::add(std::string title, std::shared_ptr<CancelToken> cancel)
{
    u64 id = 0;
    {
        std::lock_guard lock(m_mutex);
        JobInfo info;
        id = info.id = m_nextId++;
        info.title = std::move(title);
        info.cancel = std::move(cancel);
        m_jobs.push_back(std::move(info));
        trimFinishedLocked();
    }
    notify(Event::Started, id);
    return id;
}

void JobRegistry::update(u64 id, float fraction, std::string message)
{
    bool changed = false;
    {
        std::lock_guard lock(m_mutex);
        JobInfo* job = findLocked(id);
        if (!job || job->done()) {
            return;
        }
        const float value = clampFraction(fraction);
        changed = job->message != message || percentOf(job->fraction) != percentOf(value);
        job->fraction = value;
        job->message = std::move(message);
    }
    if (changed) {
        notify(Event::Updated, id);
    }
}

void JobRegistry::finish(u64 id, JobState state, std::string message)
{
    {
        std::lock_guard lock(m_mutex);
        JobInfo* job = findLocked(id);
        if (!job || job->done()) {
            return;
        }
        job->state = state == JobState::Running ? JobState::Finished : state;
        if (!message.empty()) {
            job->message = std::move(message);
        }
        if (job->state == JobState::Finished) {
            job->fraction = 1.0f;
        }
        trimFinishedLocked();
    }
    notify(Event::Finished, id);
}

void JobRegistry::cancel(u64 id)
{
    std::shared_ptr<CancelToken> token;
    {
        std::lock_guard lock(m_mutex);
        JobInfo* job = findLocked(id);
        if (!job || job->done() || !job->cancel || job->cancel->cancelled()) {
            return;
        }
        token = job->cancel;
    }
    token->cancel();
    notify(Event::Updated, id);
}

void JobRegistry::cancelAll()
{
    std::vector<std::shared_ptr<CancelToken>> tokens;
    {
        std::lock_guard lock(m_mutex);
        for (const JobInfo& job : m_jobs) {
            if (!job.done() && job.cancel) {
                tokens.push_back(job.cancel);
            }
        }
    }
    for (const std::shared_ptr<CancelToken>& token : tokens) {
        token->cancel();
    }
}

void JobRegistry::remove(u64 id)
{
    std::lock_guard lock(m_mutex);
    std::erase_if(m_jobs, [id](const JobInfo& job) { return job.id == id; });
}

std::optional<JobInfo> JobRegistry::find(u64 id) const
{
    std::lock_guard lock(m_mutex);
    for (const JobInfo& job : m_jobs) {
        if (job.id == id) {
            return job;
        }
    }
    return std::nullopt;
}

std::vector<JobInfo> JobRegistry::snapshot() const
{
    std::lock_guard lock(m_mutex);
    return m_jobs;
}

size_t JobRegistry::size() const
{
    std::lock_guard lock(m_mutex);
    return m_jobs.size();
}

size_t JobRegistry::runningCount() const
{
    std::lock_guard lock(m_mutex);
    return static_cast<size_t>(
        std::count_if(m_jobs.begin(), m_jobs.end(), [](const JobInfo& job) { return !job.done(); }));
}

void JobRegistry::notify(Event event, u64 id)
{
    Listener listener;
    {
        std::lock_guard lock(m_mutex);
        listener = m_listener;
    }
    if (listener) {
        listener(event, id);
    }
}

JobInfo* JobRegistry::findLocked(u64 id)
{
    for (JobInfo& job : m_jobs) {
        if (job.id == id) {
            return &job;
        }
    }
    return nullptr;
}

void JobRegistry::trimFinishedLocked()
{
    size_t finished =
        static_cast<size_t>(std::count_if(m_jobs.begin(), m_jobs.end(), [](const JobInfo& job) { return job.done(); }));
    for (auto it = m_jobs.begin(); finished > kFinishedLimit && it != m_jobs.end();) {
        if (it->done()) {
            it = m_jobs.erase(it);
            --finished;
        } else {
            ++it;
        }
    }
}

} // namespace th::app
