// The guide baked into thcli: every Markdown file of guide/ is a page whose id
// is its file name and whose text is the file, none larger than one call of
// the server takes.

#include "guide_pages.hpp"

#include <th/core/file.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <set>
#include <string>

using namespace th;

TEST_CASE("every file of guide is a page baked into the tool, its id its file name", "[cli]")
{
    std::set<std::string> files;
    for (const auto& entry : std::filesystem::directory_iterator(TH_GUIDE_DIR)) {
        if (entry.path().extension() != ".md") {
            continue;
        }
        const std::string id = file::toUtf8(entry.path().stem());
        files.insert(id);
        INFO(id);
        const cli::GuidePage* page = cli::findGuidePage(id);
        REQUIRE(page != nullptr);
        Result<Bytes> bytes = file::readAll(entry.path());
        REQUIRE(bytes);
        std::string text(bytes->begin(), bytes->end());
        std::erase(text, '\r');
        CHECK(page->text == text);
        CHECK(page->text.size() <= cli::kLargestGuidePage);
        // the title is the first heading, the summary one sentence under it
        CHECK(text.starts_with("# " + page->title + "\n"));
        CHECK_FALSE(page->title.empty());
        CHECK_FALSE(page->summary.empty());
        CHECK(page->summary.size() < 240);
    }
    std::set<std::string> ids;
    for (const cli::GuidePage& page : cli::guidePages()) {
        ids.insert(std::string(page.id));
    }
    CHECK(ids == files);
    CHECK(std::is_sorted(cli::guidePages().begin(), cli::guidePages().end(),
                         [](const cli::GuidePage& a, const cli::GuidePage& b) { return a.id < b.id; }));
    CHECK(cli::findGuidePage("no such page") == nullptr);
}
