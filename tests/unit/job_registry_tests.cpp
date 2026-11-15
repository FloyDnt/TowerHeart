#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <job_registry.hpp>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace th;
using app::JobRegistry;
using app::JobState;

TEST_CASE("a tracked job is listed, reports progress and ends with its state", "[jobs]")
{
    JobRegistry registry;
    std::vector<std::pair<JobRegistry::Event, u64>> events;
    registry.setListener([&events](JobRegistry::Event event, u64 id) { events.emplace_back(event, id); });

    auto cancel = std::make_shared<CancelToken>();
    const u64 id = registry.add("Building catalog", cancel);
    REQUIRE(id != 0);
    REQUIRE(registry.size() == 1);
    CHECK(registry.runningCount() == 1);

    registry.update(id, 0.25f, "Resources/Beetle.prp");
    std::optional<app::JobInfo> info = registry.find(id);
    REQUIRE(info);
    CHECK(info->title == "Building catalog");
    CHECK(info->fraction == 0.25f);
    CHECK(info->message == "Resources/Beetle.prp");
    CHECK(info->state == JobState::Running);
    CHECK_FALSE(info->done());

    // out of range fractions are clamped instead of reaching a progress bar
    registry.update(id, 4.0f, "Resources/Tower.prp");
    CHECK(registry.find(id)->fraction == 1.0f);
    registry.update(id, -1.0f, "Resources/Tower.prp");
    CHECK(registry.find(id)->fraction == 0.0f);

    registry.finish(id, JobState::Finished, {});
    info = registry.find(id);
    REQUIRE(info);
    CHECK(info->state == JobState::Finished);
    CHECK(info->fraction == 1.0f);
    CHECK(info->done());
    CHECK(registry.runningCount() == 0);

    // a late report of a job that already ended changes nothing
    registry.update(id, 0.5f, "too late");
    CHECK(registry.find(id)->message == "Resources/Tower.prp");
    registry.finish(id, JobState::Failed, "too late");
    CHECK(registry.find(id)->state == JobState::Finished);

    REQUIRE(events.size() >= 3);
    CHECK(events.front().first == JobRegistry::Event::Started);
    CHECK(events.back().first == JobRegistry::Event::Finished);
    for (const auto& [event, reported] : events) {
        CHECK(reported == id);
    }

    registry.remove(id);
    CHECK(registry.size() == 0);
    CHECK_FALSE(registry.find(id).has_value());
}

TEST_CASE("only a changed percent or message is reported", "[jobs]")
{
    JobRegistry registry;
    size_t updates = 0;
    registry.setListener([&updates](JobRegistry::Event event, u64) {
        if (event == JobRegistry::Event::Updated) {
            ++updates;
        }
    });

    const u64 id = registry.add("Building catalog", std::make_shared<CancelToken>());
    registry.update(id, 0.10f, "same");
    registry.update(id, 0.101f, "same"); // still 10 percent
    registry.update(id, 0.102f, "same");
    CHECK(updates == 1);

    registry.update(id, 0.102f, "other"); // same percent, new message
    CHECK(updates == 2);
    registry.update(id, 0.20f, "other");
    CHECK(updates == 3);
}

TEST_CASE("cancelling a tracked job flags its token and stays a normal outcome", "[jobs]")
{
    JobRegistry registry;
    auto cancel = std::make_shared<CancelToken>();
    const u64 id = registry.add("Building catalog", cancel);

    registry.cancel(id);
    CHECK(cancel->cancelled());
    // the job keeps running until it notices the token
    CHECK(registry.find(id)->state == JobState::Running);

    registry.finish(id, JobState::Cancelled, "cancelled");
    CHECK(registry.find(id)->state == JobState::Cancelled);
    CHECK(registry.find(id)->message == "cancelled");

    // cancelling an unknown or finished job is a no-op
    registry.cancel(id);
    registry.cancel(id + 1000);
    CHECK(registry.find(id)->state == JobState::Cancelled);
}

TEST_CASE("a job cancelled during its work ends with one finish its listener reads as done", "[jobs]")
{
    JobRegistry registry;
    std::vector<std::pair<JobRegistry::Event, JobState>> seen;
    registry.setListener([&](JobRegistry::Event event, u64 id) {
        // what a panel and a document read when the event reaches them
        const std::optional<app::JobInfo> info = registry.find(id);
        seen.emplace_back(event, info ? info->state : JobState::Failed);
    });
    auto cancel = std::make_shared<CancelToken>();
    const u64 id = registry.add("Surveying (8,6,65,0)", cancel);
    registry.update(id, 0.5f, "Character Wisp.prp");
    registry.cancel(id);
    registry.finish(id, JobState::Cancelled, "cancelled");
    // a report of the worker that lands after the end changes nothing
    registry.update(id, 1.0f, "Structures Sewer.prp");
    registry.finish(id, JobState::Finished, std::string());

    REQUIRE(seen.size() == 4);
    CHECK(seen[0] == std::pair{JobRegistry::Event::Started, JobState::Running});
    CHECK(seen[1] == std::pair{JobRegistry::Event::Updated, JobState::Running});
    CHECK(seen[2] == std::pair{JobRegistry::Event::Updated, JobState::Running}); // the flagged token
    // the finish is the last event, and its state is set before it goes out
    CHECK(seen[3] == std::pair{JobRegistry::Event::Finished, JobState::Cancelled});
    CHECK(registry.find(id)->fraction == 0.5f);
    CHECK(registry.find(id)->message == "cancelled");
}

TEST_CASE("cancelAll flags every running job", "[jobs]")
{
    JobRegistry registry;
    auto running = std::make_shared<CancelToken>();
    auto ended = std::make_shared<CancelToken>();
    const u64 first = registry.add("first", running);
    const u64 second = registry.add("second", ended);
    registry.finish(second, JobState::Finished, {});

    registry.cancelAll();
    CHECK(running->cancelled());
    CHECK_FALSE(ended->cancelled());
    CHECK(registry.find(first)->state == JobState::Running);
}

TEST_CASE("finished jobs do not pile up without bound", "[jobs]")
{
    JobRegistry registry;
    const u64 running = registry.add("running", std::make_shared<CancelToken>());
    for (size_t i = 0; i < JobRegistry::kFinishedLimit * 3; ++i) {
        const u64 id = registry.add("short " + std::to_string(i), std::make_shared<CancelToken>());
        registry.finish(id, JobState::Finished, {});
    }
    CHECK(registry.size() <= JobRegistry::kFinishedLimit + 1);
    // the one still running is never dropped
    CHECK(registry.find(running).has_value());
    CHECK(registry.runningCount() == 1);
}

TEST_CASE("the registry takes reports from several threads at once", "[jobs]")
{
    JobRegistry registry;
    std::atomic<size_t> events{0};
    registry.setListener([&events](JobRegistry::Event, u64) { ++events; });

    constexpr size_t kThreads = 8;
    constexpr size_t kSteps = 200;
    std::vector<u64> ids;
    for (size_t i = 0; i < kThreads; ++i) {
        ids.push_back(registry.add("worker " + std::to_string(i), std::make_shared<CancelToken>()));
    }

    // assertions stay on this thread; the workers only count what they saw
    std::atomic<size_t> shortReads{0};
    std::vector<std::thread> workers;
    for (size_t i = 0; i < kThreads; ++i) {
        workers.emplace_back([&registry, &shortReads, id = ids[i]]() {
            for (size_t step = 0; step <= kSteps; ++step) {
                const float fraction = static_cast<float>(step) / static_cast<float>(kSteps);
                registry.update(id, fraction, "step " + std::to_string(step));
                if (registry.snapshot().size() != kThreads) {
                    ++shortReads;
                }
            }
            registry.finish(id, JobState::Finished, {});
        });
    }
    for (std::thread& worker : workers) {
        worker.join();
    }

    CHECK(shortReads.load() == 0);
    CHECK(registry.runningCount() == 0);
    CHECK(registry.size() == kThreads);
    CHECK(events.load() > kThreads);
    for (const u64 id : ids) {
        CHECK(registry.find(id)->fraction == 1.0f);
    }
}
