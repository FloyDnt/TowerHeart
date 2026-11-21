// The rows of the Quests document: the quests by domain and sub map, and
// under a quest its texts, its properties, the sites that tie it and the
// calls of its OnCompleted chunk.

#include "quest_tree.hpp"
#include "test_env.hpp"
#include "text_builders.hpp"

#include <th/core/file.hpp>
#include <th/lab/quest_links.hpp>
#include <th/script/compile.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

using namespace th;
using app::QuestRow;
using th::test::gameRootOrSkip;

namespace {

/// Three quests and what ties them: A of domain 1, B of its sub map 1, C of
/// no domain, whose OnCompleted chunk enables A; a map script that enables B
/// and reads A.
struct Built
{
    Bytes file;
    std::vector<quest::Quest> quests;
    std::vector<std::string> names;
    lab::QuestLinks links;
    std::vector<lab::CampaignDomain> domains;
};

lab::ScriptChunk mapScript(const std::string& name, const std::string& source)
{
    const script::Compiled code = script::compile(source);
    REQUIRE(code);
    Result<script::LuaChunk> chunk = script::parseChunk(*code);
    REQUIRE(chunk);
    return lab::ScriptChunk{lab::ChunkPlace{lab::ChunkKind::MapScript, "Maps/Built.omp", name, name},
                            std::move(*chunk)};
}

Built built()
{
    Built out;
    const script::Compiled code = script::compile("Trace(\"done\")\nSetQuestEnabled(\"A\")\n");
    REQUIRE(code);
    test::texts::QuestSpec a{.id = 10, .name = "A", .descriptionKey = "T@A@DESCRIPTION", .domain = 1};
    a.counterMax = 4;
    test::texts::QuestSpec b{.id = 11, .name = "B", .domain = 1, .subdomain = 1};
    test::texts::QuestSpec c{.id = 12, .name = "C"};
    c.chunk = *code;
    out.file = test::texts::questFileOf({a, b, c});
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(out.file);
    REQUIRE(quests);
    out.quests = std::move(*quests);
    Result<std::vector<lab::ScriptChunk>> chunks =
        lab::questFileChunks(out.file, out.quests, "Resources/System_Quests.spf");
    REQUIRE(chunks);
    chunks->push_back(mapScript("start", "SetQuestEnabled(\"B\")\nif GetQuestCompleted(\"A\") then\nend\n"));
    // the condition of a line of a spawner reads B
    lab::ScriptChunk condition = mapScript("GUARD / line 2", "return GetQuestCompleted(\"B\")\n");
    condition.place.kind = lab::ChunkKind::EntityCondition;
    condition.place.selector = "21/20/#'BASE'/32/#'GUARD'/49/#@2/20/25";
    condition.place.entity = 33554502;
    chunks->push_back(std::move(condition));
    out.links = lab::questLinks(out.quests, *chunks);
    for (const quest::Quest& each : out.quests) {
        out.names.push_back(each.name);
    }
    out.domains.push_back(lab::CampaignDomain{1, "Mellow Hills", "KEY@D1", {{"Mill", ""}, {"Cellar", ""}}});
    return out;
}

app::QuestTreeSource sourceOf(const Built& data)
{
    app::QuestTreeSource source;
    source.quests = &data.quests;
    source.domains = &data.domains;
    source.links = &data.links;
    source.linkedNames = &data.names;
    return source;
}

const QuestRow& childOf(const QuestRow& row, const std::string& label)
{
    for (const QuestRow& child : row.children) {
        if (child.label == label) {
            return child;
        }
    }
    FAIL("no row " << label << " under " << row.label);
    return row;
}

} // namespace

TEST_CASE("the tree of the quests: the domains, a sub map behind the quests of its domain, no domain last",
          "[app][quest]")
{
    const Built data = built();
    const std::vector<QuestRow> rows = app::questTree(sourceOf(data));
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].kind == QuestRow::Kind::Domain);
    CHECK(rows[0].label == "Mellow Hills");
    CHECK(rows[0].value == "domain 1");
    CHECK(rows[0].detail == "2 quests");
    REQUIRE(rows[0].children.size() == 2);
    CHECK(rows[0].children[0].kind == QuestRow::Kind::Quest);
    CHECK(rows[0].children[0].label == "A");
    CHECK(rows[0].children[0].value == "id 10");
    CHECK(rows[0].children[1].kind == QuestRow::Kind::SubMap);
    CHECK(rows[0].children[1].label == "Cellar");
    CHECK(rows[0].children[1].value == "sub map 1");
    CHECK(rows[0].children[1].children.front().label == "B");
    CHECK(rows[1].label == "No domain");
    CHECK(rows[1].children.front().label == "C");
    CHECK(app::questRowCount(rows) == 3);

    // without the table of the domains a domain is its id
    app::QuestTreeSource bare = sourceOf(data);
    bare.domains = nullptr;
    const std::vector<QuestRow> plain = app::questTree(bare);
    CHECK(plain[0].label == "Domain 1");
    CHECK(plain[0].children[1].label == "Sub map 1");

    // the search keeps the quests whose name or key holds the needle
    app::QuestTreeSource searched = sourceOf(data);
    searched.needle = "t@a@";
    const std::vector<QuestRow> found = app::questTree(searched);
    REQUIRE(found.size() == 1);
    CHECK(found[0].detail == "1 quest");
    CHECK(app::questRowCount(found) == 1);
}

TEST_CASE("under a quest: its keys, its properties, its chunk and the sites that tie it", "[app][quest]")
{
    const Built data = built();
    const std::vector<QuestRow> rows = app::questTree(sourceOf(data));
    const QuestRow& a = rows[0].children[0];
    CHECK(childOf(a, "Description").value == "T@A@DESCRIPTION");
    CHECK(childOf(a, "Done").detail == "no key");
    CHECK(childOf(a, "Domain").value == "1");
    CHECK(childOf(a, "Domain").detail == "Mellow Hills");
    CHECK(childOf(a, "Subdomain").value == "none");
    CHECK(childOf(a, "CounterMax").value == "4");
    CHECK(childOf(a, "ShowCorruption").value == "0");
    CHECK(childOf(a, "ShowCorruption").detail == "not in the record: the default");
    CHECK(childOf(a, "Script OnCompleted").value == "none");

    // enabled from the OnCompleted chunk of C: the one case that says what follows what
    const QuestRow& enabled = childOf(a, "Enabled by");
    CHECK(enabled.value == "1 site");
    REQUIRE(enabled.children.size() == 1);
    CHECK(enabled.children[0].kind == QuestRow::Kind::Site);
    CHECK(enabled.children[0].label == "SetQuestEnabled");
    CHECK(enabled.children[0].value == "C");
    CHECK(enabled.children[0].detail == "Resources/System_Quests.spf, quest, line 2; follows the completion of C");
    CHECK(enabled.children[0].scriptSelector == "0");
    CHECK(enabled.children[0].line == 2);
    CHECK(childOf(a, "Completed by").value == "no site of the files");

    // read by the map script, which names B as well
    const QuestRow& read = childOf(a, "Read by");
    REQUIRE(read.children.size() == 1);
    CHECK(read.children[0].value == "start");
    CHECK(read.children[0].scriptFile == "Maps/Built.omp");
    REQUIRE(read.children[0].children.size() == 1);
    CHECK(read.children[0].children[0].kind == QuestRow::Kind::Other);
    CHECK(read.children[0].children[0].label == "the same chunk: SetQuestEnabled");
    CHECK(read.children[0].children[0].quest == "B");
    CHECK(childOf(a, "Its completion sets").value == "no OnCompleted chunk");
}

TEST_CASE("a site in a condition opens the condition at its line, the row under it leads to the spawner",
          "[app][quest]")
{
    const Built data = built();
    const std::vector<QuestRow> rows = app::questTree(sourceOf(data));
    const QuestRow& b = rows[0].children[1].children[0];
    REQUIRE(b.label == "B");
    const QuestRow& read = childOf(b, "Read by");
    REQUIRE(read.children.size() == 1);
    const QuestRow& site = read.children[0];
    CHECK(site.label == "GetQuestCompleted");
    CHECK(site.value == "GUARD / line 2");
    CHECK(site.detail == "Maps/Built.omp, entity condition, line 1; the condition of a line of a spawner");
    CHECK(site.scriptFile == "Maps/Built.omp");
    CHECK(site.scriptSelector == "21/20/#'BASE'/32/#'GUARD'/49/#@2/20/25");
    CHECK(site.line == 1);
    CHECK(site.entity == 0);
    const QuestRow& spawner = childOf(site, "the spawner");
    CHECK(spawner.kind == QuestRow::Kind::Other);
    CHECK(spawner.value == "GUARD");
    CHECK(spawner.entity == 33554502);
    CHECK(spawner.scriptFile == "Maps/Built.omp");
    CHECK(spawner.scriptSelector.empty());
    // a site of byte code names no entity
    CHECK(childOf(b, "Enabled by").children[0].entity == 0);
}

TEST_CASE("the calls of an OnCompleted chunk, and a quest while the links are not read", "[app][quest]")
{
    const Built data = built();
    const std::vector<QuestRow> rows = app::questTree(sourceOf(data));
    const QuestRow& c = rows[1].children[0];
    const QuestRow& script = childOf(c, "Script OnCompleted");
    CHECK(script.scriptFile == "Resources/System_Quests.spf");
    CHECK(script.scriptSelector == "0");
    const QuestRow& completion = childOf(c, "Its completion sets");
    CHECK(completion.value == "2 calls");
    REQUIRE(completion.children.size() == 2);
    CHECK(completion.children[0].label == "line 1");
    CHECK(completion.children[0].value == "Trace(\"done\")");
    CHECK(completion.children[0].quest.empty());
    CHECK(completion.children[0].scriptSelector == "0");
    // the call that enables A goes to A
    CHECK(completion.children[1].quest == "A");
    CHECK(completion.children[1].detail == "enables A");

    app::QuestTreeSource waiting = sourceOf(data);
    waiting.links = nullptr;
    waiting.linkedNames = nullptr;
    const std::vector<QuestRow> early = app::questTree(waiting);
    const QuestRow& note = early[1].children[0].children.back();
    CHECK(note.kind == QuestRow::Kind::Note);
    CHECK(note.value == "being read off the chunks of the installation");
}

TEST_CASE("the tree of the installed quests: five domains, 82 quests, 821 sites under them", "[app][quest][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Built data;
    Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / "Resources" / "System_Quests.spf");
    REQUIRE(quests);
    data.quests = std::move(*quests);
    Result<std::vector<lab::ScriptChunk>> chunks = lab::installationChunks(root);
    REQUIRE(chunks);
    data.links = lab::questLinks(data.quests, *chunks);
    for (const quest::Quest& each : data.quests) {
        data.names.push_back(each.name);
    }
    Result<Bytes> pack = file::readAll(root / "Resources" / "System.psp");
    REQUIRE(pack);
    Result<std::vector<lab::CampaignDomain>> domains = lab::campaignDomains(*pack);
    REQUIRE(domains);
    data.domains = std::move(*domains);
    Result<text::LocalizationIndex> strings = text::LocalizationIndex::build(root, std::nullopt);
    REQUIRE(strings);
    app::QuestTreeSource source = sourceOf(data);
    source.strings = &*strings;

    const std::vector<QuestRow> rows = app::questTree(source);
    REQUIRE(rows.size() == 6);
    const std::vector<std::string> labels = {
        "Mellow Hills", "The Evernight Forest", "Heaven's Peak", "The Golden Halls", "Nuberia", "No domain"};
    const std::vector<std::string> counts = {"23 quests", "9 quests", "13 quests",
                                             "15 quests", "5 quests", "17 quests"};
    for (size_t i = 0; i < rows.size(); ++i) {
        CHECK(rows[i].label == labels[i]);
        CHECK(rows[i].detail == counts[i]);
    }
    CHECK(app::questRowCount(rows) == 82);
    CHECK(rows[0].children[0].label == "D1_WORLDSTONE");
    CHECK(rows[0].children[0].detail == "Retrieve the Tower Heart");
    // the two quests of the dungeon of Castle Spree stand under its sub map
    const QuestRow& dungeon = childOf(rows[0], "CastleSpreeDungeon - Halfling");
    REQUIRE(dungeon.children.size() == 2);
    CHECK(dungeon.children[0].label == "D1S4_ENDRAID");

    std::map<std::string, size_t> sites;
    const std::function<void(const QuestRow&)> count = [&](const QuestRow& row) {
        if (row.kind == QuestRow::Kind::Group) {
            sites[row.label] += row.children.size();
        }
        for (const QuestRow& child : row.children) {
            count(child);
        }
    };
    for (const QuestRow& row : rows) {
        count(row);
    }
    CHECK(sites["Enabled by"] == 94);
    CHECK(sites["Completed by"] == 238);
    CHECK(sites["Counted by"] == 25);
    CHECK(sites["Read by"] == 464);
    CHECK(sites["Its completion sets"] == 60);
}

TEST_CASE("the open rows are the user's: a place open until shut, a quest shut until opened, a search opens places",
          "[app][quest]")
{
    app::QuestOpenRows rows;
    // as the tree starts: the domains and sub maps open, the quests shut
    CHECK(rows.open("/domain 1", true, false));
    CHECK_FALSE(rows.open("D1_SERVANTS", false, false));
    rows.note("D1_SERVANTS", false, true);
    rows.note("/domain 2", true, false);
    CHECK(rows.open("D1_SERVANTS", false, false));
    CHECK_FALSE(rows.open("/domain 2", true, false));
    // a search never hides its hits: a shut domain above one stands open while it is on
    CHECK(rows.open("/domain 2", true, true));
    // and the tree after the search is the tree before it: the domain shut
    // again, the quest the search dropped still open
    CHECK_FALSE(rows.open("/domain 2", true, false));
    CHECK(rows.open("D1_SERVANTS", false, false));
    CHECK_FALSE(rows.open("D2_OBERON", false, true));
    rows.note("/domain 2", true, true);
    rows.note("D1_SERVANTS", false, false);
    CHECK(rows.open("/domain 2", true, false));
    CHECK_FALSE(rows.open("D1_SERVANTS", false, false));
    rows.note("D2_OBERON", false, true);
    rows.clear();
    CHECK_FALSE(rows.open("D2_OBERON", false, false));
}

TEST_CASE("a key that names no string of the tables says so, an empty one stays no key", "[app][quest]")
{
    const Built data = built();
    const text::LocalizationIndex strings = text::LocalizationIndex::fromTables({}, text::Language::English);
    app::QuestTreeSource source = sourceOf(data);
    source.strings = &strings;
    const std::vector<QuestRow> rows = app::questTree(source);
    const QuestRow& a = rows[0].children[0];
    CHECK(childOf(a, "Description").value == "T@A@DESCRIPTION");
    CHECK(childOf(a, "Description").detail == "no string of this key in the tables");
    CHECK(childOf(a, "Done").detail == "no key");
    // without the tables nothing is said of a key
    CHECK(childOf(app::questTree(sourceOf(data))[0].children[0], "Description").detail.empty());
}
