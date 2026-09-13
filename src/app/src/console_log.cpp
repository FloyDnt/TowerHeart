#include "console_log.hpp"

#include <algorithm>
#include <cctype>
#include <optional>

namespace th::app {

namespace {

std::string toLower(std::string_view text)
{
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

std::string trimmed(std::string_view text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

bool containsCaseInsensitive(std::string_view haystack, const std::string& lowerNeedle)
{
    return toLower(haystack).find(lowerNeedle) != std::string::npos;
}

std::optional<log::Level> parseLevelName(const std::string& lowerName)
{
    if (lowerName == "trace")
        return log::Level::Trace;
    if (lowerName == "debug")
        return log::Level::Debug;
    if (lowerName == "info")
        return log::Level::Info;
    if (lowerName == "warning")
        return log::Level::Warning;
    if (lowerName == "error")
        return log::Level::Error;
    return std::nullopt;
}

} // namespace

ConsoleLog::ConsoleLog(std::size_t capacity) : m_capacity(capacity) {}

void ConsoleLog::push(ConsoleEntry entry)
{
    m_categories.insert(entry.category);
    m_entries.push_back(std::move(entry));
    while (m_entries.size() > m_capacity) {
        m_entries.pop_front();
    }
}

std::vector<std::string> ConsoleLog::categories() const
{
    return std::vector<std::string>(m_categories.begin(), m_categories.end());
}

void ConsoleLog::clear()
{
    m_entries.clear();
}

bool ConsoleFilter::passes(const ConsoleEntry& entry) const
{
    if (entry.level < minLevel) {
        return false;
    }
    if (!category.empty() && entry.category != category) {
        return false;
    }
    if (!find.empty()) {
        const std::string needle = toLower(find);
        if (!containsCaseInsensitive(entry.category, needle) && !containsCaseInsensitive(entry.text, needle)) {
            return false;
        }
    }
    return true;
}

std::string formatEntry(const ConsoleEntry& entry)
{
    return "[" + std::string(log::levelName(entry.level)) + "] " + entry.category + ": " + entry.text;
}

Result<ConsoleFilter> parseConsoleFilter(std::string_view settings)
{
    ConsoleFilter filter;
    const std::string text(settings);
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t comma = text.find(',', pos);
        const std::string token = text.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        pos = comma == std::string::npos ? text.size() + 1 : comma + 1;

        if (trimmed(token).empty()) {
            continue;
        }
        const std::size_t equals = token.find('=');
        const std::string key = toLower(trimmed(token.substr(0, equals)));

        if (key == "show") {
            continue; // handled by the caller: raises the dock, not a filter field
        }
        if (equals == std::string::npos) {
            return Error("unknown console filter key: " + trimmed(token));
        }
        const std::string value = trimmed(token.substr(equals + 1));

        if (key == "level") {
            const std::optional<log::Level> level = parseLevelName(toLower(value));
            if (!level) {
                return Error("unknown console log level: " + value);
            }
            filter.minLevel = *level;
        } else if (key == "category") {
            filter.category = value;
        } else if (key == "find") {
            filter.find = value;
        } else {
            return Error("unknown console filter key: " + key);
        }
    }
    return filter;
}

} // namespace th::app
