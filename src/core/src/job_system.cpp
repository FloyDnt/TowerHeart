#include <th/core/job_system.hpp>

#include <numeric>

namespace th {

ProgressSplitter::ProgressSplitter(ProgressCallback total, size_t parts) : m_state(std::make_shared<State>())
{
    m_state->total = std::move(total);
    m_state->fractions.assign(parts, 0.0f);
}

ProgressCallback ProgressSplitter::part(size_t index) const
{
    if (index >= m_state->fractions.size()) {
        return [](const JobProgress&) {};
    }
    return [state = m_state, index](const JobProgress& progress) {
        ProgressCallback total;
        JobProgress combined;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->fractions[index] = progress.fraction;
            state->message = progress.message;
            total = state->total;
            const float sum = std::accumulate(state->fractions.begin(), state->fractions.end(), 0.0f);
            combined.fraction = sum / static_cast<float>(state->fractions.size());
            combined.message = state->message;
        }
        // Outside the lock: the callback may take locks of its own.
        if (total) {
            total(combined);
        }
    };
}

JobSystem::JobSystem(unsigned workerCount)
{
    if (workerCount == 0) {
        const unsigned hw = std::thread::hardware_concurrency();
        workerCount = hw > 2 ? hw - 1 : 1;
    }
    m_workers.reserve(workerCount);
    for (unsigned i = 0; i < workerCount; ++i) {
        m_workers.emplace_back([this] { workerLoop(); });
    }
}

JobSystem::~JobSystem()
{
    std::vector<Job> dropped;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        for (std::deque<Job>& queue : m_queues) {
            for (Job& job : queue) {
                dropped.push_back(std::move(job));
            }
            queue.clear();
        }
    }
    m_wake.notify_all();
    m_idle.notify_all();

    // Fail the queued futures first so waiters wake up while the running jobs finish.
    for (Job& job : dropped) {
        job.run(true);
    }
    for (std::thread& worker : m_workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

size_t JobSystem::queuedLocked() const
{
    size_t count = 0;
    for (const std::deque<Job>& queue : m_queues) {
        count += queue.size();
    }
    return count;
}

bool JobSystem::takeLocked(Job& job)
{
    for (std::deque<Job>& queue : m_queues) {
        if (!queue.empty()) {
            job = std::move(queue.front());
            queue.pop_front();
            return true;
        }
    }
    return false;
}

size_t JobSystem::pending() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return queuedLocked() + m_active;
}

void JobSystem::waitIdle()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_idle.wait(lock, [this] { return (queuedLocked() == 0 && m_active == 0) || m_stopping; });
}

void JobSystem::enqueue(JobPriority priority, Job job)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_stopping) {
            m_queues[static_cast<size_t>(priority)].push_back(std::move(job));
            m_wake.notify_one();
            return;
        }
    }
    job.run(true); // submitted while shutting down
}

void JobSystem::workerLoop()
{
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this] { return m_stopping || queuedLocked() != 0; });
            if (!takeLocked(job)) {
                return; // stopping and nothing left
            }
            ++m_active;
        }
        const bool cancelled = job.cancel && job.cancel->cancelled();
        job.run(cancelled);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            --m_active;
        }
        m_idle.notify_all();
    }
}

} // namespace th
