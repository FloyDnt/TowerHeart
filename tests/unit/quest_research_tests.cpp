// What ties the quests, read off the installation: the calls of the nine
// quest functions of the script API in every chunk, who enables and who
// completes each quest, what the OnCompleted chunks set, where the names of
// the domains a quest links to are, and every field of every quest record
// reached by its walk.

#include "chunk_sites.hpp"
#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/lua50.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace th;
using th::test::ChunkSite;
using th::test::filesWith;
using th::test::gameRootOrSkip;
using th::test::placeOf;
using th::test::siteOf;

namespace {

constexpr std::array<std::string_view, 9> kQuestFunctions = {
    "SetQuestEnabled", "SetQuestCompleted", "SetQuestCompletedEvil", "SetQuestCompletedSilent", "IncreaseQuestCounter",
    "GetQuestEnabled", "GetQuestCompleted", "GetQuestCompletedEvil", "GetQuestCounter",
};

/// One call of a quest function, as the census finds it.
struct Site
{
    std::string file;
    std::string place; // placeOf(), the items of a map told apart: "map 123"
    u64 chunk = 0;     // where the chunk starts in its file
    std::string owner; // the quest whose field 48 holds the chunk, in the quest file
    std::string function;
    bool constant = false; // the first argument is a string constant
    std::string quest;
    i32 line = 0;
};

struct Census
{
    std::vector<Site> sites;
    std::map<std::string, u64> chunks; // per place of placeOf()
    std::vector<quest::Quest> quests;
};

/// The quests of the file whose field 48 holds a chunk, by where it starts.
std::map<u64, std::string> ownersOf(const std::vector<quest::Quest>& quests)
{
    std::map<u64, std::string> owners;
    for (const quest::Quest& each : quests) {
        const quest::Field* script = each.field(48);
        if (script != nullptr && script->kind == quest::ValueKind::Script) {
            owners[script->data.offset] = each.name;
        }
    }
    return owners;
}

void addSites(const script::LuaChunk& chunk, Site base, std::vector<Site>& out)
{
    for (const script::CallSite& call : script::callSites(chunk)) {
        if (std::find(kQuestFunctions.begin(), kQuestFunctions.end(), call.function) == kQuestFunctions.end()) {
            continue;
        }
        Site site = base;
        site.function = call.function;
        site.line = call.line;
        if (!call.arguments.empty()) {
            site.constant = call.arguments.front().kind == script::ArgKind::String;
            site.quest = call.arguments.front().text;
        }
        out.push_back(std::move(site));
    }
}

void censusOfFile(const std::filesystem::path& root, const std::filesystem::path& path, Census& out)
{
    Result<Bytes> data = file::readAll(path);
    REQUIRE(data);
    Result<lab::EditableFile> opened = lab::openEditable(std::move(*data), file::extension(path));
    REQUIRE(opened);
    const ByteSpan bytes = opened->bytes();
    std::map<u64, std::string> owners;
    if (opened->kind == container::FileKind::BareList) {
        Result<std::vector<quest::Quest>> quests = quest::parseQuests(bytes);
        REQUIRE(quests);
        owners = ownersOf(*quests);
        out.quests = std::move(*quests);
    }
    for (const Span& span : script::findChunks(bytes)) {
        const Result<script::LuaChunk> chunk = script::parseChunk(bytes.subspan(static_cast<size_t>(span.offset)));
        REQUIRE(chunk);
        ChunkSite site;
        for (const container::List& top : opened->tops) {
            if (!site.found) {
                site = siteOf(bytes, top, span.offset);
            }
        }
        REQUIRE(site.found);
        const std::string place = placeOf(opened->kind, site.path);
        out.chunks[place] += 1;
        Site base;
        base.file = file::toUtf8(std::filesystem::relative(path, root));
        base.place = place == "map other" ? "map " + std::to_string(site.path.front()) : place;
        base.chunk = span.offset;
        base.owner = owners.count(span.offset) != 0 ? owners[span.offset] : std::string();
        addSites(*chunk, std::move(base), out.sites);
    }
}

/// The census of every list based file of the installation, made once for
/// the cases of this file.
const Census& census()
{
    static const Census made = [] {
        Census out;
        const std::filesystem::path root = th::test::gameRoot();
        for (const std::filesystem::path& path : filesWith(root, {"omp", "prp", "psp", "pvp", "debug-vpk", "spf"})) {
            censusOfFile(root, path, out);
        }
        return out;
    }();
    return made;
}

/// The sites of the census but those of the copy of the quest file inside the
/// system pack, which are the sites of the file once more.
std::vector<Site> sitesOnce()
{
    std::vector<Site> out;
    for (const Site& site : census().sites) {
        if (site.place != "pack 70/99") {
            out.push_back(site);
        }
    }
    return out;
}

std::set<std::string> questNames()
{
    std::set<std::string> names;
    for (const quest::Quest& each : census().quests) {
        names.insert(each.name);
    }
    return names;
}

bool isSetter(std::string_view function)
{
    return function.substr(0, 3) == "Set" || function == "IncreaseQuestCounter";
}

} // namespace

TEST_CASE("research: the sites of the nine quest functions over every chunk of the installation",
          "[quest][script][game]")
{
    gameRootOrSkip();
    const Census& all = census();
    u64 chunks = 0;
    for (const auto& [place, count] : all.chunks) {
        chunks += count;
    }
    CHECK(chunks == 7505);
    CHECK(all.quests.size() == 82);
    CHECK(all.sites.size() == 692);

    // the copy of the quest file in the system pack holds the sites of the file once more
    std::vector<std::string> inFile;
    std::vector<std::string> inCopy;
    for (const Site& site : all.sites) {
        const std::string text = site.function + " " + site.quest + " " + std::to_string(site.line);
        if (site.place == "quest file") {
            inFile.push_back(text);
        } else if (site.place == "pack 70/99") {
            inCopy.push_back(text);
        }
    }
    CHECK(inFile.size() == 6);
    CHECK(inFile == inCopy);

    const std::vector<Site> sites = sitesOnce();
    CHECK(sites.size() == 686);
    // every site names its quest by a string constant
    CHECK(std::all_of(sites.begin(), sites.end(), [](const Site& site) { return site.constant; }));
}

TEST_CASE("research: the quest sites by function and by the place of their chunk, and the names of no record",
          "[quest][script][game]")
{
    gameRootOrSkip();
    const std::vector<Site> sites = sitesOnce();
    const std::set<std::string> names = questNames();
    // per function: the sites, those that name a record, the quests they name
    std::map<std::string, std::array<u64, 3>> perFunction;
    std::map<std::string, std::set<std::string>> quests;
    std::map<std::string, u64> perPlace;
    std::map<std::string, std::set<std::pair<std::string, u64>>> chunksOfPlace;
    std::set<std::string> files;
    std::map<std::string, u64> dead;
    for (const Site& site : sites) {
        perFunction[site.function][0] += 1;
        perPlace[site.place] += 1;
        chunksOfPlace[site.place].emplace(site.file, site.chunk);
        files.insert(site.file);
        if (names.count(site.quest) != 0) {
            perFunction[site.function][1] += 1;
            quests[site.function].insert(site.quest);
        } else {
            dead[site.quest] += 1;
        }
    }
    for (auto& [function, counts] : perFunction) {
        counts[2] = quests[function].size();
    }
    const std::map<std::string, std::array<u64, 3>> expectedFunctions = {
        {"SetQuestEnabled", {96, 94, 67}},         {"SetQuestCompleted", {77, 74, 55}},
        {"SetQuestCompletedEvil", {155, 155, 20}}, {"SetQuestCompletedSilent", {9, 9, 8}},
        {"IncreaseQuestCounter", {26, 25, 8}},     {"GetQuestEnabled", {131, 123, 44}},
        {"GetQuestCompleted", {160, 155, 52}},     {"GetQuestCompletedEvil", {12, 12, 7}},
        {"GetQuestCounter", {20, 20, 5}},
    };
    CHECK(perFunction == expectedFunctions);

    // the sites and the chunks that hold one, by the place of the chunk
    const std::map<std::string, std::array<u64, 2>> expectedPlaces = {
        {"map 25", {436, 221}}, {"pack template", {128, 32}}, {"pack 70/98", {18, 7}},
        {"quest file", {6, 6}}, {"map 33", {2, 1}},           {"map 36", {28, 5}},
        {"map 127", {32, 1}},   {"map 120", {14, 13}},        {"map 123", {22, 1}},
    };
    CHECK(perPlace.size() == expectedPlaces.size());
    u64 holders = 0;
    for (const auto& [place, counts] : expectedPlaces) {
        INFO(place);
        CHECK(perPlace[place] == counts[0]);
        CHECK(chunksOfPlace[place].size() == counts[1]);
        holders += chunksOfPlace[place].size();
    }
    CHECK(holders == 287);
    CHECK(files.size() == 36);

    // 19 sites name no record of the file: two quests of the Blue Cave that
    // were cut, a name with a typo and a name cut short
    const std::map<std::string, u64> expectedDead = {
        {"D3S1_GEYSER", 7}, {"D3S1_SERPENT", 7}, {"D4_OPEN_ROYALLHALLS", 4}, {"D4_ROYAL", 1}};
    CHECK(dead == expectedDead);
}

TEST_CASE("research: who enables and who completes a quest, and the quests no site of the files enables",
          "[quest][script][game]")
{
    gameRootOrSkip();
    std::set<std::string> enabled;
    std::set<std::string> completed;
    std::set<std::string> counted;
    std::set<std::string> read;
    for (const Site& site : sitesOnce()) {
        if (site.function == "SetQuestEnabled") {
            enabled.insert(site.quest);
        } else if (site.function == "IncreaseQuestCounter") {
            counted.insert(site.quest);
        } else if (isSetter(site.function)) {
            completed.insert(site.quest);
        } else {
            read.insert(site.quest);
        }
    }
    std::vector<std::string> notEnabled;
    std::vector<std::string> notCompleted;
    size_t named = 0;
    for (const quest::Quest& each : census().quests) {
        if (enabled.count(each.name) == 0) {
            notEnabled.push_back(each.name);
        }
        if (completed.count(each.name) == 0) {
            notCompleted.push_back(each.name);
        }
        named +=
            enabled.count(each.name) + completed.count(each.name) + counted.count(each.name) + read.count(each.name) !=
                    0
                ? 1
                : 0;
    }
    // every quest is named by a site; 67 are enabled by one and 76 completed
    CHECK(named == 82);
    // a quest no site enables: the workshop, the betrayal of the grove, the
    // elves of the slave camp and the twelve corruption titles the game counts
    // itself
    const std::vector<std::string> expectedNotEnabled = {
        "D1_WORKSHOP",       "D2_GROVE_BETRAYER", "D4_FREE_ELVES",   "PEASANT_KILLS_1", "PEASANT_KILLS_20",
        "PEASANT_KILLS_100", "PEASANT_KILLS_500", "FEMALE_KILLS_10", "ELF_KILLS_10",    "HARRASS_PEASANTS",
        "SUPRESS_SPREE",     "TRASH_HOMES",       "TRASH_TOWNS",     "SLUG_FEEDER",     "BAR_FIGHT"};
    CHECK(notEnabled == expectedNotEnabled);
    // a quest no site completes: five that end when their counter is full,
    // and the elves of the slave camp
    const std::vector<std::string> expectedNotCompleted = {"D1S2_WHEELSPOKES", "D2S3_KEYS",   "D4_FREE_ELVES",
                                                           "D4S1_MINECARTS",   "D4S3_SPOKES", "TOWER_MINIONS"};
    CHECK(notCompleted == expectedNotCompleted);
    size_t countedQuests = 0;
    for (const quest::Quest& each : census().quests) {
        countedQuests += counted.count(each.name);
    }
    CHECK(countedQuests == 8);
}

TEST_CASE("research: no OnCompleted chunk enables or completes a quest", "[quest][script][game]")
{
    gameRootOrSkip();
    size_t chunks = 0;
    for (const quest::Quest& each : census().quests) {
        const quest::Field* script = each.field(48);
        chunks += script != nullptr && script->kind == quest::ValueKind::Script ? 1 : 0;
    }
    CHECK(chunks == 28);
    // the six sites of the 28 chunks each read the evil ending of the quest
    // of the chunk: there is no edge from one quest to another
    size_t sites = 0;
    size_t edges = 0;
    for (const Site& site : sitesOnce()) {
        if (site.owner.empty()) {
            continue;
        }
        ++sites;
        CHECK(site.function == "GetQuestCompletedEvil");
        CHECK(site.quest == site.owner);
        edges += isSetter(site.function) ? 1 : 0;
    }
    CHECK(sites == 6);
    CHECK(edges == 0);
}

namespace {

/// A domain of the campaign as item 70 of the system pack holds it.
struct Domain
{
    std::string name;
    std::string key;
    std::vector<std::string> subMaps;
};

std::string textOf(ByteSpan file, const container::List& list, u32 id)
{
    const container::Entry* entry = list.find(id);
    return entry != nullptr && entry->size() > 4 ? container::readLengthString(file, *entry) : std::string();
}

/// The domain at item 70/<item>: field 2 its name, 49 {20 the key of its
/// name}, 42 {1 -> the sub maps, each a record with its name in field 2}.
Domain domainAt(ByteSpan file, const container::List& campaign, u32 item)
{
    Domain out;
    const container::Entry* entry = campaign.find(item);
    REQUIRE(entry != nullptr);
    const std::optional<container::List> domain = container::parseList(file, *entry);
    REQUIRE(domain);
    out.name = textOf(file, *domain, 2);
    if (const container::Entry* key = domain->find(49); key != nullptr && key->size() > 1) {
        out.key = textOf(file, *container::parseList(file, *key), 20);
    }
    const container::Entry* subs = domain->find(42);
    const std::optional<container::List> holder = subs ? container::parseList(file, *subs) : std::nullopt;
    const container::Entry* records = holder ? holder->find(1) : nullptr;
    const std::optional<container::List> list = records ? container::parseList(file, *records) : std::nullopt;
    for (const container::Entry& each : list ? list->entries : std::vector<container::Entry>()) {
        const std::optional<container::Record> record = container::parseRecord(file, each);
        REQUIRE(record);
        out.subMaps.push_back(textOf(file, record->list, 2));
    }
    return out;
}

} // namespace

TEST_CASE("research: the domains of the system pack name the ids of the quest fields 45 and 46", "[quest][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "System.psp");
    REQUIRE(pack);
    const ByteSpan bytes = pack->bytes();
    const container::Entry* item = pack->topList().find(70);
    REQUIRE(item != nullptr);
    const std::optional<container::List> campaign = container::parseList(bytes, *item);
    REQUIRE(campaign);
    // domain n is item 51 + n; its name key ends in D<n>
    std::vector<Domain> domains;
    for (u32 n = 1; n <= 5; ++n) {
        domains.push_back(domainAt(bytes, *campaign, 51 + n));
        CHECK(domains.back().key == "SYSTEM_RPK@DOMAIN_NAMES@D" + std::to_string(n));
    }
    const std::vector<std::string> names = {"Mellow Hills", "The Evernight Forest", "Heaven's Peak", "The Golden Halls",
                                            "Nuberia"};
    const std::vector<size_t> subCounts = {6, 3, 6, 6, 0};
    for (size_t i = 0; i < domains.size(); ++i) {
        CHECK(domains[i].name == names[i]);
        CHECK(domains[i].subMaps.size() == subCounts[i]);
    }

    Result<std::vector<quest::Quest>> quests = quest::loadQuests(root / "Resources" / "System_Quests.spf");
    REQUIRE(quests);
    size_t withDomain = 0;
    std::map<std::string, std::string> subMapOf;
    for (const quest::Quest& each : *quests) {
        const quest::Field* domain = each.field(45);
        const quest::Field* sub = each.field(46);
        REQUIRE(domain != nullptr);
        REQUIRE(sub != nullptr);
        if (domain->kind != quest::ValueKind::Count) {
            // a quest without a domain has no sub map
            CHECK(sub->kind == quest::ValueKind::Byte);
            continue;
        }
        ++withDomain;
        REQUIRE(domain->number >= 1);
        REQUIRE(domain->number <= 5);
        CHECK(each.name.rfind("D" + std::to_string(domain->number), 0) == 0);
        if (sub->kind == quest::ValueKind::Count) {
            const Domain& of = domains[static_cast<size_t>(domain->number - 1)];
            REQUIRE(sub->number >= 0);
            REQUIRE(static_cast<size_t>(sub->number) < of.subMaps.size());
            subMapOf[each.name] = of.subMaps[static_cast<size_t>(sub->number)];
        }
    }
    CHECK(withDomain == 65);
    CHECK(subMapOf.size() == 13);
    CHECK(subMapOf["D1S4_ENDRAID"] == "CastleSpreeDungeon - Halfling");
    CHECK(subMapOf["D3_SUCCUBUS"] == "Red Light Inn - Paladin");
    std::string all;
    for (const auto& [quest, subMap] : subMapOf) {
        all += quest + " = " + subMap + "; ";
    }
    WARN("the sub maps of the 13 quests: " << all);
}

namespace {

/// The bytes of the field a walk names, and none when the walk is refused.
std::optional<Span> walkedSpan(const lab::EditableFile& file, const std::string& walk)
{
    Result<lab::WalkField> walked = lab::placeOnWalk(file, walk);
    if (!walked) {
        return std::nullopt;
    }
    Result<std::vector<container::ChainStep>> chain = lab::chainOf(file, walked->place);
    REQUIRE(chain);
    return chain->back().list.entries[chain->back().entry].data;
}

/// The walks that reach the value of `field` behind `record`, and the bytes
/// each has to name; none for a block left at a zero byte.
std::vector<std::pair<std::string, Span>> walksOf(ByteSpan file, const std::string& record, const quest::Field& field)
{
    const std::string base = record + "/" + std::to_string(field.id);
    if (field.kind == quest::ValueKind::Key || field.kind == quest::ValueKind::Count) {
        const container::List block = *container::parseList(file, field.data);
        // a reference block is named by itself as well: its key is its value
        std::vector<std::pair<std::string, Span>> out = {{base + "/20", block.entries.front().data}};
        if (field.kind == quest::ValueKind::Key) {
            out.emplace_back(base, block.entries.front().data);
        }
        return out;
    }
    if (field.kind == quest::ValueKind::Script) {
        // the reader hands out the byte code; the block is the list around it
        return {{base + "/23", field.data}};
    }
    const bool block = field.kind == quest::ValueKind::Byte && field.id != 54 && field.id != 55;
    return block ? std::vector<std::pair<std::string, Span>>()
                 : std::vector<std::pair<std::string, Span>>{{base, field.data}};
}

/// Every field of every quest of `file` walked from `prefix`: the values
/// reached and the blocks left at a zero byte, which a walk names no value in.
std::pair<size_t, size_t> walkQuests(const lab::EditableFile& file, const std::vector<quest::Quest>& quests,
                                     const std::string& prefix, u64 shift)
{
    size_t reached = 0;
    size_t empty = 0;
    for (const quest::Quest& each : quests) {
        const std::string record = prefix + "/#" + std::to_string(each.id);
        for (const quest::Field& field : each.fields) {
            quest::Field moved = field;
            moved.data = Span{field.data.offset + shift, field.data.end + shift};
            const auto walks = walksOf(file.bytes(), record, moved);
            empty += walks.empty() ? 1 : 0;
            for (const auto& [walk, span] : walks) {
                INFO(walk);
                const std::optional<Span> got = walkedSpan(file, walk);
                REQUIRE(got);
                CHECK(got->offset == span.offset);
                CHECK(got->end == span.end);
                ++reached;
            }
        }
    }
    return {reached, empty};
}

} // namespace

TEST_CASE("research: every field of every quest is reached by its walk, in the file and in the copy of the pack",
          "[quest][edit][walk][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Result<Bytes> data = file::readAll(root / "Resources" / "System_Quests.spf");
    REQUIRE(data);
    Result<lab::EditableFile> loose = lab::openEditable(std::move(*data), "spf");
    REQUIRE(loose);
    Result<std::vector<quest::Quest>> quests = quest::parseQuests(loose->bytes());
    REQUIRE(quests);
    size_t fields = 0;
    for (const quest::Quest& each : *quests) {
        fields += each.fields.size();
    }
    CHECK(fields == 865);
    const auto [reached, empty] = walkQuests(*loose, *quests, "1", 0);
    CHECK(reached + empty - 158 == fields); // each of the 158 keys is reached twice, by its block and by its field 20
    CHECK(reached == 631);
    CHECK(empty == 392);

    // the copy of the pack: the same walks behind 70/99/11, the bytes of the
    // file moved to where field 11 starts
    Result<Bytes> packData = file::readAll(root / "Resources" / "System.psp");
    REQUIRE(packData);
    Result<lab::EditableFile> pack = lab::openEditable(std::move(*packData), "psp");
    REQUIRE(pack);
    const std::optional<Span> copy = walkedSpan(*pack, "70/99/10");
    REQUIRE(copy);
    CHECK(container::readU32(pack->bytes(), container::Entry{10, *copy}) == loose->size());
    // field 11 follows field 10 in the list of 70/99
    const u64 start = copy->end;
    const ByteSpan held = pack->bytes().subspan(static_cast<size_t>(start), static_cast<size_t>(loose->size()));
    REQUIRE(std::equal(held.begin(), held.end(), loose->bytes().begin(), loose->bytes().end()));
    const auto [reachedCopy, emptyCopy] = walkQuests(*pack, *quests, "70/99/11", start);
    CHECK(reachedCopy == reached);
    CHECK(emptyCopy == empty);
}
