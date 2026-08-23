#include <th/core/job_system.hpp>

#include <algorithm>

namespace th {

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
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
    }
    m_wake.notify_all();
    for (std::thread& worker : m_workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

size_t JobSystem::pending() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_queue.size() + m_active;
}

void JobSystem::waitIdle()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_idle.wait(lock, [this] { return m_queue.empty() && m_active == 0; });
}

void JobSystem::enqueue(std::function<void()> fn)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push_back(std::move(fn));
    }
    m_wake.notify_one();
}

void JobSystem::workerLoop()
{
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
            if (m_stopping && m_queue.empty()) {
                return;
            }
            job = std::move(m_queue.front());
            m_queue.pop_front();
            ++m_active;
        }
        job();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            --m_active;
        }
        m_idle.notify_all();
    }
}

} // namespace th
