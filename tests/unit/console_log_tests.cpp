#include <catch2/catch_test_macros.hpp>
#include <console_log.hpp>

using namespace th;
using app::ConsoleEntry;
using app::ConsoleFilter;
using app::ConsoleLog;
using log::Level;

namespace {

ConsoleEntry entry(Level level, std::string category, std::string text)
{
    return ConsoleEntry{level, std::move(category), std::move(text)};
}

} // namespace

TEST_CASE("the ring keeps only the last N entries", "[app][console]")
{
    ConsoleLog log(3);
    log.push(entry(Level::Info, "app", "one"));
    log.push(entry(Level::Info, "app", "two"));
    log.push(entry(Level::Info, "app", "three"));
    log.push(entry(Level::Info, "app", "four"));

    REQUIRE(log.entries().size() == 3);
    CHECK(log.entries()[0].text == "two");
    CHECK(log.entries()[1].text == "three");
    CHECK(log.entries()[2].text == "four");
}

TEST_CASE("categories are a sorted set without repeats", "[app][console]")
{
    ConsoleLog log;
    log.push(entry(Level::Info, "render", "a"));
    log.push(entry(Level::Info, "app", "b"));
    log.push(entry(Level::Info, "render", "c"));
    log.push(entry(Level::Info, "core", "d"));

    CHECK(log.categories() == std::vector<std::string>{"app", "core", "render"});
}

TEST_CASE("clear empties the ring", "[app][console]")
{
    ConsoleLog log;
    log.push(entry(Level::Info, "app", "one"));
    log.clear();
    CHECK(log.entries().empty());
}

TEST_CASE("a level filter keeps that level and above", "[app][console]")
{
    ConsoleFilter filter;
    filter.minLevel = Level::Warning;
    CHECK_FALSE(filter.passes(entry(Level::Trace, "app", "x")));
    CHECK_FALSE(filter.passes(entry(Level::Info, "app", "x")));
    CHECK(filter.passes(entry(Level::Warning, "app", "x")));
    CHECK(filter.passes(entry(Level::Error, "app", "x")));
}

TEST_CASE("a category filter is an exact match", "[app][console]")
{
    ConsoleFilter filter;
    filter.category = "app";
    CHECK(filter.passes(entry(Level::Info, "app", "x")));
    CHECK_FALSE(filter.passes(entry(Level::Info, "apples", "x")));
    CHECK_FALSE(filter.passes(entry(Level::Info, "core", "x")));
}

TEST_CASE("find matches category or text without regard to case", "[app][console]")
{
    ConsoleFilter filter;
    filter.find = "LayOut";
    CHECK(filter.passes(entry(Level::Info, "layout", "unrelated")));
    CHECK(filter.passes(entry(Level::Info, "app", "restoring the layout")));
    CHECK_FALSE(filter.passes(entry(Level::Info, "app", "nothing here")));
}

TEST_CASE("an empty filter passes everything", "[app][console]")
{
    const ConsoleFilter filter;
    CHECK(filter.passes(entry(Level::Trace, "anything", "at all")));
    CHECK(filter.passes(entry(Level::Error, "", "")));
}

TEST_CASE("formatEntry is the level, category and text of one line", "[app][console]")
{
    CHECK(app::formatEntry(entry(Level::Warning, "app", "layout dropped")) == "[warning] app: layout dropped");
}

TEST_CASE("parseConsoleFilter reads a good string", "[app][console]")
{
    const Result<ConsoleFilter> parsed = app::parseConsoleFilter("level=warning,category=app,find=layout");
    REQUIRE(parsed.ok());
    CHECK(parsed->minLevel == Level::Warning);
    CHECK(parsed->category == "app");
    CHECK(parsed->find == "layout");
}

TEST_CASE("parseConsoleFilter is case-insensitive for keys and the level name", "[app][console]")
{
    const Result<ConsoleFilter> parsed = app::parseConsoleFilter("LEVEL=Warning");
    REQUIRE(parsed.ok());
    CHECK(parsed->minLevel == Level::Warning);
}

TEST_CASE("parseConsoleFilter skips the show key rather than folding it into the filter", "[app][console]")
{
    const Result<ConsoleFilter> parsed = app::parseConsoleFilter("show,level=warning");
    REQUIRE(parsed.ok());
    CHECK(parsed->minLevel == Level::Warning);
    CHECK(parsed->category.empty());
}

TEST_CASE("an empty string is the default filter", "[app][console]")
{
    const Result<ConsoleFilter> parsed = app::parseConsoleFilter("");
    REQUIRE(parsed.ok());
    CHECK(parsed->minLevel == Level::Trace);
    CHECK(parsed->category.empty());
    CHECK(parsed->find.empty());
}

TEST_CASE("parseConsoleFilter rejects an unknown key", "[app][console]")
{
    const Result<ConsoleFilter> parsed = app::parseConsoleFilter("volume=40");
    CHECK_FALSE(parsed.ok());
}

TEST_CASE("parseConsoleFilter rejects an unknown level name", "[app][console]")
{
    const Result<ConsoleFilter> parsed = app::parseConsoleFilter("level=critical");
    CHECK_FALSE(parsed.ok());
}
