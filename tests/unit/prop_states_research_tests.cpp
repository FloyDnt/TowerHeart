// Research of structures-3 ([.sweep]): the lists of states of the destructible
// props against their model of field 31, the props placed on the maps and the
// sites that set them, the pieces set past state 0 to an entry that links no
// model, the entities that stand twice in one place and the sites of the Tower
// that read a meta int. The Tower alone in [game].

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/script/call_sites.hpp>
#include <th/script/lua50.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

using Counts = std::map<std::string, size_t>;

/// The names one after the other, for a check that prints what it compares.
std::string joined(const std::set<std::string>& names)
{
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : "; ") + name;
    }
    return out;
}

/// A link {20 chunk, 21 name} of a field of a record, empty parts where absent.
map::TemplateState linkOf(ByteSpan data, const container::List& fields, u32 field)
{
    map::TemplateState out;
    const container::Entry* entry = fields.find(field);
    const std::optional<container::List> link = entry ? container::parseList(data, *entry) : std::nullopt;
    const container::Entry* chunk = link ? link->find(20) : nullptr;
    const container::Entry* name = link ? link->find(21) : nullptr;
    out.chunk = chunk ? container::readLengthString(data, *chunk) : std::string();
    out.name = name ? container::readLengthString(data, *name) : std::string();
    return out;
}

/// What the entries of a list of states carry beside their model: an
/// animation in 40 and 41, records of effects (44) and sounds (45).
struct EntryExtras
{
    std::array<bool, 8> rest{}; // 40, the animation the state rests in
    std::array<bool, 8> into{}; // 41, the one that leads into it
    std::array<size_t, 8> effects{};
    std::array<size_t, 8> sounds{};
};

size_t recordsIn(ByteSpan data, const container::List& entry, u32 field)
{
    const container::Entry* holder = entry.find(field);
    const std::optional<container::List> outer = holder ? container::parseList(data, *holder) : std::nullopt;
    const container::Entry* one = outer ? outer->find(1) : nullptr;
    const std::optional<container::List> records = one ? container::parseList(data, *one) : std::nullopt;
    return records ? records->size() : 0;
}

EntryExtras extrasOf(ByteSpan data, const container::List& fields)
{
    EntryExtras out;
    const container::Entry* states = fields.find(70);
    const std::optional<container::List> list = states ? container::parseList(data, *states) : std::nullopt;
    for (u32 n = 0; list && n < 8; ++n) {
        const container::Entry* state = list->find(40 + n);
        const std::optional<container::List> entry = state ? container::parseList(data, *state) : std::nullopt;
        if (!entry) {
            continue;
        }
        out.rest[n] = !linkOf(data, *entry, 40).chunk.empty();
        out.into[n] = !linkOf(data, *entry, 41).chunk.empty();
        out.effects[n] = recordsIn(data, *entry, 44);
        out.sounds[n] = recordsIn(data, *entry, 45);
    }
    return out;
}

/// The list of states of one template record and the model beside it.
struct TemplateList
{
    u32 id = 0;
    u8 kind = 0;
    std::string name;
    map::TemplateState model; // field 31 of a prop (30 where it lacks one), 50 of a structure
    std::vector<map::TemplateState> states;
    EntryExtras extras;
};

/// Every template record with a list of states and, by global id, the first
/// one by the sorted path of its pack, the one the index takes.
struct ListIndex
{
    std::vector<TemplateList> records;
    std::map<u32, size_t> byId;

    [[nodiscard]] const TemplateList* find(u32 id) const
    {
        const auto found = byId.find(id);
        return found == byId.end() ? nullptr : &records[found->second];
    }
};

void addRecord(ListIndex& index, ByteSpan data, const container::AssetRecord& record)
{
    const container::List& fields = record.record.list;
    const container::Entry* id = fields.find(22);
    if (record.record.flag[2] != 70 || id == nullptr || id->size() < 4) {
        return;
    }
    TemplateList list;
    list.states = map::readTemplateStates(data, fields);
    if (list.states.empty()) {
        return;
    }
    list.id = container::readU32(data, *id);
    list.kind = record.record.flag[1];
    const container::Entry* name = fields.find(21);
    list.name = name ? container::readLengthString(data, *name) : std::string();
    list.model = linkOf(data, fields, list.kind == 80 ? 50 : 31);
    if (list.kind != 80 && list.model.chunk.empty()) {
        list.model = linkOf(data, fields, 30);
    }
    list.extras = extrasOf(data, fields);
    index.byId.emplace(list.id, index.records.size());
    index.records.push_back(std::move(list));
}

void addPack(ListIndex& index, const std::filesystem::path& file)
{
    Result<container::Pack> pack = container::Pack::open(file);
    REQUIRE(pack);
    std::set<u32> namespaces;
    for (const container::Entry& item : pack->topList().entries) {
        namespaces.insert(item.id);
    }
    for (const u32 plain : {container::packItem::kTag, container::packItem::kPackId, container::packItem::kTitle,
                            container::packItem::kRecords, container::packItem::kEditorXml}) {
        namespaces.erase(plain);
    }
    for (const u32 item : namespaces) {
        for (const container::AssetRecord& record : pack->recordsOf(item)) {
            addRecord(index, pack->bytes(), record);
        }
    }
}

/// The installation read once: the lists of states and the maps by file name.
struct Installed
{
    ListIndex lists;
    std::vector<std::pair<std::string, map::Map>> maps;

    [[nodiscard]] const map::Map& mapNamed(const std::string& name) const
    {
        const auto found =
            std::find_if(maps.begin(), maps.end(), [&name](const auto& entry) { return entry.first == name; });
        REQUIRE(found != maps.end());
        return found->second;
    }
};

const Installed& installed()
{
    static const Installed out = [] {
        Installed made;
        std::vector<ContentFile> packs;
        for (const ContentFile& cf : ContentRoot(gameRoot()).scan()) {
            if (cf.kind == ContentKind::ResourcePack) {
                packs.push_back(cf);
            } else if (cf.kind == ContentKind::Map) {
                Result<map::Map> m = map::loadMap(cf.path);
                REQUIRE(m);
                made.maps.emplace_back(file::toUtf8(cf.relative.filename()), std::move(*m));
            }
        }
        std::sort(packs.begin(), packs.end(),
                  [](const ContentFile& a, const ContentFile& b) { return a.path < b.path; });
        for (const ContentFile& cf : packs) {
            addPack(made.lists, cf.path);
        }
        return made;
    }();
    return out;
}

const map::TemplateIndex& templateIndex()
{
    const TemplateFixture& fixture = TemplateFixture::instance();
    INFO(fixture.failure());
    REQUIRE(fixture.index() != nullptr);
    return *fixture.index();
}

std::string formOf(const map::TemplateState& link)
{
    if (!link.chunk.empty()) {
        return "chunk";
    }
    return link.name.empty() ? "nothing" : "name";
}

/// One entry of a prop list against the model of field 31.
void countEntry(const TemplateList& list, size_t n, Counts& counts)
{
    const map::TemplateState& link = list.states[n];
    const std::string form = formOf(link);
    const std::string entry = "entry " + std::to_string(n) + " ";
    ++counts[entry + form];
    if (form == "chunk") {
        counts[entry + "chunk of 31"] += link.chunk == list.model.chunk ? 1 : 0;
        counts[entry + "stand-in"] += link.chunk == map::kStateStandIn ? 1 : 0;
    } else if (form == "name") {
        counts["name alone"] += 1;
        counts["name alone of 31"] += link.name == list.model.name ? 1 : 0;
        counts["name alone Barrel"] += link.name == "Barrel" ? 1 : 0;
    }
    counts["rest animation"] += list.extras.rest[n] ? 1 : 0;
    counts["animation into"] += list.extras.into[n] ? 1 : 0;
    counts["effect entries"] += list.extras.effects[n] > 0 ? 1 : 0;
    counts["sound entries"] += list.extras.sounds[n] > 0 ? 1 : 0;
}

} // namespace

TEST_CASE("research: the lists of states of the destructible props against field 31", "[research][.sweep]")
{
    gameRootOrSkip();
    Counts counts;
    for (const TemplateList& list : installed().lists.records) {
        if (list.kind != 48) {
            continue;
        }
        ++counts["lists"];
        counts["field 31"] += list.model.chunk.empty() ? 0 : 1;
        bool past = false;
        for (size_t n = 0; n < list.states.size(); ++n) {
            countEntry(list, n, counts);
            past = past || (n > 0 && !list.states[n].chunk.empty());
        }
        counts["a chunk past 0"] += past ? 1 : 0;
        // the lists of a barrel on templates of other models: pumpkins, crates, signs
        const bool barrel =
            list.states[0].name == "Barrel" || list.states[0].chunk == "[CONTAINERS_DESTRUCTABLE]OBJ\\9";
        counts["entry 0 a barrel, 31 another"] += barrel && list.model.name != "Barrel" ? 1 : 0;
    }
    CHECK(counts["lists"] == 795);
    CHECK(counts["field 31"] == 793);
    // state 0: a model on 120 (field 31 on 47), the name alone on 365, nothing on 310
    CHECK(counts["entry 0 chunk"] == 120);
    CHECK(counts["entry 0 chunk of 31"] == 47);
    CHECK(counts["entry 0 name"] == 365);
    CHECK(counts["entry 0 nothing"] == 310);
    // state 1, the broken look: a model on 422, field 31 on 19 of them
    CHECK(counts["entry 1 chunk"] == 422);
    CHECK(counts["entry 1 chunk of 31"] == 19);
    CHECK(counts["a chunk past 0"] == 422);
    CHECK(counts["entry 2 chunk"] + counts["entry 3 chunk"] + counts["entry 4 chunk"] + counts["entry 5 chunk"] +
              counts["entry 6 chunk"] + counts["entry 7 chunk"] ==
          14);
    CHECK(counts["name alone"] == 381);
    CHECK(counts["name alone of 31"] == 126);
    CHECK(counts["name alone Barrel"] == 353);
    // 274 lists name a barrel in state 0 on a template of another model
    CHECK(counts["entry 0 a barrel, 31 another"] == 274);
    CHECK(counts["rest animation"] == 156);
    CHECK(counts["animation into"] == 111);
    CHECK(counts["effect entries"] == 22);
    CHECK(counts["sound entries"] == 55);
}

namespace {

/// What a prop placed on a map draws in state 0 by the rule of the structure
/// pieces (the chunk of entry 40, else field 31) against its field 31.
void countPlacedProp(const map::Entity& entity, const map::ObjectTemplate& tpl, Counts& counts)
{
    ++counts["props"];
    const TemplateList* list = installed().lists.find(tpl.id);
    if (list == nullptr) {
        return;
    }
    ++counts["listed"];
    map::ObjectTemplate read = tpl;
    read.states = list->states;
    const std::string zero = map::stateModel(read, 0);
    if (zero == tpl.modelChunk) {
        return;
    }
    ++counts[zero.empty() ? "none" : "another"];
    const std::string& entry = list->states[0].name;
    if (entry == "Barrel") {
        ++counts["another: a barrel"];
    } else if (list->model.chunk == "[INV_WALK]OBJ\\0") {
        ++counts["another: 31 an invisible walk box"];
    } else if (list->model.name.find("Banner") != std::string::npos) {
        ++counts["another: a banner"];
    }
    (void)entity;
}

/// The states past 0 a map offers by the rule of structureStateCounts, with
/// or without the props: "1" for state 1 alone, "123" for three.
std::string offeredStates(const map::Map& m, bool props)
{
    const map::TemplateIndex& index = templateIndex();
    std::array<bool, 8> linked{};
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* found = index.find(entity.templateId);
            const bool prop = entity.family() == map::EntityFamily::DestructibleProp;
            if (found == nullptr || !entity.hasTransform || (prop && !props)) {
                continue;
            }
            map::ObjectTemplate tpl = *found;
            const TemplateList* list = prop ? installed().lists.find(tpl.id) : nullptr;
            tpl.states = list != nullptr ? list->states : tpl.states;
            for (size_t n = 1; tpl.hasStates() && n < 8; ++n) {
                linked[n] = linked[n] || (!tpl.states[n].chunk.empty() &&
                                          map::stateModel(tpl, static_cast<int>(n)) != map::stateModel(tpl, 0));
            }
        }
    }
    std::string out;
    for (size_t n = 1; n < 8; ++n) {
        out += linked[n] ? std::to_string(n) : std::string();
    }
    return out;
}

} // namespace

TEST_CASE("research: the props of the maps and the states they would add", "[research][.sweep]")
{
    gameRootOrSkip();
    const map::TemplateIndex& index = templateIndex();
    Counts counts;
    Counts lists;
    for (const auto& [name, m] : installed().maps) {
        for (const map::EntityGroup& group : m.groups) {
            for (const map::Entity& entity : group.entities) {
                const map::ObjectTemplate* tpl = index.find(entity.templateId);
                if (entity.family() == map::EntityFamily::DestructibleProp && entity.hasTransform && tpl != nullptr) {
                    countPlacedProp(entity, *tpl, counts);
                }
            }
        }
        const std::string pieces = offeredStates(m, false);
        const std::string props = offeredStates(m, true);
        lists[pieces.empty() && !props.empty() ? "a list gained" : pieces != props ? "states gained" : "the same"] += 1;
    }
    CHECK(counts["props"] == 9'013);
    CHECK(counts["listed"] == 8'855);
    // by the rule of the pieces 258 props would draw another model than field
    // 31 when a map opens: 143 the barrel their list was copied from
    // (pumpkins, road signs), 44 bought furniture of the Tower whose field 31
    // is an invisible walk box, 42 banners without their cloth; the cage of
    // the jewel none
    CHECK(counts["another"] == 258);
    CHECK(counts["another: a barrel"] == 143);
    CHECK(counts["another: 31 an invisible walk box"] == 44);
    CHECK(counts["another: a banner"] == 42);
    CHECK(counts["none"] == 1);
    // the list of the Map panel with the props: 23 maps would gain one (state
    // 1, the broken look, on most), 3 more states, 11 stay as they are
    CHECK(lists["a list gained"] == 23);
    CHECK(lists["states gained"] == 3);
    CHECK(lists["the same"] == 11);
}

namespace {

using Carriers = std::map<std::string, std::vector<const map::Entity*>>;

Carriers carriersOf(const map::Map& m)
{
    Carriers out;
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            if (!entity.scriptName.empty()) {
                out[entity.scriptName].push_back(&entity);
            }
        }
    }
    return out;
}

/// The SetState sites of a chunk whose piece and number are constants.
std::vector<std::pair<std::string, int>> constantSites(const Bytes& bytecode)
{
    std::vector<std::pair<std::string, int>> out;
    const Result<script::LuaChunk> chunk = script::parseChunk(bytecode);
    for (const script::CallSite& site : chunk ? script::callSites(*chunk) : std::vector<script::CallSite>{}) {
        if (site.function == map::kSetState && site.arguments.size() >= 2 &&
            site.arguments[0].kind == script::ArgKind::String && site.arguments[1].kind == script::ArgKind::Number) {
            out.emplace_back(site.arguments[0].text, static_cast<int>(site.arguments[1].number));
        }
    }
    return out;
}

/// The constant sites of one chunk that set a destructible prop, by where the
/// chunk stands ("script", "event") and by the number.
void countPropSites(const map::Map& m, const Bytes& code, const std::string& where, Counts& counts)
{
    const Carriers carriers = carriersOf(m);
    for (const auto& [piece, number] : constantSites(code)) {
        const auto found = carriers.find(piece);
        for (const map::Entity* entity : found == carriers.end() ? std::vector<const map::Entity*>{} : found->second) {
            if (entity->family() != map::EntityFamily::DestructibleProp) {
                continue;
            }
            ++counts[where];
            counts[where + " listed"] += installed().lists.find(entity->templateId) != nullptr ? 1 : 0;
            counts[where + " past 0"] += number > 0 ? 1 : 0;
        }
    }
}

void countEventSites(const map::Map& m, Counts& counts)
{
    for (const map::CutsceneBody& body : m.cutsceneBodies) {
        for (const map::CutsceneTrack& track : body.tracks) {
            for (const map::CutsceneEvent& event : track.events) {
                if (event.recordClass == map::cutsceneEvent::kScript && !event.script.bytecode.empty()) {
                    countPropSites(m, event.script.bytecode, "event", counts);
                }
            }
        }
    }
}

} // namespace

TEST_CASE("research: the sites that set a destructible prop", "[research][.sweep]")
{
    gameRootOrSkip();
    Counts counts;
    std::set<std::string> maps;
    for (const auto& [name, m] : installed().maps) {
        Counts here;
        for (const map::ScriptEntry& script : m.scripts) {
            countPropSites(m, script.bytecode, "script", here);
        }
        countEventSites(m, here);
        if (here["script"] + here["event"] > 0) {
            maps.insert(name);
        }
        for (const auto& [key, value] : here) {
            counts[key] += value;
        }
    }
    CHECK(maps == std::set<std::string>{"ArcaniumMine.omp", "ElfMain.omp", "GreenCave.omp", "HomeyHalls1of2.omp",
                                        "HomeyHalls2of2.omp", "PaladinMain.omp", "Tower.omp", "Tower_Spawnpit.omp",
                                        "TrollTemple.omp"});
    CHECK(counts["script"] == 134);
    CHECK(counts["script listed"] == 134);
    CHECK(counts["script past 0"] == 76);
    CHECK(counts["event"] == 94);
    CHECK(counts["event listed"] == 94);
}

TEST_CASE("research: the cage of the jewel and the Heart of the Tower", "[research][game]")
{
    gameRootOrSkip();
    const map::Map& tower = installed().mapNamed("Tower.omp");
    // the cage stands in a group of its own; its field 31 is the stand-in,
    // state 0 the stand-in too and state 1 the cage
    const TemplateList* cage = installed().lists.find(163'579'206);
    REQUIRE(cage != nullptr);
    CHECK(cage->name == "Jewel Cage");
    CHECK(cage->model.chunk == map::kStateStandIn);
    CHECK(cage->states[0].chunk == map::kStateStandIn);
    CHECK(cage->states[1] == map::TemplateState{"[OVERLORDTOWER_STATES_OPTIMIZED]OBJ\\316", "Cage - Prop"});
    // the Heart: field 31 the dark stone, 0 and 1 the bright one (float,
    // lowering), 2 and 3 the dark one (fast float, dying), each with its
    // animation in 40
    const TemplateList* heart = installed().lists.find(457'179'149);
    REQUIRE(heart != nullptr);
    CHECK(heart->model.chunk == "[HALF_PROP_WORLDSTONE]OBJ\\4");
    CHECK(heart->states[0].chunk == "[HALF_PROP_WORLDSTONE]OBJ\\2");
    CHECK(heart->states[1].chunk == "[HALF_PROP_WORLDSTONE]OBJ\\2");
    CHECK(heart->states[2].chunk == "[HALF_PROP_WORLDSTONE]OBJ\\4");
    CHECK(heart->states[3].chunk == "[HALF_PROP_WORLDSTONE]OBJ\\4");
    CHECK(heart->extras.rest == std::array<bool, 8>{true, true, true, true, false, false, false, false});
    std::map<std::string, std::string> groups;
    for (const map::EntityGroup& group : tower.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.scriptName == "HEART" || entity.scriptName == "CAGE_JEWEL") {
                groups[entity.scriptName] = group.name;
            }
        }
    }
    CHECK(groups ==
          std::map<std::string, std::string>{{"CAGE_JEWEL", "TO_JEWEL_PRESENT"}, {"HEART", "CS_TOWER_HEART_ON"}});
    // the sites that set the Heart on the Tower are events of the body
    // TOWER_HEART_CS and of its copy XXTOWER_HEART_CS, no script of item 25
    std::set<std::string> bodies;
    for (const map::CutsceneBody& body : tower.cutsceneBodies) {
        for (const map::CutsceneTrack& track : body.tracks) {
            for (const map::CutsceneEvent& event : track.events) {
                for (const auto& [piece, number] : constantSites(event.script.bytecode)) {
                    if (piece == "HEART") {
                        bodies.insert(body.name + ": " + std::to_string(number));
                    }
                }
            }
        }
    }
    CHECK(joined(bodies) == "TOWER_HEART_CS: 1; XXTOWER_HEART_CS: 1");
}

namespace {

/// The structure pieces stage scripts set past state 0 to an entry that links
/// no chunk, outside the Tower, and what that entry links instead.
struct PastZero
{
    std::set<std::string> pieces; // map: piece: entity
    std::set<std::string> templates;
    size_t restAnimation = 0; // the entry links an animation in 40
    size_t intoAnimation = 0; // and in 41
    size_t sound = 0;         // sound records in 45
    size_t nameAlone = 0;     // a name alone in 42
    size_t nothingAtAll = 0;  // no model, no animation, no effect, no sound
};

void countPastZero(const std::string& name, const map::Map& m, PastZero& out)
{
    const Carriers carriers = carriersOf(m);
    for (const map::ScriptStates& states : map::stageScripts(m)) {
        for (const auto& [piece, numbers] : states.pieces) {
            const auto found = carriers.find(piece);
            const int n = *numbers.begin();
            for (const map::Entity* entity :
                 found == carriers.end() ? std::vector<const map::Entity*>{} : found->second) {
                const TemplateList* list = installed().lists.find(entity->templateId);
                if (list == nullptr || list->kind != 80 || n <= 0 || n > 7 ||
                    !list->states[static_cast<size_t>(n)].chunk.empty()) {
                    continue;
                }
                if (!out.pieces.insert(name + ": " + piece + ": " + std::to_string(entity->id)).second) {
                    continue;
                }
                const size_t at = static_cast<size_t>(n);
                out.templates.insert(list->name);
                out.restAnimation += list->extras.rest[at] ? 1 : 0;
                out.intoAnimation += list->extras.into[at] ? 1 : 0;
                out.sound += list->extras.sounds[at] > 0 ? 1 : 0;
                out.nameAlone += list->states[at].name.empty() ? 0 : 1;
                out.nothingAtAll += !list->extras.rest[at] && list->extras.effects[at] == 0 &&
                                            list->extras.sounds[at] == 0 && list->states[at].name.empty()
                                        ? 1
                                        : 0;
            }
        }
    }
}

} // namespace

TEST_CASE("research: pieces set past state 0 to an entry that links no model", "[research][.sweep]")
{
    gameRootOrSkip();
    PastZero out;
    for (const auto& [name, m] : installed().maps) {
        if (name != "Tower.omp") {
            countPastZero(name, m, out);
        }
    }
    CHECK(out.pieces.size() == 54);
    CHECK(out.templates == std::set<std::string>{"D_Tree", "DFWall_Gate_State", "DHH_Entrance_Huge [With Animation]",
                                                 "DHH_OutWall_Entrance", "Doorspawner_L1_Stateblock",
                                                 "Doorspawner_L2_Stateblock", "Halfling_SlidingDoor_State",
                                                 "One Way [Generic]", "TWD_Gate_01 [State Block]"});
    // the entry moves the model of field 50 rather than replacing it: an
    // animation to rest in and one that leads into it, sounds; the spawn
    // holes of both Halfling Homes link nothing at all in state 2; a name
    // alone on 8 (the gates of the Homey Halls, the tree of the Elf domain)
    CHECK(out.restAnimation == 37);
    CHECK(out.intoAnimation == 37);
    CHECK(out.sound == 37);
    CHECK(out.nameAlone == 8);
    CHECK(out.nothingAtAll == 17);
}

namespace {

/// The fields of the record of an entity but its id (10) and its script name
/// (12), each with its id, one after the other.
std::string restOf(const Bytes& file, const map::Entity& entity)
{
    const std::optional<container::Record> record = container::parseRecord(file, entity.span);
    std::string out;
    for (const container::Entry& entry : record ? record->list.entries : std::vector<container::Entry>{}) {
        if (entry.id != 10 && entry.id != 12) {
            out += std::to_string(entry.id) + ":";
            out += std::string(asText(ByteSpan(file).subspan(entry.data.offset, entry.size())));
        }
    }
    return out;
}

using Place = std::tuple<u32, float, float, float>;
using Standing = std::vector<std::pair<const map::EntityGroup*, const map::Entity*>>;

std::map<Place, Standing> placesOf(const map::Map& m)
{
    std::map<Place, Standing> out;
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.hasTransform && entity.templateId != map::kNoTemplateId) {
                out[{entity.templateId, entity.position.x, entity.position.y, entity.position.z}].push_back(
                    {&group, &entity});
            }
        }
    }
    return out;
}

/// The entities of one template that stand on one place, more than one.
void countTwins(const map::Map& m, Counts& counts, std::set<std::string>& listed)
{
    const Result<Bytes> bytes = file::readAll(m.path);
    REQUIRE(bytes);
    for (const auto& [place, standing] : placesOf(m)) {
        if (standing.size() < 2) {
            continue;
        }
        const map::Entity& first = *standing.front().second;
        ++counts["places"];
        counts["structures"] += first.family() == map::EntityFamily::Structure ? 1 : 0;
        std::set<std::string> groups;
        size_t named = 0;
        bool equal = true;
        for (const auto& [group, entity] : standing) {
            groups.insert(group->name);
            named += entity->scriptName.empty() ? 0 : 1;
            equal = equal && restOf(*bytes, *entity) == restOf(*bytes, first);
        }
        counts["in several groups"] += groups.size() > 1 ? 1 : 0;
        counts["equal but id and name"] += equal ? 1 : 0;
        counts["named and bare"] += named > 0 && named < standing.size() ? 1 : 0;
        if (installed().lists.find(first.templateId) != nullptr) {
            listed.insert(file::toUtf8(m.path.filename()) + ": " + std::to_string(first.id) + " x" +
                          std::to_string(standing.size()) + (groups.size() > 1 ? " in two groups" : ""));
        }
    }
}

} // namespace

TEST_CASE("research: the entities that stand twice in one place", "[research][.sweep]")
{
    gameRootOrSkip();
    Counts counts;
    std::set<std::string> listed;
    std::set<std::string> maps;
    for (const auto& [name, m] : installed().maps) {
        const size_t before = counts["places"];
        countTwins(m, counts, listed);
        if (counts["places"] != before) {
            maps.insert(name);
        }
    }
    // 289 places on 25 maps hold two or more entities of one template; most
    // are walls turned another way at one corner, 88 records equal but for
    // the id and the script name
    CHECK(counts["places"] == 289);
    CHECK(maps.size() == 25);
    CHECK(counts["structures"] == 285);
    CHECK(counts["equal but id and name"] == 88);
    CHECK(counts["named and bare"] == 8);
    CHECK(counts["in several groups"] == 4);
    // with a list of states: seven on the Tower, all in BASE (the four hull
    // pieces, the pillar statue three times, the health pillar four times, a
    // curtain rail twice), the two one way walls of the Mellow Hills in the
    // groups the map states take turns with, the gate of Hell's Kitchen, a
    // chandelier of the Halfling Homes turned two ways
    CHECK(joined(listed) ==
          joined(std::set<std::string>{
              "HalflingHomes1of2.omp: 33556584 x2", "HalflingMain.omp: 33561270 x2 in two groups",
              "HalflingMain.omp: 33561381 x2 in two groups", "HellsKitchen.omp: 33555406 x3", "Tower.omp: 33554463 x4",
              "Tower.omp: 33554465 x3", "Tower.omp: 33554470 x2", "Tower.omp: 33554474 x2", "Tower.omp: 33554475 x2",
              "Tower.omp: 33554476 x2", "Tower.omp: 33555498 x2"}));
}

namespace {

/// The test that guards the instruction at `pc`: the nearest EQ, LT or LE
/// before it whose jump lands behind it, written "LE 0 2 R0".
std::string guardOf(const script::LuaFunction& f, u32 pc)
{
    for (u32 at = pc; at-- > 1;) {
        const script::Instruction test = script::decodeInstruction(f.code[at - 1]);
        const script::Instruction jump = script::decodeInstruction(f.code[at]);
        const bool compare =
            test.op() == script::OpCode::Le || test.op() == script::OpCode::Lt || test.op() == script::OpCode::Eq;
        if (!compare || jump.op() != script::OpCode::Jmp || static_cast<i64>(at) + 1 + jump.sbx <= pc) {
            continue;
        }
        const auto rk = [&f](u32 x) {
            return x >= script::kMaxStack ? script::sourceNumberText(f.constants[x - script::kMaxStack].number)
                                          : "R" + std::to_string(x);
        };
        return std::string(script::opCodeName(test.opcode)) + " " + std::to_string(test.a) + " " + rk(test.b) + " " +
               rk(test.c);
    }
    return "none";
}

} // namespace

TEST_CASE("research: the sites of the Tower that read a meta int", "[research][game]")
{
    gameRootOrSkip();
    const map::Map& tower = installed().mapNamed("Tower.omp");
    const auto script = std::find_if(tower.scripts.begin(), tower.scripts.end(), [](const map::ScriptEntry& entry) {
        return entry.name == "CS Buyable - OnEnd CS";
    });
    REQUIRE(script != tower.scripts.end());
    const Result<script::LuaChunk> chunk = script::parseChunk(script->bytecode);
    REQUIRE(chunk);
    // SetState(piece, GetMetaInt(name)) inside if GetMetaInt(name) >= n: the
    // number the open ended call of the int, the guard 2 <= int (LE 0 2 R0)
    std::map<std::string, std::set<std::string>> pieces; // int: pieces
    Counts guards;
    std::string last;
    for (const script::CallSite& site : script::callSites(*chunk)) {
        if (site.function == "GetMetaInt" && !site.arguments.empty()) {
            last = site.arguments[0].text;
        }
        if (site.function != map::kSetState || site.arguments.size() < 2 ||
            site.arguments[1].kind != script::ArgKind::Dynamic) {
            continue;
        }
        CHECK(site.openEnded);
        CHECK(site.arguments[1].origin == "CALL");
        pieces[last].insert(site.arguments[0].text);
        ++guards[guardOf(chunk->main, site.pc)];
    }
    CHECK(pieces == std::map<std::string, std::set<std::string>>{
                        {"Buy_Butress", {"BLOCK_002", "BLOCK_003"}},
                        {"Buy_FireBowl", {"BLOCK_014"}},
                        {"Buy_Spikes",
                         {"BLOCK_097", "BLOCK_098", "BLOCK_099", "BLOCK_100", "BLOCK_102", "BLOCK_103", "BLOCK_104",
                          "BLOCK_105", "BLOCK_106", "BLOCK_107", "BLOCK_109", "BLOCK_110"}},
                        {"Buy_Spire", {"BLOCK_010"}},
                        {"Buy_Statue_Throne", {"BLOCK_092"}},
                        {"Buy_Statue_Walkway", {"BLOCK_87"}},
                        {"Buy_Throne", {"BLOCK_025"}},
                        {"Buy_Walkway", {"BLOCK_024", "BLOCK_051", "BLOCK_094", "BLOCK_095"}}});
    CHECK(guards == Counts{{"LE 0 2 R0", 11}, {"LE 0 5 R0", 12}});
}

namespace {

/// The meta names the chunks of a map read and write, by function.
void countMetaCalls(const Bytes& bytecode, Counts& counts, std::set<std::string>& layers)
{
    const Result<script::LuaChunk> chunk = script::parseChunk(bytecode);
    const std::set<std::string> rewritten = chunk ? script::rewrittenGlobals(chunk->main) : std::set<std::string>{};
    counts["chunks that give a global anything but a function"] += rewritten.empty() ? 0 : 1;
    for (const script::CallSite& site : chunk ? script::callSites(*chunk) : std::vector<script::CallSite>{}) {
        counts["calls of such a global"] += site.global() && rewritten.count(site.function) != 0 ? 1 : 0;
        if (site.function != "GetMetaInt" && site.function != "SetMetaInt" && site.function != "GetMetaBool") {
            continue;
        }
        ++counts[site.function];
        const bool named = !site.arguments.empty() && site.arguments[0].kind == script::ArgKind::String;
        const std::string key = named ? site.arguments[0].text : std::string();
        counts[site.function + " a layer"] += key.find('@') != std::string::npos ? 1 : 0;
        counts[site.function + " Buy_"] += key.rfind("Buy_", 0) == 0 ? 1 : 0;
        if (key.find('@') != std::string::npos) {
            layers.insert(key);
        }
    }
}

} // namespace

TEST_CASE("research: the meta ints the scripts of the maps read and write", "[research][.sweep]")
{
    gameRootOrSkip();
    Counts counts;
    std::set<std::string> layers;
    for (const auto& [name, m] : installed().maps) {
        for (const map::ScriptEntry& script : m.scripts) {
            countMetaCalls(script.bytecode, counts, layers);
        }
        for (const map::ScriptEntry& chunk : m.mapChunks) {
            countMetaCalls(chunk.bytecode, counts, layers);
        }
        for (const map::CutsceneBody& body : m.cutsceneBodies) {
            for (const map::CutsceneTrack& track : body.tracks) {
                for (const map::CutsceneEvent& event : track.events) {
                    countMetaCalls(event.script.bytecode, counts, layers);
                }
            }
        }
    }
    // the layers of the maps are meta ints by the name <map id>@<group>, as
    // the rows of item 35 name them and a save slot keeps them
    CHECK(counts["GetMetaInt"] == 804);
    CHECK(counts["GetMetaInt a layer"] == 556);
    CHECK(counts["GetMetaInt Buy_"] == 127);
    CHECK(counts["SetMetaInt"] == 696);
    CHECK(counts["SetMetaInt a layer"] > 0);
    CHECK(counts["GetMetaBool"] == 514);
    CHECK(layers.count("TOWER@TO_MISTRESS1") == 1);
    // no chunk calls a global it gives anything but a function of its own
    // (`Alias = SetMetaInt`): the reading of such a call changes no script
    CHECK(counts["chunks that give a global anything but a function"] == 282);
    CHECK(counts["calls of such a global"] == 0);
}
