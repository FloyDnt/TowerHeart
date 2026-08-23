#include <th/text/localisation.hpp>

namespace th::text {

Result<StringTable> loadLanguageTable(const std::filesystem::path& path)
{
    return Error("Language.dat is not decoded yet: " + path.string() + " (see the plan: Phase 8)");
}

Result<std::vector<QuestEntry>> loadQuests(const std::filesystem::path& path)
{
    return Error("quest files are not decoded yet: " + path.string() + " (see the plan: Phase 8)");
}

} // namespace th::text
