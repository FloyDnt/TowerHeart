#include <th/core/file.hpp>
#include <th/core/log.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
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

std::string timestamp()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &seconds);
#else
    localtime_r(&seconds, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(ms.count()));
    return buf;
}

/// Backing state for a file sink, kept alive by the shared_ptr captured in
/// the Sink closure. Owns its own mutex since sinks run outside the registry
/// lock and JobSystem workers may log concurrently.
class FileSink
{
public:
    FileSink(std::filesystem::path directory, std::string baseName, u64 maxBytes, int keepFiles)
        : directory_(std::move(directory)), baseName_(std::move(baseName)), maxBytes_(maxBytes), keepFiles_(keepFiles)
    {
        (void)file::ensureDirectory(directory_);
        open();
    }

    void write(const Message& message)
    {
        const std::string line =
            timestamp() + " [" + levelName(message.level) + "] " + message.category + ": " + message.text + "\n";
        std::lock_guard<std::mutex> lock(mutex_);
        if (writtenBytes_ + line.size() > maxBytes_ && writtenBytes_ > 0) {
            rotate();
        }
        stream_ << line;
        writtenBytes_ += line.size();
        if (message.level >= Level::Warning) {
            stream_.flush();
        }
    }

private:
    std::filesystem::path logPath(int index) const
    {
        if (index <= 0) {
            return directory_ / (baseName_ + ".log");
        }
        return directory_ / (baseName_ + "." + std::to_string(index) + ".log");
    }

    void open()
    {
        stream_.open(logPath(0), std::ios::binary | std::ios::app);
        std::error_code ec;
        const auto size = std::filesystem::file_size(logPath(0), ec);
        writtenBytes_ = ec ? 0 : size;
    }

    void rotate()
    {
        stream_.close();
        std::error_code ec;
        std::filesystem::remove(logPath(keepFiles_), ec);
        for (int i = keepFiles_ - 1; i >= 1; --i) {
            std::filesystem::rename(logPath(i), logPath(i + 1), ec);
        }
        std::filesystem::rename(logPath(0), logPath(1), ec);
        stream_.open(logPath(0), std::ios::binary | std::ios::trunc);
        writtenBytes_ = 0;
    }

    std::filesystem::path directory_;
    std::string baseName_;
    u64 maxBytes_;
    int keepFiles_;
    std::mutex mutex_;
    std::ofstream stream_;
    u64 writtenBytes_ = 0;
};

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

int addFileSink(const std::filesystem::path& directory, std::string_view baseName, u64 maxBytes, int keepFiles)
{
    auto sink = std::make_shared<FileSink>(directory, std::string(baseName), maxBytes, keepFiles);
    return addSink([sink](const Message& message) { sink->write(message); });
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
