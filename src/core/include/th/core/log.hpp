#pragma once

#include <th/core/strings.hpp>

#include <functional>
#include <string>
#include <string_view>

namespace th::log {

enum class Level
{
    Trace,
    Debug,
    Info,
    Warning,
    Error
};

struct Message
{
    Level level = Level::Info;
    std::string category; // "core", "container", "render", ...
    std::string text;
};

using Sink = std::function<void(const Message&)>;

/// Installs an additional sink (the console panel of the application, a file,
/// the test harness). The default sink prints to stderr.
int addSink(Sink sink);
void removeSink(int id);

void setMinimumLevel(Level level);
[[nodiscard]] Level minimumLevel();

void write(Level level, std::string_view category, std::string text);

[[nodiscard]] const char* levelName(Level level);

template <typename... Args>
void trace(std::string_view category, std::string_view pattern, const Args&... args)
{
    if (minimumLevel() <= Level::Trace) {
        write(Level::Trace, category, str::format(pattern, args...));
    }
}

template <typename... Args>
void debug(std::string_view category, std::string_view pattern, const Args&... args)
{
    if (minimumLevel() <= Level::Debug) {
        write(Level::Debug, category, str::format(pattern, args...));
    }
}

template <typename... Args>
void info(std::string_view category, std::string_view pattern, const Args&... args)
{
    if (minimumLevel() <= Level::Info) {
        write(Level::Info, category, str::format(pattern, args...));
    }
}

template <typename... Args>
void warning(std::string_view category, std::string_view pattern, const Args&... args)
{
    if (minimumLevel() <= Level::Warning) {
        write(Level::Warning, category, str::format(pattern, args...));
    }
}

template <typename... Args>
void error(std::string_view category, std::string_view pattern, const Args&... args)
{
    write(Level::Error, category, str::format(pattern, args...));
}

} // namespace th::log
