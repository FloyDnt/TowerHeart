// The links of the quests: the call sites of the nine quest functions per
// quest and per function, the edges out of the OnCompleted chunks, and the
// chunks of the installation they are read from.

#include "test_env.hpp"
#include "text_builders.hpp"

#include <th/core/file.hpp>
#include <th/lab/quest_links.hpp>
#include <th/script/compile.hpp>
#include <th/script/lua50.hpp>
#include <th/text/quests.hpp>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace th;
using th::test::gameRootOrSkip;

namespace {

Bytes compiled(const std::string& source)
{
    const script::Compiled code = script::compile(source);
    REQUIRE(code);
    return *code;
}

lab::ScriptChunk chunkOf(lab::ChunkKind kind, const std::string& name, const std::string& source)
{
    const Bytes code = compiled(source);
    Result<script::LuaChunk> chunk = script::parseChunk(code);
    REQUIRE(chunk);
    return lab::ScriptChunk{lab::ChunkPlace{kind, "Maps/Built.omp", name, name}, std::move(*chunk)};
}

/// Three quests: A with an OnCompleted chunk that enables B and reads itself,
/// B and C without one.
std::vector<quest::Quest> builtQuests(Bytes& file)
{
    test::texts::QuestSpec a{.id = 10, .name = "A"};
    a.chunk = compiled("if GetQuestCompletedEvil(\"A\") then\n  Trace(\"evil\")\nend\nSetQuestEnabled(\"B\")\n");
    file = test::texts::questFileOf({a, {.id = 11, .name = "B"}, {.id = 12, .name = "C"}});
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(file);
    REQUIRE(quests);
    return *quests;
}

} // namespace

TEST_CASE("a quest function is told by its name and tied by what it does", "[quest][links]")
{
    CHECK(lab::questFunctionName(lab::QuestFunction::SetCompletedSilent) == "SetQuestCompletedSilent");
    CHECK(lab::questFunctionNamed("IncreaseQuestCounter") == lab::QuestFunction::IncreaseCounter);
    CHECK_FALSE(lab::questFunctionNamed("SetQuestEnable"));
    CHECK(lab::questTie(lab::QuestFunction::SetEnabled) == lab::QuestTie::Enables);
    CHECK(lab::questTie(lab::QuestFunction::SetCompletedEvil) == lab::QuestTie::Completes);
    CHECK(lab::questTie(lab::QuestFunction::IncreaseCounter) == lab::QuestTie::Counts);
    CHECK(lab::questTie(lab::QuestFunction::GetCounter) == lab::QuestTie::Reads);
    CHECK(lab::questTieName(lab::QuestTie::Completes) == "completes");
    CHECK(lab::chunkKindName(lab::ChunkKind::CutsceneEvent) == "cutscene event");
    CHECK(lab::chunkKindNamed(lab::ChunkKind::MapScript));
    CHECK(lab::chunkKindNamed(lab::ChunkKind::MapChunk));
    // the items 45, 122 and 123 are map chunks, as thcli script calls them
    CHECK(lab::chunkKindName(lab::ChunkKind::MapChunk) == "map chunk");
}

namespace {

/// The OnCompleted chunk of A, a map script that names all three quests, a
/// cutscene event that names no record, a template whose quest is no
/// constant, and a script that calls no quest function.
std::vector<lab::ScriptChunk> builtChunks(ByteSpan file, const std::vector<quest::Quest>& quests)
{
    Result<std::vector<lab::ScriptChunk>> chunks = lab::questFileChunks(file, quests, "Resources/System_Quests.spf");
    REQUIRE(chunks);
    REQUIRE(chunks->size() == 1);
    CHECK(chunks->front().place.kind == lab::ChunkKind::QuestCompleted);
    CHECK(chunks->front().place.name == "A");
    CHECK(chunks->front().place.selector == "0");
    chunks->push_back(chunkOf(lab::ChunkKind::MapScript, "start",
                              "SetQuestEnabled(\"A\")\nif GetQuestEnabled(\"B\") then\n  "
                              "SetQuestCompleted(\"B\", true)\nend\nIncreaseQuestCounter(\"C\", 1)\n"));
    chunks->push_back(chunkOf(lab::ChunkKind::CutsceneEvent, "CS / Script", "SetQuestCompletedSilent(\"GONE\")\n"));
    chunks->push_back(chunkOf(lab::ChunkKind::Template, "Lever", "local q = PickQuest()\nSetQuestEnabled(q)\n"));
    chunks->push_back(chunkOf(lab::ChunkKind::MapScript, "idle", "Trace(\"nothing of a quest\")\n"));
    return std::move(*chunks);
}

} // namespace

TEST_CASE("the links of built chunks: the sites per quest and the calls of an OnCompleted chunk", "[quest][links]")
{
    Bytes file;
    const std::vector<quest::Quest> quests = builtQuests(file);
    const lab::QuestLinks links = lab::questLinks(quests, builtChunks(file, quests));
    CHECK(links.chunksRead == 5);
    // the chunk without a site is left out
    REQUIRE(links.chunks.size() == 4);
    CHECK(links.chunks[1].name == "start");
    REQUIRE(links.sites.size() == 8);
    CHECK(links.sitesOf(lab::QuestFunction::SetEnabled) == 3);
    CHECK(links.sitesIn(lab::ChunkKind::MapScript) == 4);
    CHECK(links.sitesOf(size_t{1}) == std::vector<size_t>{2, 3, 4, 5});

    // A: enabled by the map script, read by its own chunk, which enables B
    const lab::QuestTies& a = links.quests[0];
    REQUIRE(a.enabledBy.size() == 1);
    CHECK(links.sites[a.enabledBy[0]].text == "SetQuestEnabled(\"A\")");
    CHECK(links.sites[a.enabledBy[0]].line == 1);
    REQUIRE(a.readBy.size() == 1);
    CHECK(links.chunks[links.sites[a.readBy[0]].chunk].kind == lab::ChunkKind::QuestCompleted);
    REQUIRE(a.chunk);
    CHECK(links.chunks[*a.chunk].name == "A");
    // every call of the chunk, the one that is no quest function without a site
    REQUIRE(a.completion.size() == 3);
    CHECK(a.completion[0].site);
    CHECK(a.completion[1].text == "Trace(\"evil\")");
    CHECK_FALSE(a.completion[1].site);
    CHECK(a.completion[2].line == 4);

    const lab::QuestTies& b = links.quests[1];
    CHECK(b.enabledBy.size() == 1);
    CHECK(b.completedBy.size() == 1);
    CHECK(b.readBy.size() == 1);
    CHECK_FALSE(b.chunk);
    CHECK(links.quests[2].countedBy.size() == 1);
}

TEST_CASE("the links of built chunks: one edge out of an OnCompleted chunk, a name of no record, no constant",
          "[quest][links]")
{
    Bytes file;
    const std::vector<quest::Quest> quests = builtQuests(file);
    const lab::QuestLinks links = lab::questLinks(quests, builtChunks(file, quests));
    // the completion of A enables B; the read of A by its own chunk is no edge
    REQUIRE(links.edges.size() == 1);
    CHECK(links.edges[0].from == 0);
    CHECK(links.edges[0].to == 1);
    CHECK(links.sites[links.edges[0].site].function == lab::QuestFunction::SetEnabled);

    // a name of no record and a quest that is no constant keep their site
    REQUIRE(links.sites.size() == 8);
    CHECK(links.notConstant == 1);
    CHECK(links.noRecord == 1);
    const lab::QuestSite& gone = links.sites[6];
    CHECK(gone.quest == "GONE");
    CHECK(gone.constant);
    CHECK_FALSE(gone.record);
    CHECK_FALSE(links.sites[7].constant);
    CHECK(links.sites[7].quest.empty());
}

TEST_CASE("a condition of an entity keeps its spawner and its walk, and one that is no Lua is named, not read",
          "[quest][links]")
{
    Bytes file;
    const std::vector<quest::Quest> quests = builtQuests(file);
    lab::ScriptChunk condition = chunkOf(lab::ChunkKind::EntityCondition, "GUARD / line 2",
                                         "if GetQuestCompleted(\"B\") then\n  return true\nend\nreturn false\n");
    condition.place.selector = "21/20/#'BASE'/32/#'GUARD'/49/#@2/20/25";
    condition.place.entity = 33554502;
    lab::ScriptChunk broken{lab::ChunkPlace{lab::ChunkKind::EntityCondition, "Maps/Built.omp", "GUARD / line 3", {}, 7},
                            {},
                            "line 1: `=' expected near `=='"};
    const lab::QuestLinks links = lab::questLinks(quests, {condition, broken});
    CHECK(links.chunksRead == 2);
    REQUIRE(links.sites.size() == 1);
    CHECK(links.chunks[links.sites[0].chunk].entity == 33554502);
    CHECK(links.chunks[links.sites[0].chunk].selector == "21/20/#'BASE'/32/#'GUARD'/49/#@2/20/25");
    CHECK(links.sitesIn(lab::ChunkKind::EntityCondition) == 1);
    CHECK(links.quests[1].readBy == std::vector<size_t>{0});
    CHECK(links.edges.empty());
    REQUIRE(links.notCompiled.size() == 1);
    CHECK(links.notCompiled[0].place.name == "GUARD / line 3");
    CHECK(links.notCompiled[0].message == "line 1: `=' expected near `=='");
    CHECK(lab::chunkKindName(lab::ChunkKind::EntityCondition) == "entity condition");
    CHECK(lab::chunkKindNamed(lab::ChunkKind::EntityCondition));
}

namespace {

/// The links of the installation, read once for the cases below, and how
/// long the read of the chunks and the linking took.
struct Installed
{
    std::vector<quest::Quest> quests;
    std::vector<lab::ScriptChunk> chunks;
    lab::QuestLinks links;
    double readSeconds = 0.0;
    double linkSeconds = 0.0;
};

const Installed& installed(const std::filesystem::path& root)
{
    static const Installed made = [&root] {
        Installed out;
        Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / "Resources" / "System_Quests.spf");
        REQUIRE(quests);
        out.quests = std::move(*quests);
        const auto start = std::chrono::steady_clock::now();
        Result<std::vector<lab::ScriptChunk>> chunks = lab::installationChunks(root);
        REQUIRE(chunks);
        out.chunks = std::move(*chunks);
        const auto read = std::chrono::steady_clock::now();
        out.links = lab::questLinks(out.quests, out.chunks);
        out.readSeconds = std::chrono::duration<double>(read - start).count();
        out.linkSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - read).count();
        return out;
    }();
    return made;
}

} // namespace

TEST_CASE("the chunks of the installation by their kind, the copy of the quest file left out", "[quest][links][game]")
{
    const Installed& all = installed(gameRootOrSkip());
    std::map<lab::ChunkKind, size_t> kinds;
    size_t unnamed = 0;
    for (const lab::ScriptChunk& chunk : all.chunks) {
        kinds[chunk.place.kind] += 1;
        unnamed += chunk.place.selector.empty() ? 1 : 0;
    }
    // the 7 505 chunks of the list based files but the 28 of the copy at 70/99,
    // and the 390 conditions the maps keep as source
    CHECK(all.chunks.size() == 7867);
    CHECK(kinds[lab::ChunkKind::EntityCondition] == 390);
    CHECK(kinds[lab::ChunkKind::QuestCompleted] == 28);
    CHECK(kinds[lab::ChunkKind::MapScript] == 4890);
    CHECK(kinds[lab::ChunkKind::MapChunk] == 85 + 11); // 33, 36, 127 and 45, 122, 123
    CHECK(kinds[lab::ChunkKind::CutsceneEvent] == 1210);
    CHECK(kinds[lab::ChunkKind::Template] == 1101);
    CHECK(kinds[lab::ChunkKind::Buyable] == 90);
    CHECK(kinds[lab::ChunkKind::DebugCommand] == 62);
    // every chunk carries what opens it, the 1 696 of a map outside item 25 a walk
    CHECK(unnamed == 0);
    WARN("quest links: " << all.chunks.size() << " chunks read in " << all.readSeconds << " s, linked in "
                         << all.linkSeconds << " s");
}

TEST_CASE("the links of the installation: the sites by function and by kind, no edge", "[quest][links][game]")
{
    const Installed& all = installed(gameRootOrSkip());
    const lab::QuestLinks& links = all.links;
    CHECK(links.chunksRead == 7867);
    // the 686 sites of the byte code the files keep and the 154 of the conditions
    CHECK(links.sites.size() == 840);
    CHECK(links.notConstant == 0);
    CHECK(links.noRecord == 19);
    CHECK(links.edges.empty());
    // the chunks that hold a site (287 of byte code, 126 conditions), and the
    // 22 OnCompleted chunks that hold none
    CHECK(links.chunks.size() == 287 + 126 + 22);
    // one condition is no Lua
    REQUIRE(links.notCompiled.size() == 1);
    CHECK(links.notCompiled[0].place.file == "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp");
    CHECK(links.notCompiled[0].place.name == "SLAVE1 / line 0");
    CHECK(links.notCompiled[0].place.entity == 33555323);
    CHECK(links.notCompiled[0].message == "line 1: `=' expected near `=='");

    const std::array<size_t, lab::kQuestFunctionCount> perFunction = {96, 77, 155, 9, 26, 137, 269, 51, 20};
    for (size_t i = 0; i < perFunction.size(); ++i) {
        INFO(lab::questFunctionName(static_cast<lab::QuestFunction>(i)));
        CHECK(links.sitesOf(static_cast<lab::QuestFunction>(i)) == perFunction[i]);
    }
    const std::array<size_t, lab::kChunkKindCount> perKind = {6, 436, 62 + 22, 14, 128, 0, 18, 154};
    size_t named = 0;
    for (size_t i = 0; i < perKind.size(); ++i) {
        const auto kind = static_cast<lab::ChunkKind>(i);
        INFO(lab::chunkKindName(kind));
        CHECK(links.sitesIn(kind) == perKind[i]);
        named += lab::chunkKindNamed(kind) ? links.sitesIn(kind) : 0;
    }
    // every site lies in a chunk a name reaches, 252 of them by a walk
    CHECK(named == 840);
}

TEST_CASE("the links of the installation per quest: who enables, completes, counts and reads", "[quest][links][game]")
{
    const Installed& all = installed(gameRootOrSkip());
    const lab::QuestLinks& links = all.links;
    REQUIRE(links.quests.size() == 82);
    std::array<size_t, 4> quests{};
    std::array<size_t, 4> sites{};
    size_t withChunk = 0;
    size_t completionCalls = 0;
    for (const lab::QuestTies& ties : links.quests) {
        const std::array<const std::vector<size_t>*, 4> each = {&ties.enabledBy, &ties.completedBy, &ties.countedBy,
                                                                &ties.readBy};
        for (size_t i = 0; i < each.size(); ++i) {
            quests[i] += each[i]->empty() ? 0 : 1;
            sites[i] += each[i]->size();
        }
        withChunk += ties.chunk ? 1 : 0;
        completionCalls += ties.completion.size();
    }
    CHECK(quests == std::array<size_t, 4>{67, 76, 8, 73});
    // the 821 sites that name a record: 94 enable, 238 complete, 25 count, 464 read
    CHECK(sites == std::array<size_t, 4>{94, 238, 25, 464});
    CHECK(withChunk == 28);
    WARN("quest links: the 28 OnCompleted chunks make " << completionCalls << " calls");

    // the tower quest the executable enables as well
    const auto wizard = std::find_if(all.quests.begin(), all.quests.end(),
                                     [](const quest::Quest& each) { return each.name == "TOWER_WIZARD2"; });
    REQUIRE(wizard != all.quests.end());
    const lab::QuestTies& ties = links.quests[static_cast<size_t>(wizard - all.quests.begin())];
    CHECK(ties.enabledBy.size() == 3);
    CHECK(ties.completedBy.size() == 2);
    CHECK(links.chunks[links.sites[ties.enabledBy[0]].chunk].file == "Maps/Tower/Tower.omp");
}

TEST_CASE("the quests no site enables, completes and reads, the conditions of the maps counted", "[quest][links][game]")
{
    const Installed& all = installed(gameRootOrSkip());
    std::array<std::string, 3> without;
    for (size_t i = 0; i < all.quests.size(); ++i) {
        const lab::QuestTies& ties = all.links.quests[i];
        const std::array<bool, 3> none = {ties.enabledBy.empty(), ties.completedBy.empty(), ties.readBy.empty()};
        for (size_t k = 0; k < none.size(); ++k) {
            without[k] += none[k] ? all.quests[i].name + " " : std::string();
        }
    }
    // a condition sets no quest: the first two lists are those of the byte code
    CHECK(without[0] == "D1_WORKSHOP D2_GROVE_BETRAYER D4_FREE_ELVES PEASANT_KILLS_1 PEASANT_KILLS_20 "
                        "PEASANT_KILLS_100 PEASANT_KILLS_500 FEMALE_KILLS_10 ELF_KILLS_10 HARRASS_PEASANTS "
                        "SUPRESS_SPREE TRASH_HOMES TRASH_TOWNS SLUG_FEEDER BAR_FIGHT ");
    CHECK(without[1] == "D1S2_WHEELSPOKES D2S3_KEYS D4_FREE_ELVES D4S1_MINECARTS D4S3_SPOKES TOWER_MINIONS ");
    // 20 quests are read by no byte code; a condition reads eleven of them
    CHECK(without[2] == "D1_SLAVECAMP D1_CHECKVILLAGE D1_LADY D2_ROOTSOURCE D2_ROOTNODES D3_VELVET D5_FINDJEWEL "
                        "D5_CAPTUREJEWEL1 TOWER_WIZARD1 ");

    // the sites of the conditions: the entity, the walk, 154 reads of 35 quests
    std::map<std::string, size_t> perMap;
    std::set<std::string> read;
    for (const lab::QuestSite& site : all.links.sites) {
        const lab::ChunkPlace& chunk = all.links.chunks[site.chunk];
        if (chunk.kind != lab::ChunkKind::EntityCondition) {
            continue;
        }
        CHECK(lab::questTie(site.function) == lab::QuestTie::Reads);
        CHECK(chunk.entity != 0);
        perMap[chunk.file.substr(chunk.file.rfind('/') + 1)] += 1;
        read.insert(site.quest);
    }
    const std::map<std::string, size_t> expected = {
        {"Tower.omp", 55}, {"HalflingMain.omp", 21}, {"ElfMain.omp", 27}, {"PaladinMain.omp", 51}};
    CHECK(perMap == expected);
    CHECK(read.size() == 35);
}

TEST_CASE("the domains of the campaign are read from the system pack and from no other bytes", "[quest][links][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<Bytes> pack = file::readAll(root / "Resources" / "System.psp");
    REQUIRE(pack);
    Result<std::vector<lab::CampaignDomain>> domains = lab::campaignDomains(*pack);
    REQUIRE(domains);
    REQUIRE(domains->size() == 5);
    CHECK((*domains)[0].id == 1);
    CHECK((*domains)[0].name == "Mellow Hills");
    CHECK((*domains)[2].nameKey == "SYSTEM_RPK@DOMAIN_NAMES@D3");
    REQUIRE((*domains)[0].subMaps.size() == 6);
    CHECK((*domains)[0].subMaps[4].name == "CastleSpreeDungeon - Halfling");
    CHECK((*domains)[0].subMaps[4].nameKey.rfind("SYSTEM_RPK@SUB_DOMAIN_NAMES@", 0) == 0);
    CHECK((*domains)[4].subMaps.empty());

    const Bytes none = {1, 2, 3, 4};
    CHECK_FALSE(lab::campaignDomains(none));
}
