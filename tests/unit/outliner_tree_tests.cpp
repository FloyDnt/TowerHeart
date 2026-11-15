// The rows of the outliner without a window: the groups and entities of a map
// in the order of the file, the layers after them, the search, the families
// and the selection that narrow the tree, the entities a row selects, the set
// of hidden entities, the selection a filter leaves and the changes an edit
// makes to the rows.

#include "outliner_tree.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/map/map.hpp>
#include <th/render/map_filter.hpp>
#include <th/render/map_markers.hpp>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using namespace th::app;

namespace {

map::Entity entityOf(u32 id, map::EntityFamily family, u32 templateId, std::string scriptName = {}, bool placed = true)
{
    map::Entity entity;
    entity.id = id;
    entity.templateId = templateId;
    entity.flag = {1, static_cast<u8>(family), 70, 0};
    entity.scriptName = std::move(scriptName);
    entity.hasTransform = placed;
    return entity;
}

/// BASE with a fire pit, a wall and a light; a group of two torches; an empty
/// group; a spawn group with two units placed at one spawner; one camera.
map::Map syntheticMap()
{
    map::Map m;
    map::EntityGroup base;
    base.name = "BASE";
    base.entities.push_back(entityOf(100, map::EntityFamily::Object, 7, "PIT_01"));
    base.entities.push_back(entityOf(101, map::EntityFamily::Structure, 8));
    map::Entity light = entityOf(102, map::EntityFamily::LightOrZone, 9);
    light.hasLight = true;
    base.entities.push_back(light);
    map::Entity logic = entityOf(103, map::EntityFamily::Logic, 0xFFFFFFFFu, {}, false);
    logic.displayName = "SIDE_EVIL";
    base.entities.push_back(logic);
    map::EntityGroup torches;
    torches.name = "A1_TORCHES";
    torches.entities.push_back(entityOf(200, map::EntityFamily::Object, 7, "TORCH_A"));
    torches.entities.push_back(entityOf(201, map::EntityFamily::Spawner, 0xFFFFFFFFu));
    map::EntityGroup empty;
    empty.name = "EMPTY";
    m.groups = {base, torches, empty};

    map::SpawnGroup spawn;
    spawn.id = 9000;
    spawn.name = "HALFLING_THROWER";
    spawn.units.push_back(map::SpawnUnit{"Halfling Sword", 50, {}});
    spawn.units.push_back(map::SpawnUnit{"Halfling Bow", 0xFFFFFFFFu, {}});
    spawn.points.push_back(map::SpawnPoint{201, 1, 1, {}});
    m.spawnGroups.push_back(spawn);

    map::MapCamera camera;
    camera.id = 9100;
    camera.name = "C_CAM_TROLL2";
    camera.hasTransform = true;
    m.cameras.push_back(camera);
    return m;
}

std::string templateNames(u32 id)
{
    switch (id) {
    case 7: return "Fire Pit";
    case 8: return "Wall Straight";
    case 9: return "FireLight (Q)";
    case 50: return "Halfling Sword Template";
    default: return {};
    }
}

/// The names of the rows the view leaves under the top row named `top`.
std::vector<std::string> shownUnder(const OutlinerTree& tree, const std::vector<OutlinerViewNode>& view,
                                    const std::string& top)
{
    for (const OutlinerViewNode& node : view) {
        if (tree.rows[node.row].name != top) {
            continue;
        }
        std::vector<std::string> names;
        for (const OutlinerViewNode& child : node.children) {
            names.push_back(tree.rows[node.row].children[child.row].name);
        }
        return names;
    }
    return {};
}

std::vector<std::string> topNames(const OutlinerTree& tree, const std::vector<OutlinerViewNode>& view)
{
    std::vector<std::string> names;
    for (const OutlinerViewNode& node : view) {
        names.push_back(tree.rows[node.row].name);
    }
    return names;
}

} // namespace

TEST_CASE("the outliner lists the groups of a map in file order, then its layers", "[outliner]")
{
    const map::Map m = syntheticMap();
    const std::vector<u32> zones;
    const OutlinerTree tree = buildOutlinerTree(m, templateNames, zones);

    REQUIRE(tree.groupCount == 3);
    CHECK(tree.entityCount == 6);
    REQUIRE(tree.rows.size() == 6); // three groups, spawn groups, cameras, lights
    CHECK(tree.rows[0].name == "BASE");
    CHECK(tree.rows[0].base);
    CHECK(tree.rows[0].detail == "4 entities");
    CHECK(tree.rows[1].name == "A1_TORCHES");
    CHECK_FALSE(tree.rows[1].base);
    CHECK(tree.rows[2].detail == "0 entities");

    // the script name, the name of a logic entity, the template name, the id
    const std::vector<OutlinerRow>& base = tree.rows[0].children;
    REQUIRE(base.size() == 4);
    CHECK(base[0].name == "PIT_01");
    CHECK(base[0].detail == "Fire Pit");
    CHECK(base[1].name == "Wall Straight");
    CHECK(base[1].family == map::EntityFamily::Structure);
    CHECK(base[3].name == "SIDE_EVIL");
    CHECK_FALSE(base[3].placed);
    CHECK(tree.rows[1].children[1].name == "entity 201");
    CHECK(tree.rows[1].children[1].detail.empty());

    CHECK(tree.rows[3].kind == OutlinerKind::Section);
    CHECK(tree.rows[3].section == OutlinerSection::SpawnGroups);
    REQUIRE(tree.rows[3].children.size() == 1);
    const OutlinerRow& spawn = tree.rows[3].children[0];
    CHECK(spawn.name == "HALFLING_THROWER");
    CHECK(spawn.detail == "2 units, 1 point");
    CHECK(spawn.members == std::vector<u32>{201});
    REQUIRE(spawn.children.size() == 2);
    CHECK(spawn.children[0].detail == "Halfling Sword Template");
    CHECK(tree.rows[4].section == OutlinerSection::Cameras);
    CHECK(tree.rows[4].children[0].id == 9100);
    // no cutscene, no body and no zone: no section for them
    CHECK(tree.rows[5].section == OutlinerSection::Lights);
    REQUIRE(tree.rows[5].children.size() == 1);
    CHECK(tree.rows[5].children[0].id == 102);

    // a zone the scene draws gets the last section
    const std::vector<u32> zoneIds{101};
    const OutlinerTree withZone = buildOutlinerTree(m, templateNames, zoneIds);
    CHECK(withZone.rows.back().section == OutlinerSection::Zones);

    // the row of an id
    const std::optional<OutlinerPlace> place = tree.placeOf(200);
    REQUIRE(place);
    CHECK(place->group == 1);
    CHECK(place->child == 0);
    CHECK(tree.entityRow(200)->name == "TORCH_A");
    CHECK_FALSE(tree.placeOf(4242));
    CHECK(tree.entityRow(4242) == nullptr);
}

TEST_CASE("a search narrows the outliner to the rows that match, their groups kept", "[outliner]")
{
    const map::Map m = syntheticMap();
    const OutlinerTree tree = buildOutlinerTree(m, templateNames, {});

    // nothing narrows the tree: every row, the empty group too
    OutlinerQuery query;
    std::vector<OutlinerViewNode> view = filterOutliner(tree, query);
    CHECK(view.size() == tree.rows.size());
    CHECK(shownUnder(tree, view, "BASE").size() == 4);

    // "fire" finds the fire pit and the light by their templates, the torch by
    // its template, and nothing of the layers
    query.text = "FIRE";
    view = filterOutliner(tree, query);
    CHECK(topNames(tree, view) == std::vector<std::string>{"BASE", "A1_TORCHES", "Point lights"});
    CHECK(shownUnder(tree, view, "BASE") == std::vector<std::string>{"PIT_01", "FireLight (Q)"});
    CHECK(shownUnder(tree, view, "A1_TORCHES") == std::vector<std::string>{"TORCH_A"});

    // a group found by its own name brings all its entities
    query.text = "torches";
    view = filterOutliner(tree, query);
    CHECK(topNames(tree, view) == std::vector<std::string>{"A1_TORCHES"});
    CHECK(shownUnder(tree, view, "A1_TORCHES").size() == 2);

    // an id, and a unit under its spawn group
    query.text = "101";
    view = filterOutliner(tree, query);
    CHECK(shownUnder(tree, view, "BASE") == std::vector<std::string>{"Wall Straight"});
    query.text = "bow";
    view = filterOutliner(tree, query);
    REQUIRE(topNames(tree, view) == std::vector<std::string>{"Spawn groups"});
    REQUIRE(view[0].children.size() == 1);
    CHECK(view[0].children[0].children.size() == 1);

    // nothing matches: nothing is left, the empty group neither
    query.text = "no such thing";
    CHECK(filterOutliner(tree, query).empty());
}

TEST_CASE("the families and the selection narrow the entity rows of the outliner", "[outliner]")
{
    const map::Map m = syntheticMap();
    const OutlinerTree tree = buildOutlinerTree(m, templateNames, {});

    OutlinerQuery query;
    query.hiddenFamilies = {map::EntityFamily::Object, map::EntityFamily::Logic};
    std::vector<OutlinerViewNode> view = filterOutliner(tree, query);
    CHECK(shownUnder(tree, view, "BASE") == std::vector<std::string>{"Wall Straight", "FireLight (Q)"});
    CHECK(shownUnder(tree, view, "A1_TORCHES") == std::vector<std::string>{"entity 201"});
    // the cameras are no entity of a family, the empty group goes
    CHECK(topNames(tree, view) ==
          std::vector<std::string>{"BASE", "A1_TORCHES", "Spawn groups", "Cutscene cameras", "Point lights"});

    query = {};
    query.selectedOnly = true;
    query.selection = {101, 200};
    view = filterOutliner(tree, query);
    CHECK(topNames(tree, view) == std::vector<std::string>{"BASE", "A1_TORCHES"});
    CHECK(shownUnder(tree, view, "BASE") == std::vector<std::string>{"Wall Straight"});
    CHECK(shownUnder(tree, view, "A1_TORCHES") == std::vector<std::string>{"TORCH_A"});
}

TEST_CASE("a row of the outliner selects the entities it stands for", "[outliner]")
{
    const map::Map m = syntheticMap();
    const OutlinerTree tree = buildOutlinerTree(m, templateNames, {});

    // an entity alone, and nothing for one that stands nowhere
    CHECK(outlinerSelectionOf(tree.rows[0].children[0]) == std::vector<u32>{100});
    CHECK(outlinerSelectionOf(tree.rows[0].children[3]).empty());
    // a group: its placed entities, in the order of the file
    CHECK(outlinerSelectionOf(tree.rows[0]) == std::vector<u32>{100, 101, 102});
    CHECK(outlinerSelectionOf(tree.rows[2]).empty());
    // a spawn group: the entities at its spawn points; a unit and a camera none
    CHECK(outlinerSelectionOf(tree.rows[3].children[0]) == std::vector<u32>{201});
    CHECK(outlinerSelectionOf(tree.rows[3].children[0].children[0]).empty());
    CHECK(outlinerSelectionOf(tree.rows[4].children[0]).empty());
    // the lights section: every light
    CHECK(outlinerSelectionOf(tree.rows[5]) == std::vector<u32>{102});
}

TEST_CASE("a row of the outliner that selects nothing says why", "[outliner]")
{
    map::Map m = syntheticMap();
    map::SpawnGroup pointless;
    pointless.id = 9001;
    pointless.name = "SLAVE_2";
    pointless.units.push_back(map::SpawnUnit{"Halfling Sword", 50, {}});
    m.spawnGroups.push_back(pointless);
    const OutlinerTree tree = buildOutlinerTree(m, templateNames, {});

    REQUIRE(tree.rows[3].children.size() == 2);
    CHECK(outlinerNothingText(tree.rows[3].children[1]) == "spawn group SLAVE_2 has no spawn point on this map");
    CHECK(outlinerNothingText(tree.rows[2]) == "EMPTY holds no entity placed on this map");
    // a row that selects something, an entity that stands nowhere (MapPart
    // says that one), a unit and a camera have nothing to say here
    CHECK(outlinerNothingText(tree.rows[3].children[0]).empty());
    CHECK(outlinerNothingText(tree.rows[0]).empty());
    CHECK(outlinerNothingText(tree.rows[0].children[3]).empty());
    CHECK(outlinerNothingText(tree.rows[3].children[0].children[0]).empty());
    CHECK(outlinerNothingText(tree.rows[4].children[0]).empty());
}

TEST_CASE("the hidden entities of the outliner are a sorted set of ids", "[outliner]")
{
    const map::Map m = syntheticMap();
    const OutlinerTree tree = buildOutlinerTree(m, templateNames, {});

    const std::vector<u32> hide{200, 100, 200};
    std::vector<u32> hidden = withHidden({}, hide, true);
    CHECK(hidden == std::vector<u32>{100, 200});
    const std::vector<u32> more{101};
    hidden = withHidden(hidden, more, true);
    CHECK(hidden == std::vector<u32>{100, 101, 200});
    const std::vector<u32> show{100, 4242};
    hidden = withHidden(hidden, show, false);
    CHECK(hidden == std::vector<u32>{101, 200});

    // "Hide others" hides every entity of the map but the ones kept
    const std::vector<u32> keep{102, 200};
    CHECK(hiddenAllBut(tree, keep) == std::vector<u32>{100, 101, 103, 201});

    // ids the map no longer carries drop out of the set
    CHECK(hiddenOnTree({101, 4242}, tree) == std::vector<u32>{101});
}

TEST_CASE("the selection of a map holds the entities the filter shows", "[outliner]")
{
    const map::Map m = syntheticMap();
    const std::vector<u32> picked{200, 100, 101};

    // nothing hidden: the selection and its current one as they were
    render::MapFilter filter;
    render::ShownSelection shown = render::shownSelection(m, filter, picked, 100);
    CHECK(shown.ids == picked);
    CHECK(shown.current == 100);

    // the Structures switched off take the wall out; the current one with it
    // passes to the first one left
    filter.families[render::familyIndex(map::EntityFamily::Structure)] = false;
    shown = render::shownSelection(m, filter, picked, 101);
    CHECK(shown.ids == std::vector<u32>{200, 100});
    CHECK(shown.current == 200);

    // a group switched off takes its entities out
    filter = render::MapFilter{};
    filter.resizeGroups(m.groups.size());
    filter.groups[1] = false;
    shown = render::shownSelection(m, filter, picked, 200);
    CHECK(shown.ids == std::vector<u32>{100, 101});
    CHECK(shown.current == 100);

    // an entity hidden one by one leaves; an id the map does not carry too
    filter = render::MapFilter{};
    filter.hiddenEntities = {100};
    const std::vector<u32> withUnknown{100, 4242, 101};
    shown = render::shownSelection(m, filter, withUnknown, 101);
    CHECK(shown.ids == std::vector<u32>{101});
    CHECK(shown.current == 101);

    // everything hidden: nothing selected and no current one
    filter.hiddenEntities = {100, 101, 200};
    shown = render::shownSelection(m, filter, picked, 100);
    CHECK(shown.ids.empty());
    CHECK(shown.current == 0);
}

TEST_CASE("a click on a hidden entity leaves the selection", "[outliner]")
{
    const map::Map m = syntheticMap();
    using render::SelectionClick;

    // the three of BASE selected, the wall then hidden by its own box: a
    // click on its dimmed row keeps the two others selected, a click on a
    // shown row takes that one alone, a click on nothing empties the selection
    render::MapFilter filter;
    filter.hiddenEntities = {101};
    CHECK(render::selectionClick(m, filter, 101) == SelectionClick::Leave);
    CHECK(render::selectionClick(m, filter, 100) == SelectionClick::Replace);
    CHECK(render::selectionClick(m, filter, 0) == SelectionClick::Clear);

    // hidden by a family switch or by its group: the same
    filter = render::MapFilter{};
    filter.families[render::familyIndex(map::EntityFamily::Structure)] = false;
    CHECK(render::selectionClick(m, filter, 101) == SelectionClick::Leave);
    filter = render::MapFilter{};
    filter.resizeGroups(m.groups.size());
    filter.groups[1] = false;
    CHECK(render::selectionClick(m, filter, 200) == SelectionClick::Leave);
    CHECK(render::selectionClick(m, filter, 102) == SelectionClick::Replace);

    // nothing hidden: every entity of the map is taken
    filter = render::MapFilter{};
    for (const u32 id : {100u, 101u, 102u, 200u}) {
        CHECK(render::selectionClick(m, filter, id) == SelectionClick::Replace);
    }
}

TEST_CASE("the hidden set of a map follows an edit and a reload", "[outliner]")
{
    map::Map m = syntheticMap();
    OutlinerTree tree = buildOutlinerTree(m, templateNames, {});
    const std::vector<u32> hidden{101, 200};
    CHECK(hiddenOnTree(hidden, tree) == hidden);

    // the wall taken out by an edit: its id leaves the set, in place and after
    // the tree is made again
    m.groups[0].entities.erase(m.groups[0].entities.begin() + 1);
    const std::optional<std::vector<OutlinerGroupChange>> changes = outlinerGroupChanges(tree, m, templateNames);
    REQUIRE(changes);
    applyOutlinerChanges(tree, *changes);
    CHECK(hiddenOnTree(hidden, tree) == std::vector<u32>{200});
    const OutlinerTree rebuilt = buildOutlinerTree(m, templateNames, {});
    CHECK(hiddenOnTree(hidden, rebuilt) == std::vector<u32>{200});
}

TEST_CASE("an edit changes the rows of the outliner in place", "[outliner]")
{
    map::Map m = syntheticMap();
    OutlinerTree tree = buildOutlinerTree(m, templateNames, {});

    // a move changes nothing in the tree
    m.groups[0].entities[0].position = Vec3{5.0f, 0.0f, 5.0f};
    std::optional<std::vector<OutlinerGroupChange>> changes = outlinerGroupChanges(tree, m, templateNames);
    REQUIRE(changes);
    CHECK(changes->empty());

    // a copy of the torch at the end of its group and the wall taken out
    map::Entity copy = m.groups[1].entities[0];
    copy.id = 300;
    m.groups[1].entities.push_back(copy);
    m.groups[0].entities.erase(m.groups[0].entities.begin() + 1);
    changes = outlinerGroupChanges(tree, m, templateNames);
    REQUIRE(changes);
    REQUIRE(changes->size() == 2);
    CHECK((*changes)[0].group == 0);
    CHECK((*changes)[0].removed == std::vector<u32>{1});
    CHECK((*changes)[0].added.empty());
    CHECK((*changes)[1].group == 1);
    REQUIRE((*changes)[1].added.size() == 1);
    CHECK((*changes)[1].added[0].id == 300);
    CHECK((*changes)[1].added[0].name == "TORCH_A");

    applyOutlinerChanges(tree, *changes);
    CHECK(tree.entityCount == 6);
    CHECK(tree.rows[0].detail == "3 entities");
    CHECK(tree.rows[1].children.back().id == 300);
    CHECK_FALSE(tree.placeOf(101));
    REQUIRE(tree.placeOf(102));
    CHECK(tree.placeOf(102)->child == 1); // moved up by one
    REQUIRE(tree.placeOf(300));
    CHECK(tree.placeOf(300)->group == 1);
    CHECK(tree.placeOf(300)->child == 2);
    // the tree now agrees with the file
    changes = outlinerGroupChanges(tree, m, templateNames);
    REQUIRE(changes);
    CHECK(changes->empty());

    // a renamed group or one group more: the tree is built again
    map::Map renamed = m;
    renamed.groups[2].name = "OTHER";
    CHECK_FALSE(outlinerGroupChanges(tree, renamed, templateNames));
    map::Map extra = m;
    extra.groups.push_back(map::EntityGroup{"NEW", {}});
    CHECK_FALSE(outlinerGroupChanges(tree, extra, templateNames));
}

TEST_CASE("the outliner of PaladinMain lists its 5 866 entities", "[game][outliner]")
{
    const std::filesystem::path root = gameRootOrSkip();
    std::filesystem::path path;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == ContentKind::Map && f.path.filename() == "PaladinMain.omp") {
            path = f.path;
        }
    }
    REQUIRE_FALSE(path.empty());
    const Result<map::Map> m = map::loadMap(path);
    REQUIRE(m);

    const auto start = std::chrono::steady_clock::now();
    const OutlinerTree tree = buildOutlinerTree(*m, {}, {});
    const auto took = std::chrono::steady_clock::now() - start;
    CHECK(tree.entityCount == 5866);
    CHECK(tree.groupCount == m->groups.size());
    CHECK(tree.places.size() == 5866);
    // the rows of the largest map are made well inside the budget of one
    // event of the interface thread
    CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(took).count() < 100);

    // an entity found by its id, the rest of the map narrowed away
    REQUIRE_FALSE(m->groups.empty());
    REQUIRE_FALSE(m->groups[0].entities.empty());
    const u32 first = m->groups[0].entities[0].id;
    OutlinerQuery query;
    query.text = std::to_string(first);
    const std::vector<OutlinerViewNode> view = filterOutliner(tree, query);
    REQUIRE_FALSE(view.empty());
    CHECK(view[0].row == 0);
    size_t shown = 0;
    for (const OutlinerViewNode& node : view) {
        shown += node.row < tree.groupCount ? node.children.size() : 0;
    }
    // the rows left are the entities whose name or id holds the digits, and
    // every entity of a group whose name holds them
    size_t expected = 0;
    for (const map::EntityGroup& group : m->groups) {
        if (group.name.find(query.text) != std::string::npos) {
            expected += group.entities.size();
            continue;
        }
        for (const map::Entity& entity : group.entities) {
            const bool byName = outlinerEntityName(entity, {}).find(query.text) != std::string::npos;
            const bool byId = std::to_string(entity.id).find(query.text) != std::string::npos;
            expected += byName || byId ? 1 : 0;
        }
    }
    CHECK(shown == expected);
    CHECK(shown < tree.entityCount);
}
