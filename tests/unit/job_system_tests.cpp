#include <th/core/job_system.hpp>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace {

bool threwCancelled(std::future<void>& future)
{
    try {
        future.get();
        return false;
    } catch (const th::JobCancelled&) {
        return true;
    }
}

} // namespace

TEST_CASE("job system runs high priority jobs first", "[jobs]")
{
    th::JobSystem jobs(1);

    std::promise<void> started;
    std::promise<void> gate;
    std::future<void> gateOpened = gate.get_future();
    std::future<void> jobStarted = started.get_future();

    // The single worker is parked inside this job while the queues fill up.
    jobs.submit(th::JobPriority::High, [&started, &gateOpened]() {
        started.set_value();
        gateOpened.wait();
    });
    jobStarted.wait();

    constexpr int kCount = 100;
    std::mutex mutex;
    std::vector<int> order;
    order.reserve(kCount * 2);
    const auto record = [&mutex, &order](int value) {
        std::lock_guard<std::mutex> lock(mutex);
        order.push_back(value);
    };

    for (int i = 0; i < kCount; ++i) {
        jobs.submit(th::JobPriority::Low, [&record, i]() { record(-1 - i); });
    }
    for (int i = 0; i < kCount; ++i) {
        jobs.submit(th::JobPriority::High, [&record, i]() { record(i); });
    }

    gate.set_value();
    jobs.waitIdle();

    REQUIRE(order.size() == static_cast<size_t>(kCount) * 2);
    for (int i = 0; i < kCount; ++i) {
        REQUIRE(order[static_cast<size_t>(i)] == i); // high, in submission order
    }
    for (int i = 0; i < kCount; ++i) {
        REQUIRE(order[static_cast<size_t>(kCount + i)] == -1 - i); // then low, in submission order
    }
}

TEST_CASE("job system runs a thousand jobs", "[jobs]")
{
    th::JobSystem jobs(4);
    std::atomic<int> done{0};
    for (int i = 0; i < 1000; ++i) {
        jobs.submit([&done]() { done.fetch_add(1); });
    }
    jobs.waitIdle();
    REQUIRE(done.load() == 1000);
    REQUIRE(jobs.pending() == 0);
}

TEST_CASE("job system drops jobs of a cancelled token", "[jobs]")
{
    th::JobSystem jobs(2);
    auto token = std::make_shared<th::CancelToken>();
    std::atomic<int> executed{0};

    std::vector<std::future<void>> futures;
    futures.reserve(1000);
    for (int i = 0; i < 1000; ++i) {
        futures.push_back(jobs.submit(th::JobPriority::Normal, token, [&executed, token]() {
            if (executed.fetch_add(1) + 1 == 10) {
                token->cancel();
            }
        }));
    }
    jobs.waitIdle();

    int cancelled = 0;
    int completed = 0;
    for (std::future<void>& future : futures) {
        if (threwCancelled(future)) {
            ++cancelled;
        } else {
            ++completed;
        }
    }
    REQUIRE(completed == executed.load());
    REQUIRE(completed >= 10);
    REQUIRE(completed < 500);
    REQUIRE(cancelled + completed == 1000);
}

TEST_CASE("job system destruction drops the queue", "[jobs]")
{
    constexpr int kCount = 200;
    std::vector<std::future<void>> futures;
    futures.reserve(kCount);

    auto jobs = std::make_unique<th::JobSystem>(2);
    for (int i = 0; i < kCount; ++i) {
        futures.push_back(jobs->submit([]() { std::this_thread::sleep_for(std::chrono::milliseconds(50)); }));
    }

    const auto start = std::chrono::steady_clock::now();
    jobs.reset();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    REQUIRE(elapsed < std::chrono::seconds(2));

    int cancelled = 0;
    for (std::future<void>& future : futures) {
        if (threwCancelled(future)) {
            ++cancelled;
        }
    }
    REQUIRE(cancelled >= 100);
}

TEST_CASE("progress splitter averages the parts", "[jobs]")
{
    th::JobProgress last;
    int calls = 0;
    th::ProgressSplitter splitter(
        [&last, &calls](const th::JobProgress& progress) {
            last = progress;
            ++calls;
        },
        4);

    REQUIRE(splitter.parts() == 4);
    splitter.part(0)({1.0f, "first"});
    splitter.part(1)({0.5f, "second"});
    splitter.part(2)({0.0f, "third"});
    splitter.part(3)({0.0f, "fourth"});

    REQUIRE(calls == 4);
    REQUIRE(last.fraction == 0.375f);
    REQUIRE(last.message == "fourth");

    splitter.part(4)({1.0f, "out of range"});
    REQUIRE(calls == 4);
}
