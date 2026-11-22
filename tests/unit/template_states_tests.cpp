// The states of the structure templates: three templates of the Tower as the
// index reads them, the states map --entities --json lists beside the model,
// and the census of every list of states of the installation ([.sweep]).

#include "cli_builders.hpp"
#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/map/map.hpp>
#include <th/map/template_index.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace th;
using namespace th::test;
using th::test::cli::dispatched;
using th::test::cli::Ran;

namespace {

constexpr u32 kThrone = 163'578'639;       // ThroneRoom_ThroneBroken_025
constexpr u32 kCeiling = 163'578'640;      // ThroneRoom_CeilingBroken_035
constexpr u32 kPillarStatue = 163'578'648; // Walkway_PillarStatueBroken_087
constexpr u32 kThroneEntity = 33'554'446;  // BLOCK_025 of Tower.omp
constexpr u32 kStatueEntity = 33'554'467;  // BLOCK_092, Walkway_SittingStatueBroken_092: no model in state 0
const std::string kStandIn{map::kStateStandIn};

const map::TemplateIndex& installationIndex()
{
    const TemplateFixture& fixture = TemplateFixture::instance();
    INFO(fixture.failure());
    REQUIRE(fixture.index() != nullptr);
    return *fixture.index();
}

const map::ObjectTemplate& stateTemplate(const map::TemplateIndex& index, u32 id)
{
    const map::ObjectTemplate* tpl = index.find(id);
    INFO("template " << id);
    REQUIRE(tpl != nullptr);
    REQUIRE(tpl->states.size() == map::kTemplateStateCount);
    return *tpl;
}

std::string towerState(std::string_view kind, int chunk)
{
    return "[OVERLORDTOWER_" + std::string(kind) + "_OPTIMIZED]OBJ\\" + std::to_string(chunk);
}

} // namespace

TEST_CASE("three templates of the tower name the models of their states", "[templates][game]")
{
    gameRootOrSkip();
    const map::TemplateIndex& index = installationIndex();

    const map::ObjectTemplate& throne = stateTemplate(index, kThrone);
    CHECK(throne.modelChunk == kStandIn);
    CHECK(throne.states[0] == map::TemplateState{towerState("BROKEN", 140), "ThroneRoom_ThroneBroken_025"});
    CHECK(throne.states[1] == map::TemplateState{towerState("STATES", 141), "ThroneRoom_ThroneFixed_025"});
    CHECK(throne.states[5] == map::TemplateState{towerState("STATES", 145), "ThroneRoom_ThroneFinalCorrupt_025"});
    for (int n = 2; n <= 5; ++n) {
        CHECK(map::stateModel(throne, n) == towerState("STATES", 140 + n));
    }
    CHECK(map::stateModel(throne, 0) == towerState("BROKEN", 140));
    CHECK(map::stateModel(throne, 6).empty());
    CHECK(throne.states[7] == map::TemplateState{});

    // the ceiling keeps the name of its Fixed model alone in 42 to 44
    const map::ObjectTemplate& ceiling = stateTemplate(index, kCeiling);
    CHECK(ceiling.states[0].chunk == towerState("BROKEN", 135));
    CHECK(ceiling.states[1] == map::TemplateState{towerState("STATES", 136), "ThroneRoom_CeilingFixed_035"});
    for (const size_t n : {2u, 3u, 4u}) {
        CHECK(ceiling.states[n] == map::TemplateState{"", "ThroneRoom_CeilingFixed_035"});
        CHECK(map::stateModel(ceiling, static_cast<int>(n)).empty());
    }

    // the pillar statue names the stand-in in 40 and its first model by name in 41
    const map::ObjectTemplate& statue = stateTemplate(index, kPillarStatue);
    CHECK(statue.states[0] == map::TemplateState{kStandIn, "Dummy Model [DO NOT REMOVE]"});
    CHECK(statue.states[1] == map::TemplateState{"", "Walkway_PillarStatueMediumUncorrupted_087"});
    CHECK(statue.states[2] ==
          map::TemplateState{towerState("STATES", 228), "Walkway_PillarStatueMediumUncorrupted_087"});
    CHECK(map::stateModel(statue, 0).empty());
    CHECK(map::stateModel(statue, 1).empty());
    CHECK(map::stateModel(statue, 2) == towerState("STATES", 228));
}

/// The entity object of that id in the groups of a map document.
const json::Value* entityIn(const json::Value& document, u32 id)
{
    for (const json::Value& group : document.get("groups").asArray()) {
        for (const json::Value& entity : group.get("entities").asArray()) {
            if (entity.get("id").asInt() == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

/// The row of the entity of that id in a CSV of the entities of a map.
std::string rowOf(const std::string& csv, u32 id)
{
    const std::string head = std::to_string(id) + ",";
    for (size_t at = 0; at < csv.size();) {
        const size_t end = std::min(csv.find('\n', at), csv.size());
        if (csv.compare(at, head.size(), head) == 0) {
            return csv.substr(at, end - at);
        }
        at = end + 1;
    }
    return {};
}

TEST_CASE("map --entities --json lists the states of a piece beside its model", "[cli][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const Ran run = dispatched({"map", file::toUtf8(root / "Maps" / "Tower" / "Tower.omp"), "--entities", "--root",
                                file::toUtf8(root), "--json"});
    REQUIRE(run.code == 0);
    Result<json::Value> document = json::parse(run.out);
    REQUIRE(document);
    size_t listed = 0;
    for (const json::Value& group : document->get("groups").asArray()) {
        for (const json::Value& entity : group.get("entities").asArray()) {
            listed += entity.has("states") ? 1 : 0;
        }
    }
    // the pieces of the tower whose template lists states, 152, and of its 88
    // destructible props, every one with a list, those whose list links a
    // model in an entry
    CHECK(listed == 152 + 88);
    const json::Value* throne = entityIn(*document, kThroneEntity);
    REQUIRE(throne != nullptr);
    CHECK(throne->get("modelChunk").asString() == kStandIn); // field 50, as before
    // the model the piece is drawn and exported with, in state 0
    CHECK(throne->get("drawnModel").asString() == towerState("BROKEN", 140));
    const json::Value* statue = entityIn(*document, kStatueEntity);
    REQUIRE(statue != nullptr);
    CHECK(statue->get("modelChunk").asString() == kStandIn);
    CHECK(statue->get("drawnModel").asString().empty());
    const json::Value::Array& states = throne->get("states").asArray();
    REQUIRE(states.size() == map::kTemplateStateCount);
    CHECK(states[1].get("state").asInt() == 1);
    CHECK(states[1].get("chunk").asString() == towerState("STATES", 141));
    CHECK(states[1].get("name").asString() == "ThroneRoom_ThroneFixed_025");
    CHECK(states[1].get("model").asString() == towerState("STATES", 141));
    CHECK(states[6].get("chunk").asString().empty());
    CHECK(states[6].get("model").asString().empty());
}

TEST_CASE("map --entities --json lists no states for a prop whose list links nothing", "[cli][game]")
{
    constexpr u32 kSilent = 33'555'361; // a prop of the Spawning Pit, its eight entries link nothing
    const std::filesystem::path root = gameRootOrSkip();
    const Ran run = dispatched({"map", file::toUtf8(root / "Maps" / "Tower" / "Tower_Spawnpit.omp"), "--entities",
                                "--root", file::toUtf8(root), "--json"});
    REQUIRE(run.code == 0);
    Result<json::Value> document = json::parse(run.out);
    REQUIRE(document);
    const json::Value* silent = entityIn(*document, kSilent);
    REQUIRE(silent != nullptr);
    CHECK(silent->get("class").asArray()[1].asInt() == 48);
    CHECK_FALSE(silent->has("states"));
    CHECK_FALSE(silent->get("drawnModel").asString().empty()); // field 31
}

TEST_CASE("map --stage gives the cage of the jewel the model of its state", "[cli][game]")
{
    constexpr u32 kCage = 33'554'488; // CAGE_JEWEL, a destructible prop
    const std::filesystem::path root = gameRootOrSkip();
    const std::string tower = file::toUtf8(root / "Maps" / "Tower" / "Tower.omp");
    const Ran plain = dispatched({"map", tower, "--entities", "--root", file::toUtf8(root), "--json"});
    const Ran jewel =
        dispatched({"map", tower, "--entities", "--root", file::toUtf8(root), "--stage", "_S04_Jewel", "--json"});
    REQUIRE(plain.code == 0);
    REQUIRE(jewel.code == 0);
    Result<json::Value> before = json::parse(plain.out);
    Result<json::Value> after = json::parse(jewel.out);
    REQUIRE(before);
    REQUIRE(after);
    const json::Value* opened = entityIn(*before, kCage);
    const json::Value* set = entityIn(*after, kCage);
    REQUIRE(opened != nullptr);
    REQUIRE(set != nullptr);
    // field 31 is the stand-in: nothing until the stage sets state 1
    CHECK(opened->get("modelChunk").asString() == kStandIn);
    CHECK(opened->get("drawnModel").asString().empty());
    CHECK(opened->get("states").asArray().size() == map::kTemplateStateCount);
    CHECK(set->get("drawnModel").asString() == towerState("STATES", 316));
    CHECK(set->get("stage").get("state").asInt() == 1);
}

TEST_CASE("map --csv names the model a piece is drawn with in its last column", "[cli][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path out = scratchFolder("th_map_csv_drawn") / "Tower.csv";
    const Ran run = dispatched({"map", file::toUtf8(root / "Maps" / "Tower" / "Tower.omp"), "--csv", file::toUtf8(out),
                                "--root", file::toUtf8(root)});
    REQUIRE(run.code == 0);
    const Result<Bytes> bytes = file::readAll(out);
    REQUIRE(bytes);
    const std::string csv(asText(*bytes));
    // the columns before it as they were, so a reader by position keeps them
    CHECK(csv.rfind("id,template,templateName,family,group,x,y,z,yaw,scale,script,modelChunk,targetId,drawnModel\n",
                    0) == 0);
    const std::string throne = rowOf(csv, kThroneEntity);
    CHECK(throne.find("," + kStandIn + ",") != std::string::npos); // field 50 in modelChunk
    CHECK(throne.ends_with("," + towerState("BROKEN", 140)));
    const std::string statue = rowOf(csv, kStatueEntity);
    REQUIRE_FALSE(statue.empty());
    CHECK(statue.ends_with(",")); // no model in state 0
    std::filesystem::remove_all(out.parent_path());
}

namespace {

/// How the link of a state names its model.
enum class LinkForm : u8
{
    Chunk,     // a chunk with its name
    NameAlone, // a name without a chunk
    Nothing    // one zero byte
};

LinkForm formOf(const map::TemplateState& link)
{
    if (!link.chunk.empty()) {
        return LinkForm::Chunk;
    }
    return link.name.empty() ? LinkForm::Nothing : LinkForm::NameAlone;
}

/// The list of states of one template record and what stands beside it.
struct RecordList
{
    std::vector<map::TemplateState> states;
    std::string base; // the chunk of field 50
    int start = -1;   // entry 60: -1 absent, 0 an i32 0, 1 anything else
};

RecordList listOf(ByteSpan data, const container::List& fields)
{
    RecordList out;
    out.states = map::readTemplateStates(data, fields);
    const container::Entry* model = fields.find(50);
    const std::optional<container::List> link = model ? container::parseList(data, *model) : std::nullopt;
    const container::Entry* chunk = link ? link->find(20) : nullptr;
    out.base = chunk ? container::readLengthString(data, *chunk) : std::string();
    const container::Entry* states = fields.find(70);
    const std::optional<container::List> list = states ? container::parseList(data, *states) : std::nullopt;
    const container::Entry* start = list ? list->find(60) : nullptr;
    if (start != nullptr) {
        out.start = start->size() == 4 && container::readI32(data, *start) == 0 ? 0 : 1;
    }
    return out;
}

/// The lists of states of a set of template records.
struct ListCount
{
    size_t lists = 0;
    std::array<size_t, 3> forms{}; // by LinkForm
    size_t standInBase = 0;        // field 50 the stand-in
    size_t ownBase = 0;            // a model of their own in 50
    size_t startZero = 0;
    size_t startOther = 0;
    size_t startAbsent = 0;
    size_t alone = 0;          // names alone
    size_t repeated = 0;       // of them, the name of another entry with a chunk
    size_t repeatedBefore = 0; // of those, one before it
};

/// Whether another state of the list names the same model with a chunk, and
/// whether one before `n` does: {repeated, before}.
std::pair<bool, bool> nameRepeated(const std::vector<map::TemplateState>& states, size_t n)
{
    bool repeated = false;
    bool before = false;
    for (size_t other = 0; other < states.size(); ++other) {
        if (!states[other].chunk.empty() && states[other].name == states[n].name) {
            repeated = true;
            before = before || other < n;
        }
    }
    return {repeated, before};
}

void addList(ListCount& count, const RecordList& list)
{
    ++count.lists;
    count.standInBase += list.base == kStandIn ? 1 : 0;
    count.ownBase += !list.base.empty() && list.base != kStandIn ? 1 : 0;
    count.startZero += list.start == 0 ? 1 : 0;
    count.startOther += list.start > 0 ? 1 : 0;
    count.startAbsent += list.start < 0 ? 1 : 0;
    for (size_t n = 0; n < list.states.size(); ++n) {
        const LinkForm form = formOf(list.states[n]);
        ++count.forms[static_cast<size_t>(form)];
        if (form != LinkForm::NameAlone) {
            continue;
        }
        ++count.alone;
        const auto [repeated, before] = nameRepeated(list.states, n);
        count.repeated += repeated ? 1 : 0;
        count.repeatedBefore += repeated && before ? 1 : 0;
    }
}

/// The fields of the entries beside the model: 40 and 41 links to animations,
/// 43 a list of one empty field, 44 and 45 lists of records.
struct EntryFields
{
    size_t animations40 = 0; // a chunk of an ANIM record
    size_t animations41 = 0;
    size_t empty43 = 0;                      // {20 -> one zero byte}
    std::map<std::string, size_t> records44; // by class
    std::map<std::string, size_t> records45;
    std::vector<size_t> towerLists44; // the records of a 44 that holds some, on the tower
};

bool animationLink(ByteSpan data, const container::List& entry, u32 field)
{
    const container::Entry* link = entry.find(field);
    const std::optional<container::List> list = link ? container::parseList(data, *link) : std::nullopt;
    const container::Entry* chunk = list ? list->find(20) : nullptr;
    return chunk != nullptr && container::readLengthString(data, *chunk).find("]ANIM\\") != std::string::npos;
}

/// The records of field 44 or 45 of an entry, `{1 -> records}`, counted by class.
size_t countRecords(ByteSpan data, const container::List& entry, u32 field, std::map<std::string, size_t>& out)
{
    const container::Entry* holder = entry.find(field);
    const std::optional<container::List> outer = holder ? container::parseList(data, *holder) : std::nullopt;
    const container::Entry* one = outer ? outer->find(1) : nullptr;
    const std::optional<container::List> records = one ? container::parseList(data, *one) : std::nullopt;
    size_t count = 0;
    for (const container::Entry& item : records ? records->entries : std::vector<container::Entry>{}) {
        if (const std::optional<container::Record> record = container::parseRecord(data, item)) {
            ++out[record->flagText()];
            ++count;
        }
    }
    return count;
}

void countEntryFields(EntryFields& fields, ByteSpan data, const container::List& record, bool tower)
{
    const container::Entry* states = record.find(70);
    const std::optional<container::List> list = states ? container::parseList(data, *states) : std::nullopt;
    for (u32 id = 40; list && id < 40 + map::kTemplateStateCount; ++id) {
        const container::Entry* state = list->find(id);
        const std::optional<container::List> entry = state ? container::parseList(data, *state) : std::nullopt;
        if (!entry) {
            continue;
        }
        fields.animations40 += animationLink(data, *entry, 40) ? 1 : 0;
        fields.animations41 += animationLink(data, *entry, 41) ? 1 : 0;
        const container::Entry* f43 = entry->find(43);
        const std::optional<container::List> holder = f43 ? container::parseList(data, *f43) : std::nullopt;
        fields.empty43 +=
            holder && holder->size() == 1 && holder->entries[0].id == 20 && holder->entries[0].size() == 1 ? 1 : 0;
        const size_t in44 = countRecords(data, *entry, 44, fields.records44);
        if (tower && in44 > 0) {
            fields.towerLists44.push_back(in44);
        }
        countRecords(data, *entry, 45, fields.records45);
    }
}

struct StateCensus
{
    size_t templates = 0;          // template records of the namespace items
    std::set<u32> ids;             // the global ids of those with a list of states
    std::map<u8, ListCount> kinds; // by the kind of the template
    std::map<std::string, size_t> classes;
    std::set<std::string> packs;
    std::map<std::string, size_t> towerPacks; // the structure lists of the packs of the tower
    ListCount tower;
    EntryFields fields;
};

void countRecord(StateCensus& census, ByteSpan data, const container::AssetRecord& record, const std::string& pack)
{
    const container::List& fields = record.record.list;
    const container::Entry* id = fields.find(22);
    if (record.record.flag[2] != 70 || id == nullptr || id->size() < 4) {
        return;
    }
    ++census.templates;
    const RecordList list = listOf(data, fields);
    if (list.states.empty()) {
        return;
    }
    census.ids.insert(container::readU32(data, *id));
    const u8 kind = record.record.flag[1];
    addList(census.kinds[kind], list);
    ++census.classes[record.record.flagText()];
    census.packs.insert(pack);
    const bool tower = kind == 80 && pack.rfind("Structures Tower", 0) == 0;
    if (tower) {
        ++census.towerPacks[pack];
        addList(census.tower, list);
    }
    countEntryFields(census.fields, data, fields, tower);
}

/// Every template record of the namespace items of one pack, as the index
/// finds them.
void countPack(StateCensus& census, const std::filesystem::path& file)
{
    Result<container::Pack> pack = container::Pack::open(file);
    if (!pack) {
        return;
    }
    std::set<u32> namespaces;
    for (const container::Entry& item : pack->topList().entries) {
        namespaces.insert(item.id);
    }
    for (const u32 plain : {container::packItem::kTag, container::packItem::kPackId, container::packItem::kTitle,
                            container::packItem::kRecords, container::packItem::kEditorXml}) {
        namespaces.erase(plain);
    }
    const std::string name = file::toUtf8(file.filename());
    for (const u32 item : namespaces) {
        for (const container::AssetRecord& record : pack->recordsOf(item)) {
            countRecord(census, pack->bytes(), record, name);
        }
    }
}

/// The structure pieces of the maps whose template lists states.
struct PlacedCount
{
    size_t maps = 0;
    size_t pieces = 0;
    size_t towerPieces = 0;
    size_t towerStandIn = 0;                                 // field 50 of the template the stand-in
    size_t towerStandInListed = 0;                           // of them, with a list of states
    std::array<size_t, map::kTemplateStateCount> towerOwn{}; // a chunk of their own per state
};

void countMap(PlacedCount& count, const map::Map& m, const map::TemplateIndex& index, bool tower)
{
    size_t pieces = 0;
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* tpl = index.find(entity.templateId);
            if (entity.family() != map::EntityFamily::Structure || tpl == nullptr) {
                continue;
            }
            pieces += tpl->hasStates() ? 1 : 0;
            if (!tower || tpl->modelChunk != kStandIn) {
                continue;
            }
            ++count.towerStandIn;
            count.towerStandInListed += tpl->hasStates() ? 1 : 0;
            for (size_t n = 0; n < tpl->states.size(); ++n) {
                const bool own = formOf(tpl->states[n]) == LinkForm::Chunk && tpl->states[n].chunk != kStandIn;
                count.towerOwn[n] += own ? 1 : 0;
            }
        }
    }
    count.maps += pieces > 0 ? 1 : 0;
    count.pieces += pieces;
    count.towerPieces += tower ? pieces : 0;
}

/// The lists of the whole installation: where they are, the forms of their
/// links, entry 60 and field 50 beside them.
void checkInstallationLists(StateCensus& census)
{
    CHECK(census.templates == 5'973);
    CHECK(census.ids.size() == 896);
    CHECK(census.packs.size() == 70);
    CHECK(census.classes == std::map<std::string, size_t>{{"(13,48,70,0)", 63},
                                                          {"(19,48,70,0)", 13},
                                                          {"(19,80,70,0)", 214},
                                                          {"(24,48,70,0)", 689},
                                                          {"(24,80,70,0)", 28},
                                                          {"(40,48,70,0)", 30}});
    REQUIRE(census.kinds.size() == 2); // structures and destructible props
    const ListCount& structures = census.kinds[80];
    const ListCount& props = census.kinds[48];
    CHECK(structures.lists == 242);
    CHECK(props.lists == 795);
    // 8 296 links: a chunk, a name alone, one zero byte
    CHECK(structures.forms[0] + props.forms[0] == 929);
    CHECK(structures.forms[1] + props.forms[1] == 490);
    CHECK(structures.forms[2] + props.forms[2] == 6'877);
    CHECK(structures.startZero + props.startZero == 180);
    CHECK(structures.startOther + props.startOther == 1);
    CHECK(structures.standInBase == 128);
    CHECK(structures.ownBase == 112);
    CHECK(structures.alone == 109);
    CHECK(structures.repeated == 81);
    CHECK(props.alone == 381);
    CHECK(props.repeated == 0);
}

/// The lists of the three packs of the tower and the pieces of the maps.
void checkTowerLists(const StateCensus& census, const PlacedCount& placed)
{
    CHECK(census.towerPacks == std::map<std::string, size_t>{{"Structures Tower - Rooms.prp", 79},
                                                             {"Structures Tower - Scaffolding.prp", 7},
                                                             {"Structures Tower.prp", 55}});
    const ListCount& tower = census.tower;
    CHECK(tower.lists == 141);
    CHECK(tower.forms == std::array<size_t, 3>{245, 91, 792});
    CHECK(tower.standInBase == 128);
    CHECK(tower.ownBase == 11);
    CHECK(tower.startZero == 58);
    CHECK(tower.startAbsent == 83);
    // a name alone is the name of another state of its template with a chunk
    // on 81 of 91, of one before it on 65 of those
    CHECK(tower.alone == 91);
    CHECK(tower.repeated == 81);
    CHECK(tower.repeatedBefore == 65);

    CHECK(placed.maps == 34);
    CHECK(placed.pieces == 502);
    CHECK(placed.towerPieces == 152);
    CHECK(placed.towerStandIn == 192);
    CHECK(placed.towerStandInListed == 134);
    CHECK(placed.towerOwn == std::array<size_t, map::kTemplateStateCount>{111, 40, 13, 13, 11, 23, 0, 0});
}

} // namespace

TEST_CASE("census of the lists of states of the installation", "[templates][game][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    StateCensus census;
    PlacedCount placed;
    std::map<std::string, size_t> silentPlaced;
    const map::TemplateIndex& index = installationIndex();
    for (const ContentFile& cf : ContentRoot(root).scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            countPack(census, cf.path);
        } else if (cf.kind == ContentKind::Map) {
            Result<map::Map> m = map::loadMap(cf.path);
            REQUIRE(m);
            countMap(placed, *m, index, cf.relative.filename() == "Tower.omp");
            for (const map::EntityGroup& group : m->groups) {
                for (const map::Entity& entity : group.entities) {
                    const map::ObjectTemplate* tpl = index.find(entity.templateId);
                    if (tpl != nullptr && tpl->hasStates() && !map::listsStates(*tpl)) {
                        ++silentPlaced[file::toUtf8(cf.relative)];
                    }
                }
            }
        }
    }
    checkInstallationLists(census);
    checkTowerLists(census, placed);
    // the prop lists that link nothing in any entry, so list no states
    size_t silent = 0;
    for (const auto& [id, tpl] : index.templates()) {
        silent += tpl.hasStates() && !map::listsStates(tpl) ? 1 : 0;
    }
    CHECK(silent == 255);
    size_t silentProps = 0;
    for (const auto& [where, count] : silentPlaced) {
        silentProps += count;
    }
    CHECK(silentPlaced.size() == 32);
    CHECK(silentProps == 4'037);

    // beside the model: animations in 40 and 41, 43 empty everywhere, effect
    // links (86,7,70,0) and sound links (88,7,70,0) in 44 and 45
    const EntryFields& fields = census.fields;
    CHECK(fields.animations40 == 303);
    CHECK(fields.animations41 == 217);
    CHECK(fields.empty43 == 8'296);
    CHECK(fields.records44 == std::map<std::string, size_t>{{"(86,7,70,0)", 184}, {"(88,7,70,0)", 39}});
    CHECK(fields.records45 ==
          std::map<std::string, size_t>{{"(86,7,70,0)", 24}, {"(88,7,70,0)", 167}, {"(94,7,70,0)", 1}});
    // on the tower eight entries hold effect links in 44: the torches and a chandelier
    CHECK(fields.towerLists44 == std::vector<size_t>{17, 15, 40, 17, 17, 17, 15, 15});
}
