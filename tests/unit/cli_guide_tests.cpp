// The guide baked into thcli: every Markdown file of guide/ is a page whose id
// is its file name and whose text is the file, none larger than one call of
// the server takes; and the forms of thcli guide that list, print and search
// the pages.

#include "cli_builders.hpp"
#include "commands.hpp"
#include "guide_pages.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

using namespace th;
using th::test::cli::ran;
using th::test::cli::Ran;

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
        CHECK(page->summary.size() < 200);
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

TEST_CASE("thcli guide lists the pages, prints one as it is and finds the lines that hold a text", "[cli]")
{
    REQUIRE_FALSE(cli::guidePages().empty());
    const cli::GuidePage& first = cli::guidePages().front();
    const Ran list = ran(cli::runGuide, {"guide", "--json"});
    REQUIRE(list.code == 0);
    Result<json::Value> pages = json::parse(list.out);
    REQUIRE(pages);
    REQUIRE(pages->get("pages").size() == cli::guidePages().size());
    const json::Value& row = pages->get("pages").asArray().front();
    CHECK(row.get("id").asString() == first.id);
    CHECK(row.get("title").asString() == first.title);
    CHECK(row.get("bytes").asInt() == static_cast<long long>(first.text.size()));
    CHECK(row.get("summary").asString() == first.summary);
    const Ran text = ran(cli::runGuide, {"guide"});
    CHECK(text.code == 0);
    CHECK(text.out.find(first.title) != std::string::npos);

    const Ran page = ran(cli::runGuide, {"guide", std::string(first.id)});
    CHECK(page.code == 0);
    CHECK(page.out == first.text);
    const Ran pageJson = ran(cli::runGuide, {"guide", std::string(first.id), "--json"});
    Result<json::Value> document = json::parse(pageJson.out);
    REQUIRE(document);
    CHECK(document->get("text").asString() == first.text);
    const Ran missing = ran(cli::runGuide, {"guide", "no-such-page"});
    CHECK(missing.code == 1);
    CHECK(missing.error.find("no-such-page is no page") != std::string::npos);
}

TEST_CASE("thcli guide --search gives each line with its page, heading and line, and says when it cuts", "[cli]")
{
    // the title of a page is found case aside, under itself as its heading
    REQUIRE_FALSE(cli::guidePages().empty());
    const cli::GuidePage& first = cli::guidePages().front();
    std::string upper(first.title);
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return std::toupper(c); });
    const Ran found = ran(cli::runGuide, {"guide", "--search", upper, "--limit", "0", "--json"});
    REQUIRE(found.code == 0);
    Result<json::Value> document = json::parse(found.out);
    REQUIRE(document);
    CHECK_FALSE(document->get("cut").asBool());
    REQUIRE(document->get("lines").size() > 0);
    const json::Value& hit = document->get("lines").asArray().front();
    CHECK(hit.get("page").asString() == first.id);
    CHECK(hit.get("line").asInt() == 1);
    CHECK(hit.get("heading").asString() == first.title);
    // a word every page has, cut to one line
    const cli::GuideSearch all = cli::searchGuide("the", 0);
    REQUIRE(all.found > 1);
    CHECK(all.lines.size() == all.found);
    const Ran cut = ran(cli::runGuide, {"guide", "--search", "the", "--limit", "1", "--json"});
    Result<json::Value> one = json::parse(cut.out);
    REQUIRE(one);
    CHECK(one->get("cut").asBool());
    CHECK(one->get("found").asInt() == static_cast<long long>(all.found));
    CHECK(one->get("lines").size() == 1);
    const Ran cutText = ran(cli::runGuide, {"guide", "--search", "the", "--limit", "1"});
    CHECK(cutText.out.find("--limit 1 cut the rest") != std::string::npos);
    const Ran none = ran(cli::runGuide, {"guide", "--search", "no line holds this text 0x5f3a"});
    CHECK(none.code == 0);
    CHECK(none.out.empty());
}

TEST_CASE("a line of a block of code that starts with # is no heading for the search", "[cli]")
{
    const std::string text = "# Title\n\nThe lead.\n\n## Section\n\n```text\n# a comment, no heading\nmark one\n```\n\n"
                             "### Under it\n\nmark two\n";
    cli::GuidePage page;
    page.id = "made";
    page.title = "Title";
    page.text = text;
    const std::vector<cli::GuidePage> pages{page};
    const cli::GuideSearch found = cli::searchGuidePages(pages, "MARK", 0);
    REQUIRE(found.lines.size() == 2);
    CHECK(found.lines[0].heading == "Section");
    CHECK(found.lines[0].line == 9);
    CHECK(found.lines[1].heading == "Under it");
    // a heading line is found under itself
    const cli::GuideSearch heading = cli::searchGuidePages(pages, "under it", 0);
    REQUIRE(heading.lines.size() == 1);
    CHECK(heading.lines[0].heading == "Under it");
}
