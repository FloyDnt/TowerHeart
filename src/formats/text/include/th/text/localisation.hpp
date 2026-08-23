#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <string>
#include <vector>

// Text assets: localisation tables (Language.dat), quests (.spf) and the
// string side of the system pack. All of them are research targets; the
// structures below are the intended public shape.
namespace th::text {

struct StringEntry
{
    std::string key;
    std::string value; // UTF-8
};

struct StringTable
{
    std::string language;
    std::vector<StringEntry> entries;
};

[[nodiscard]] Result<StringTable> loadLanguageTable(const std::filesystem::path& path);

struct QuestEntry
{
    u32 id = 0;
    std::string name;
    std::vector<std::string> fields;
};

[[nodiscard]] Result<std::vector<QuestEntry>> loadQuests(const std::filesystem::path& path);

} // namespace th::text
