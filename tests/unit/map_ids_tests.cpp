// The ids of the records of the maps and the numbers of the entries of the
// wrapped record lists, read over the whole installation: what an editor has
// to know before it adds a record or takes one out. Every count here is a
// fact of the files; the rule the editor takes from them (the next id, the
// chunk that comes next) rests on them.

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/references.hpp>
#include <th/map/script_index.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

using namespace th;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::vector<ContentFile> mapsOf(const std::filesystem::path& root)
{
    std::vector<ContentFile> out;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == ContentKind::Map) {
            out.push_back(f);
        }
    }
    std::sort(out.begin(), out.end(), [](const ContentFile& a, const ContentFile& b) {
        return a.relative.generic_string() < b.relative.generic_string();
    });
    return out;
}

std::vector<ContentFile> packsOf(const std::filesystem::path& root)
{
    std::vector<ContentFile> out;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == ContentKind::ResourcePack) {
            out.push_back(f);
        }
    }
    return out;
}

u32 u32At(ByteSpan file, const container::Entry& entry)
{
    u32 value = 0;
    std::memcpy(&value, file.data() + entry.offset(), 4);
    return value;
}

/// How the entry ids of a wrapped record list run.
enum class Numbering
{
    Empty,
    FromZero,
    FromOne,
    Other
};

Numbering numberingOf(const container::List& list)
{
    if (list.entries.empty()) {
        return Numbering::Empty;
    }
    const u32 first = list.entries.front().id;
    for (size_t i = 0; i < list.entries.size(); ++i) {
        if (list.entries[i].id != first + i) {
            return Numbering::Other;
        }
    }
    return first == 0 ? Numbering::FromZero : first == 1 ? Numbering::FromOne : Numbering::Other;
}

/// The counts of a kind of wrapped list over the installation.
struct NumberingCount
{
    size_t fromZero = 0;
    size_t fromOne = 0;
    size_t empty = 0;
    size_t other = 0;

    void add(Numbering numbering)
    {
        switch (numbering) {
        case Numbering::FromZero: ++fromZero; break;
        case Numbering::FromOne: ++fromOne; break;
        case Numbering::Empty: ++empty; break;
        case Numbering::Other: ++other; break;
        }
    }
};

/// `list { [1] -> list of records }`: the inner list, or nothing.
std::optional<container::List> wrappedList(ByteSpan file, const container::Entry& entry)
{
    std::optional<container::List> outer = container::parseList(file, entry);
    if (!outer || outer->size() != 1 || outer->entries[0].id != 1) {
        return std::nullopt;
    }
    return container::parseList(file, outer->entries[0]);
}

/// The chunk `[namespace]kind\index` split into the pair and the index.
bool splitChunk(const std::string& chunk, std::string& pair, u32& index)
{
    const size_t slash = chunk.rfind('\\');
    if (chunk.empty() || chunk.front() != '[' || slash == std::string::npos || slash + 1 == chunk.size()) {
        return false;
    }
    const std::string digits = chunk.substr(slash + 1);
    if (!std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }) || digits.size() > 9) {
        return false;
    }
    pair = chunk.substr(0, slash);
    index = static_cast<u32>(std::stoul(digits));
    return true;
}

} // namespace

TEST_CASE("the records of every map draw their ids from one sequence that no field of the file counts",
          "[map][ids][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t maps = 0;
    size_t entities = 0;
    size_t records = 0;
    size_t mapsWithOneSequence = 0;
    size_t mapsWithUniqueEntityIds = 0;
    std::map<u32, size_t> mapsByHigh16; // high 16 bits of an id -> maps carrying one
    size_t headMatches = 0;             // maps whose head i32 at byte 12 is a high part of an id
    std::set<u32> environmentPacks;     // the packs the maps are lit by
    size_t counterCandidates = 0;       // four byte fields equal to the highest id or one above
    size_t idsAscendingInFile = 0;      // entity lists in id order
    size_t entityLists = 0;
    for (const ContentFile& f : mapsOf(root)) {
        Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        ++maps;
        std::vector<u32> ids;
        std::unordered_set<u32> entityIds;
        for (const map::EntityGroup& group : m->groups) {
            bool ascending = true;
            for (size_t e = 0; e < group.entities.size(); ++e) {
                const u32 id = group.entities[e].id;
                ids.push_back(id);
                entityIds.insert(id);
                ascending = ascending && (e == 0 || group.entities[e - 1].id < id);
            }
            if (!group.entities.empty()) {
                ++entityLists;
                idsAscendingInFile += ascending ? 1 : 0;
            }
        }
        entities += ids.size();
        mapsWithUniqueEntityIds += entityIds.size() == ids.size() ? 1 : 0;
        for (const map::SpawnGroup& group : m->spawnGroups) {
            ids.push_back(group.id);
        }
        for (const map::MapCamera& camera : m->cameras) {
            ids.push_back(camera.id);
        }
        for (const map::Cutscene& scene : m->cutscenes) {
            ids.push_back(scene.id);
        }
        for (const map::CutsceneBody& body : m->cutsceneBodies) {
            ids.push_back(body.id);
        }
        for (const map::ScriptEntry& script : m->scripts) {
            ids.push_back(script.id);
        }
        records += ids.size();
        const std::unordered_set<u32> distinct(ids.begin(), ids.end());
        mapsWithOneSequence += distinct.size() == ids.size() ? 1 : 0;
        std::set<u32> highs;
        for (const u32 id : ids) {
            highs.insert(id >> 16);
        }
        for (const u32 high : highs) {
            ++mapsByHigh16[high];
        }
        const u32 highest = map::highestId(*m);
        CHECK(highest == *std::max_element(ids.begin(), ids.end()));
        CHECK_FALSE(map::carriesId(*m, map::nextFreeId(*m)));
        CHECK(map::carriesId(*m, highest));

        // the head and the environment pack against the high parts
        Result<Bytes> data = file::readAll(f.path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        i32 head12 = 0;
        std::memcpy(&head12, bytes.data() + 12, 4);
        headMatches +=
            highs.count(static_cast<u32>(head12)) != 0 || highs.count(static_cast<u32>(head12) << 8) != 0 ? 1 : 0;
        environmentPacks.insert(m->activeEnvironmentId >> 22);

        // every four byte field of the header list, of the main list itself
        // and of the group records against the highest id of the map
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        REQUIRE(layout);
        const auto candidate = [&](const container::Entry& e) {
            if (e.size() == 4) {
                const u32 value = u32At(bytes, e);
                counterCandidates += value == highest || value == highest + 1 ? 1 : 0;
            }
        };
        for (const container::Entry& e : layout->header.entries) {
            candidate(e);
        }
        for (const container::Entry& e : layout->main.entries) {
            candidate(e);
        }
        for (const container::Entry* groups : layout->main.findAll(map::mapItem::kObjectGroups)) {
            map::visitObjectGroups(
                bytes, *groups,
                [&](const container::Record& record) {
                    for (const container::Entry& e : record.list.entries) {
                        candidate(e);
                    }
                },
                [](const container::Record&, const container::Entry&) {});
        }
    }
    CHECK(maps == 37);
    CHECK(entities == 89782);
    CHECK(mapsWithUniqueEntityIds == 37);
    // entities, spawn groups, cameras, cutscenes, bodies and scripts: no id
    // names two of them on any map
    CHECK(mapsWithOneSequence == 37);
    CHECK(records == 97336);
    // the high 16 bits: 0x0200 on every map, a few other values on some
    CHECK(mapsByHigh16[0x0200] == 37);
    CHECK(mapsByHigh16[0x1000] == 16);
    CHECK(mapsByHigh16[0x0001] == 14);
    CHECK(mapsByHigh16[0x0000] == 10);
    CHECK(mapsByHigh16.size() == 8);
    // neither the i32 at byte 12 of the head nor the environment pack is the
    // high part (0x0200 is on every map, lit by 25 different packs), and no
    // field holds the next id
    CHECK(headMatches == 0);
    CHECK(environmentPacks.size() == 26);
    CHECK(counterCandidates == 0);
    // the file order of the entities is not the id order
    CHECK(entityLists == 712);
    CHECK(idsAscendingInFile == 242);
    UNSCOPED_INFO("entity lists in id order: " << idsAscendingInFile << " of " << entityLists);
}

TEST_CASE("every wrapped record list of the maps numbers its entries from 0, the event lists from 1",
          "[map][ids][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    NumberingCount groups;
    NumberingCount entities;
    NumberingCount layers; // items 100, 102, 103, 120 and 25
    NumberingCount units;
    NumberingCount tracks;
    NumberingCount events;
    for (const ContentFile& f : mapsOf(root)) {
        Result<Bytes> data = file::readAll(f.path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        INFO(f.relative.generic_string());
        REQUIRE(layout);
        for (const container::Entry& item : layout->main.entries) {
            if (item.id == map::mapItem::kObjectGroups) {
                std::optional<container::List> outer = container::parseList(bytes, item);
                REQUIRE(outer);
                for (const container::Entry* twenty : outer->findAll(20)) {
                    std::optional<container::List> groupList = wrappedList(bytes, *twenty);
                    REQUIRE(groupList);
                    groups.add(numberingOf(*groupList));
                    for (const container::Entry& g : groupList->entries) {
                        std::optional<container::Record> group = container::parseRecord(bytes, g);
                        REQUIRE(group);
                        if (const container::Entry* members = group->list.find(32)) {
                            std::optional<container::List> list = wrappedList(bytes, *members);
                            REQUIRE(list);
                            entities.add(numberingOf(*list));
                        }
                    }
                }
                continue;
            }
            const bool layer = item.id == map::mapItem::kSpawnGroups || item.id == map::mapItem::kCameras ||
                               item.id == map::mapItem::kCutscenes || item.id == map::mapItem::kCutsceneBodies ||
                               item.id == map::mapItem::kScripts;
            if (!layer) {
                continue;
            }
            std::optional<container::List> list = wrappedList(bytes, item);
            REQUIRE(list);
            layers.add(numberingOf(*list));
            for (const container::Entry& r : list->entries) {
                std::optional<container::Record> record = container::parseRecord(bytes, r);
                REQUIRE(record);
                if (item.id == map::mapItem::kSpawnGroups) {
                    if (const container::Entry* unitList = record->list.find(21)) {
                        std::optional<container::List> inner = wrappedList(bytes, *unitList);
                        REQUIRE(inner);
                        units.add(numberingOf(*inner));
                    }
                }
                if (item.id == map::mapItem::kCutsceneBodies) {
                    if (const container::Entry* trackList = record->list.find(20)) {
                        std::optional<container::List> inner = wrappedList(bytes, *trackList);
                        REQUIRE(inner);
                        tracks.add(numberingOf(*inner));
                        for (const container::Entry& t : inner->entries) {
                            std::optional<container::Record> track = container::parseRecord(bytes, t);
                            REQUIRE(track);
                            const container::Entry* eventBlock = track->list.find(34);
                            if (eventBlock == nullptr) {
                                continue;
                            }
                            std::optional<container::List> thirty = container::parseList(bytes, *eventBlock);
                            REQUIRE(thirty);
                            for (const container::Entry* e : thirty->findAll(30)) {
                                std::optional<container::List> eventList = container::parseList(bytes, *e);
                                REQUIRE(eventList);
                                events.add(numberingOf(*eventList));
                            }
                        }
                    }
                }
            }
        }
    }
    CHECK(groups.fromZero == 37);
    CHECK(groups.other == 0);
    CHECK(entities.fromZero == 712);
    CHECK(entities.empty == 1204);
    CHECK(entities.other == 0);
    CHECK(entities.fromOne == 0);
    CHECK(layers.fromZero == 156); // 36 spawn group, 29 camera, 26 cutscene, 29 body, 36 script lists
    CHECK(layers.empty == 27);
    CHECK(layers.other == 0);
    CHECK(units.fromZero == 401);
    CHECK(units.empty == 1);
    CHECK(units.other == 0);
    CHECK(tracks.fromZero == 246);
    CHECK(tracks.empty == 2);
    CHECK(tracks.other == 0);
    CHECK(events.fromOne == 386);
    CHECK(events.fromZero == 0);
    CHECK(events.other == 0);
}

TEST_CASE("the chunk indices of the packs count per namespace and kind, and item 19 counts the global ids",
          "[map][ids][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    NumberingCount mainLists;
    NumberingCount namespaceLists;
    NumberingCount groupLists;
    size_t mainPairs = 0;
    size_t mainPairsWithGaps = 0;
    size_t mainPairsFromZero = 0;
    size_t namespacePairs = 0;
    size_t namespacePairsWithGaps = 0;
    size_t namespacePairsFromZero = 0;
    size_t namespacesWithTwoKinds = 0; // main list namespaces with records of two kinds
    size_t kindsShareIndices = 0;      // of them, with one index in two kinds
    size_t item19Equal = 0;
    size_t item19Larger = 0;
    size_t item19Smaller = 0;
    size_t item19Absent = 0;
    size_t item19NoOwn = 0;
    size_t packs = 0;
    for (const ContentFile& f : packsOf(root)) {
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);
        ++packs;
        const ByteSpan bytes = pack->bytes();
        const container::List& top = pack->topList();
        const u32 packId = pack->header().packId;
        std::map<std::string, std::set<u32>> mainIndices;
        std::map<std::string, std::set<u32>> namespaceIndices;
        std::optional<u32> highestOwn;
        for (const container::Entry& item : top.entries) {
            if (item.id == container::packItem::kRecords) {
                std::optional<container::List> list = wrappedList(bytes, item);
                REQUIRE(list);
                mainLists.add(numberingOf(*list));
                for (const container::AssetRecord& record : pack->assetRecords()) {
                    std::string pair;
                    u32 index = 0;
                    if (splitChunk(record.chunk, pair, index)) {
                        mainIndices[pair].insert(index);
                    }
                }
                continue;
            }
            if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
                item.id == container::packItem::kTitle || item.id == container::packItem::kEditorXml ||
                (packId == 0 && item.id >= 60)) {
                continue;
            }
            std::optional<container::List> fields = container::parseList(bytes, item);
            if (!fields || !fields->has(20) || !fields->has(21) || !fields->has(30) || fields->size() != 3) {
                continue;
            }
            std::optional<container::List> list = wrappedList(bytes, *fields->find(21));
            REQUIRE(list);
            namespaceLists.add(numberingOf(*list));
            std::optional<container::List> group = wrappedList(bytes, *fields->find(30));
            REQUIRE(group);
            groupLists.add(numberingOf(*group));
            for (const container::AssetRecord& record : pack->recordsOf(item.id)) {
                std::string pair;
                u32 index = 0;
                if (splitChunk(record.chunk, pair, index)) {
                    namespaceIndices[pair].insert(index);
                }
                const container::Entry* globalId = record.record.list.find(22);
                if (globalId != nullptr && globalId->size() == 4) {
                    const u32 id = u32At(bytes, *globalId);
                    if ((id >> 22) == packId && (!highestOwn || (id & 0x3FFFFFu) > *highestOwn)) {
                        highestOwn = id & 0x3FFFFFu;
                    }
                }
            }
        }
        const auto count = [](const std::map<std::string, std::set<u32>>& pairs, size_t& total, size_t& gaps,
                              size_t& fromZero) {
            for (const auto& [pair, indices] : pairs) {
                ++total;
                gaps += *indices.rbegin() - *indices.begin() + 1 != indices.size() ? 1 : 0;
                fromZero += *indices.begin() == 0 ? 1 : 0;
            }
        };
        count(mainIndices, mainPairs, mainPairsWithGaps, mainPairsFromZero);
        count(namespaceIndices, namespacePairs, namespacePairsWithGaps, namespacePairsFromZero);
        // the index of a main list chunk counts per kind: a namespace with
        // records of two kinds carries one index in both
        std::map<std::string, std::vector<const std::set<u32>*>> byNamespace;
        for (const auto& [pair, indices] : mainIndices) {
            byNamespace[pair.substr(0, pair.find(']') + 1)].push_back(&indices);
        }
        for (const auto& [ns, sets] : byNamespace) {
            if (sets.size() < 2) {
                continue;
            }
            ++namespacesWithTwoKinds;
            bool shared = false;
            for (size_t a = 0; a < sets.size() && !shared; ++a) {
                for (size_t b = a + 1; b < sets.size() && !shared; ++b) {
                    shared = std::any_of(sets[a]->begin(), sets[a]->end(),
                                         [&](u32 index) { return sets[b]->count(index) != 0; });
                }
            }
            kindsShareIndices += shared ? 1 : 0;
        }
        const container::Entry* counter = top.find(container::packItem::kTag);
        if (counter == nullptr || counter->size() != 4) {
            ++item19Absent;
            CHECK_FALSE(highestOwn.has_value());
        } else if (!highestOwn) {
            ++item19NoOwn;
        } else {
            const u32 value = u32At(bytes, *counter);
            if (value == *highestOwn + 1) {
                ++item19Equal;
            } else if (value > *highestOwn + 1) {
                ++item19Larger;
            } else {
                ++item19Smaller;
            }
        }
    }
    CHECK(packs == 192);
    CHECK(mainLists.fromZero == 177);
    CHECK(mainLists.empty == 15);
    CHECK(mainLists.other == 0);
    CHECK(namespaceLists.fromZero == 560);
    CHECK(namespaceLists.empty == 2128);
    CHECK(namespaceLists.other == 0);
    CHECK(groupLists.fromZero == 419);
    CHECK(groupLists.empty == 2269);
    CHECK(groupLists.other == 0);
    // the index of a chunk: per namespace and kind in the main list, per
    // namespace and group number in the namespaces; gaps where records were
    // deleted, most pairs starting at 0
    CHECK(mainPairs == 2302);
    CHECK(mainPairsWithGaps == 1142);
    CHECK(mainPairsFromZero == 1906);
    CHECK(namespacePairs == 1018);
    CHECK(namespacePairsWithGaps == 495);
    CHECK(namespacePairsFromZero == 924);
    CHECK(namespacesWithTwoKinds == 504);
    CHECK(kindsShareIndices == 489);
    // item 19 is the next index of the ids the pack hands out, counted over
    // every namespace record with a global id, not over the templates alone
    CHECK(item19Equal == 141);
    CHECK(item19Larger == 12);
    CHECK(item19Smaller == 2);
    CHECK(item19NoOwn == 3);
    CHECK(item19Absent == 34);

    // the rule on a pack: the next chunk beside the oak, the next global id
    Result<Bytes> halfling = file::readAll(root / "Resources" / "Env Halfling.prp");
    REQUIRE(halfling);
    Result<lab::EditableFile> file = lab::openEditable(std::move(*halfling), "prp");
    REQUIRE(file);
    Result<std::string> chunk = lab::nextChunkBeside(*file, "[2196]0\\0");
    REQUIRE(chunk);
    CHECK(str::startsWith(*chunk, "[2196]0\\"));
    Result<lab::NewGlobalId> id = lab::nextGlobalId(*file);
    REQUIRE(id);
    CHECK(id->fromCounter);
    CHECK((id->id >> 22) == 17);
    CHECK(static_cast<i32>(id->id & 0x3FFFFFu) == id->counter);
}

TEST_CASE("what refers to the entities of the maps, by id and by name", "[map][ids][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t entities = 0;
    size_t byId = 0;
    size_t byName = 0;
    size_t both = 0;
    size_t none = 0;
    size_t placedNone = 0; // entities with a position nothing refers to
    size_t members = 0;
    size_t membersToEntities = 0;
    size_t membersToOthers = 0; // a spawn group, a camera or another record that is no entity
    size_t danglingMembers = 0;
    std::map<map::ReferenceKind, size_t> byKind;
    std::vector<std::string> towerCandidates;
    std::map<std::string, size_t> towerByGroup; // tower entities nothing refers to, per group
    for (const ContentFile& f : mapsOf(root)) {
        Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        const map::MapScriptIndex index = map::MapScriptIndex::build(*m);
        const bool tower = f.relative.filename() == "Tower.omp";
        std::unordered_set<u32> entityIds;
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                entityIds.insert(entity.id);
            }
        }
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                ++entities;
                for (const u32 member : entity.members) {
                    ++members;
                    if (entityIds.count(member) != 0) {
                        ++membersToEntities;
                    } else if (map::carriesId(*m, member)) {
                        ++membersToOthers;
                    } else {
                        ++danglingMembers;
                    }
                }
                const std::vector<map::EntityReference> references = map::referencesTo(*m, index, entity.id);
                bool id = false;
                bool name = false;
                for (const map::EntityReference& reference : references) {
                    ++byKind[reference.kind];
                    const bool viaId = reference.kind == map::ReferenceKind::Target ||
                                       reference.kind == map::ReferenceKind::Link ||
                                       reference.kind == map::ReferenceKind::Member;
                    id = id || viaId;
                    name = name || !viaId;
                }
                byId += id ? 1 : 0;
                byName += name ? 1 : 0;
                both += id && name ? 1 : 0;
                none += !id && !name ? 1 : 0;
                placedNone += !id && !name && entity.hasTransform ? 1 : 0;
                if (tower && !id && !name && entity.hasTransform && entity.templateId != 0xFFFFFFFFu) {
                    ++towerByGroup[group.name];
                    if (group.isBase()) {
                        towerCandidates.push_back(str::format("{} kind {} ({}, {}, {}) template {}", entity.id,
                                                              static_cast<int>(entity.flag[1]), entity.position.x,
                                                              entity.position.y, entity.position.z, entity.templateId));
                    }
                }
            }
        }
    }
    std::string kinds;
    for (const auto& [kind, count] : byKind) {
        kinds += " " + std::string(map::referenceKindName(kind)) + " " + std::to_string(count) + ";";
    }
    std::string candidates;
    for (size_t i = 0; i < towerCandidates.size() && i < 300; ++i) {
        candidates += " " + towerCandidates[i] + ";";
    }
    std::string groups;
    for (const auto& [group, count] : towerByGroup) {
        groups += " " + group + " " + std::to_string(count) + ";";
    }
    WARN("by id " << byId << ", by name " << byName << ", both " << both << ", none " << none << ", placed none "
                  << placedNone << "; references:" << kinds << " members " << members << " to entities "
                  << membersToEntities << " to others " << membersToOthers << " dangling " << danglingMembers
                  << "; tower placed entities nothing refers to by group:" << groups << " props of BASE ("
                  << towerCandidates.size() << "):" << candidates);
    CHECK(entities == 89782);
    CHECK(members == 3354);
    CHECK(membersToOthers == 17);
    CHECK(danglingMembers == 78);
    CHECK(byId + byName - both + none == entities);
    // what refers to an entity: 2 168 by id, 5 184 by name, 82 912 of the
    // 89 782 by nothing in their map (82 620 of them placed)
    CHECK(byId == 2168);
    CHECK(byName == 5184);
    CHECK(both == 482);
    CHECK(none == 82912);
    CHECK(placedNone == 82620);
    CHECK(byKind[map::ReferenceKind::Target] == 10361);
    CHECK(byKind[map::ReferenceKind::Link] == 8488);
    CHECK(byKind[map::ReferenceKind::Member] == 3259);
    CHECK(byKind[map::ReferenceKind::Script] == 6701);
    CHECK(byKind[map::ReferenceKind::MapChunk] == 1070);
    CHECK(byKind[map::ReferenceKind::EventScript] == 2753);
    CHECK(byKind[map::ReferenceKind::Event] == 1041);
    CHECK(byKind[map::ReferenceKind::Body] == 34);
    // the tower: 243 placed entities of BASE with a template that nothing
    // refers to (walk planes, pillars, editor markers, torches)
    CHECK(towerByGroup["BASE"] == 243);
    CHECK(towerCandidates.size() == 243);
}
