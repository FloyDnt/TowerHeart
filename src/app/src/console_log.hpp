#pragma once

#include <th/core/log.hpp>
#include <th/core/result.hpp>

#include <cstddef>
#include <deque>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace th::app {

/// One line of the console: a log::Message with its Qt dependency stripped
/// out, so the ring and the filter below can be tested without QApplication.
struct ConsoleEntry
{
    log::Level level = log::Level::Info;
    std::string category;
    std::string text;
};

/// Ring of the last `capacity` entries the log wrote, plus the set of
/// categories seen so far. The category set only grows: a category whose
/// entries have all aged off the ring's tail still belongs in the combo the
/// panel builds it into.
class ConsoleLog
{
public:
    explicit ConsoleLog(std::size_t capacity = 5000);

    void push(ConsoleEntry entry);
    [[nodiscard]] const std::deque<ConsoleEntry>& entries() const { return m_entries; }
    [[nodiscard]] std::vector<std::string> categories() const;
    void clear();

private:
    std::size_t m_capacity;
    std::deque<ConsoleEntry> m_entries;
    std::set<std::string> m_categories;
};

/// What the console view shows: a level floor ("this level and above"), an
/// exact category (empty matches every category), and a case-insensitive
/// substring matched against both category and text.
struct ConsoleFilter
{
    log::Level minLevel = log::Level::Trace;
    std::string category;
    std::string find;

    [[nodiscard]] bool passes(const ConsoleEntry& entry) const;
};

/// "[level] category: text" - the one format both the view and Copy use, so a
/// copied line reads exactly like the one on screen.
[[nodiscard]] std::string formatEntry(const ConsoleEntry& entry);

/// Parses the filter fields of the --console switch:
/// "level=warning,category=app,find=layout". "show" is a recognised key too
/// but carries no filter of its own - it tells the caller to raise the
/// Console dock, so it is accepted and skipped here rather than rejected as
/// unknown. An empty string is the default filter (Trace, every category, no
/// search); any other unknown key, or an unknown level name, is an Error.
[[nodiscard]] Result<ConsoleFilter> parseConsoleFilter(std::string_view settings);

} // namespace th::app
