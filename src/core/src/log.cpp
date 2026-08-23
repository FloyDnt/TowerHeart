#include <th/core/log.hpp>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>

namespace th::log {

namespace {

struct Registry
{
    std::mutex mutex;
    std::vector<std::pair<int, Sink>> sinks;
    int nextId = 1;
    std::atomic<Level> minimum{Level::Info};
};

Registry& registry()
{
    static Registry instance;
    return instance;
}

void defaultSink(const Message& message)
{
    std::fprintf(stderr, "[%s] %s: %s\n", levelName(message.level), message.category.c_str(), message.text.c_str());
}

} // namespace

int addSink(Sink sink)
{
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    const int id = r.nextId++;
    r.sinks.emplace_back(id, std::move(sink));
    return id;
}

void removeSink(int id)
{
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    for (auto it = r.sinks.begin(); it != r.sinks.end(); ++it) {
        if (it->first == id) {
            r.sinks.erase(it);
            return;
        }
    }
}

void setMinimumLevel(Level level)
{
    registry().minimum.store(level);
}

Level minimumLevel()
{
    return registry().minimum.load();
}

void write(Level level, std::string_view category, std::string text)
{
    Message message;
    message.level = level;
    message.category.assign(category);
    message.text = std::move(text);

    // sinks run outside the lock so that a sink may log (or remove itself) safely
    std::vector<Sink> sinks;
    {
        Registry& r = registry();
        std::lock_guard<std::mutex> lock(r.mutex);
        sinks.reserve(r.sinks.size());
        for (auto& [id, sink] : r.sinks) {
            sinks.push_back(sink);
        }
    }
    if (sinks.empty()) {
        defaultSink(message);
        return;
    }
    for (const Sink& sink : sinks) {
        sink(message);
    }
}

const char* levelName(Level level)
{
    switch (level) {
    case Level::Trace: return "trace";
    case Level::Debug: return "debug";
    case Level::Info: return "info";
    case Level::Warning: return "warning";
    case Level::Error: return "error";
    }
    return "?";
}

} // namespace th::log
