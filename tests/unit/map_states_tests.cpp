// The structure pieces of a map drawn in a state: what a piece draws, as a
// plain function, the scene of the Tower in the states 0, 1 and 5, and the
// states the maps offer.

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/map/map.hpp>
#include <th/map/placement.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;
using Catch::Approx;

namespace {

constexpr u32 kThroneEntity = 33'554'446; // BLOCK_025, template 163578639
constexpr u32 kHullEntity = 33'554'468;   // Tower_Exterior_HullArea1Broken_004, model OBJ\23
constexpr u32 kVisionBlock = 33'554'648;  // VISIONBLOCK, template Vision Block, the stand-in alone
const std::string kStandIn{map::kStateStandIn};

/// The objects of the tower drawn as `options` say, with their markers and picks.
render::MapScene towerWith(const map::Map& tower, const map::TemplateIndex& index, Installation& installation,
                           render::MapObjectOptions options)
{
    render::MapScene built = render::buildMapScene(tower);
    CachePacks opener(installation.packs);
    options.source = installation.source.get();
    built.objects = render::buildMapObjects(tower, index, opener, options);
    built.markers = render::buildMapMarkers(tower, built.objects);
    render::numberMapPicks(built);
    return built;
}

/// The objects of the tower drawn in `state`, with their markers and picks.
render::MapScene towerIn(const map::Map& tower, const map::TemplateIndex& index, Installation& installation, int state)
{
    render::MapObjectOptions options;
    options.state = state;
    return towerWith(tower, index, installation, std::move(options));
}

/// The same at the stage the scripts named set, over state 0.
render::MapScene towerAt(const map::Map& tower, const map::TemplateIndex& index, Installation& installation,
                         const std::vector<std::string>& scripts)
{
    render::MapObjectOptions options;
    Result<map::StageStates> stage = map::stageStates(tower, scripts);
    REQUIRE(stage.ok());
    options.stage = std::move(*stage);
    return towerWith(tower, index, installation, std::move(options));
}

const map::Entity* entityOf(const map::Map& m, u32 id)
{
    for (const map::EntityGroup& group : m.groups) {
        for (const map::Entity& entity : group.entities) {
            if (entity.id == id) {
                return &entity;
            }
        }
    }
    return nullptr;
}

const render::MapPick* pickOf(const render::MapScene& built, u32 entityId)
{
    for (const render::MapPick& pick : built.picks) {
        if (pick.entityId == entityId) {
            return &pick;
        }
    }
    return nullptr;
}

const render::MapModel* modelNamed(const render::MapScene& built, const std::string& chunk)
{
    for (const render::MapModel& model : built.objects.models) {
        if (model.chunk == chunk) {
            return &model;
        }
    }
    return nullptr;
}

/// Instances of the structure pieces whose template lists states.
size_t drawnPieces(const render::MapScene& built, const map::TemplateIndex& index)
{
    size_t count = 0;
    for (const render::MapModel& model : built.objects.models) {
        for (const render::MapInstance& instance : model.instances) {
            const map::ObjectTemplate* tpl = index.find(instance.templateId);
            const bool piece = instance.family == map::EntityFamily::Structure;
            count += piece && tpl != nullptr && tpl->hasStates() ? 1 : 0;
        }
    }
    return count;
}

/// How far the middle of the box of a pick lies from a place.
float pivotOf(const render::MapScene& built, const render::MapPick& pick, const Vec3& place)
{
    const geometry::Obb box = render::mapPickBounds(built, pick);
    return glm::distance(glm::vec3(box.center.x, box.center.y, box.center.z), glm::vec3(place.x, place.y, place.z));
}

/// The throne draws `chunk`: its box is the box of that model, not the box of
/// the stand-in, and its pivot (its position) lies off the middle of it.
void checkThrone(const render::MapScene& built, const Vec3& place, const std::string& chunk)
{
    const render::MapPick* pick = pickOf(built, kThroneEntity);
    REQUIRE(pick != nullptr);
    REQUIRE(pick->model >= 0);
    const render::MapModel& model = built.objects.models[static_cast<size_t>(pick->model)];
    CHECK(model.chunk == chunk);
    const geometry::Obb box = render::mapPickBounds(built, *pick);
    const glm::vec3 half(box.halfSize.x, box.halfSize.y, box.halfSize.z);
    CHECK(half == (model.boundsMax - model.boundsMin) * 0.5f);
    // the stand-in, which only the helper boxes shown draw, is nowhere
    CHECK(modelNamed(built, kStandIn) == nullptr);
    // the box of the throne mesh alone: the helper box at the origin of the
    // piece stays out of it (it read 28.95, 28.93 and 29.46 with the box)
    const float pivot = pivotOf(built, *pick, place);
    INFO("the pivot lies " << pivot << " units from the middle of " << chunk);
    CHECK(pivot == Approx(57.0f).margin(0.5f));
}

/// No piece its state draws nothing for is a marker, and each has a pick.
void checkUndrawn(const render::MapScene& built)
{
    for (const render::MapUndrawnPiece& piece : built.objects.undrawn) {
        INFO("entity " << piece.entityId);
        const render::MapPick* pick = pickOf(built, piece.entityId);
        REQUIRE(pick != nullptr);
        CHECK(pick->undrawn >= 0);
        CHECK(pick->markerBatch < 0);
    }
}

} // namespace

TEST_CASE("a piece draws the model of the state shown, a piece without states its own", "[map]")
{
    map::ObjectTemplate throne;
    throne.flag = {19, 80, 70, 0};
    throne.modelChunk = kStandIn;
    throne.states.resize(map::kTemplateStateCount);
    throne.states[0] = {"[TEST]OBJ\\10", "Throne Broken"};
    throne.states[1] = {"[TEST]OBJ\\11", "Throne Fixed"};
    CHECK(map::drawnModel(throne, 0) == "[TEST]OBJ\\10");
    CHECK(map::drawnModel(throne, 1) == "[TEST]OBJ\\11");
    CHECK(map::drawnModel(throne, 2).empty()); // nothing but the stand-in
    CHECK(map::standInModel(throne, 2) == kStandIn);
    CHECK(map::standInModel(throne, 1).empty());
    CHECK(map::standInModel(throne, 9).empty()); // outside the list: no model at all

    // the stand-in without states (the invisible walk planes) draws nothing
    // either: the helper boxes shown draw it
    map::ObjectTemplate walkPlane = throne;
    walkPlane.states.clear();
    CHECK(map::drawnModel(walkPlane, 0).empty());
    CHECK(map::drawnModel(walkPlane, std::nullopt).empty());
    CHECK(map::standInModel(walkPlane, 5) == kStandIn);
    CHECK(map::standInModel(walkPlane, std::nullopt) == kStandIn);

    map::ObjectTemplate pine;
    pine.modelChunk = "[TEST]OBJ\\3";
    CHECK(map::drawnModel(pine, 0) == "[TEST]OBJ\\3");
    CHECK(map::drawnModel(pine, 7) == "[TEST]OBJ\\3");
}

TEST_CASE("a prop keeps the model of its template until a stage gives it a state", "[map][stage]")
{
    // a pumpkin whose list names the barrel it was copied from
    map::ObjectTemplate pumpkin;
    pumpkin.flag = {24, 48, 70, 0};
    pumpkin.modelChunk = "[TEST]OBJ\\20";
    pumpkin.states.resize(map::kTemplateStateCount);
    pumpkin.states[0] = {"[TEST]OBJ\\9", "Barrel"};
    pumpkin.states[1] = {"[TEST]OBJ\\10", "Barrel_Broken"};
    CHECK(map::drawnModel(pumpkin, std::nullopt) == "[TEST]OBJ\\20");
    CHECK(map::drawnModel(pumpkin, 1) == "[TEST]OBJ\\10");
    CHECK(map::drawnModel(pumpkin, 2) == "[TEST]OBJ\\20"); // no link: field 31
    // the cage of the jewel: the stand-in in field 31 is no model either
    map::ObjectTemplate cage = pumpkin;
    cage.modelChunk = kStandIn;
    cage.states[0] = {kStandIn, "Dummy Model [DO NOT REMOVE]"};
    cage.states[1] = {"[TEST]OBJ\\316", "Cage - Prop"};
    CHECK(map::drawnModel(cage, std::nullopt).empty());
    CHECK(map::drawnModel(cage, 0).empty());
    CHECK(map::drawnModel(cage, 1) == "[TEST]OBJ\\316");

    // the state shown: a structure piece takes the one of the view where no
    // stage sets it, a prop none
    map::Entity piece;
    piece.id = 1;
    piece.flag = {19, 80, 70, 0};
    map::Entity prop;
    prop.id = 2;
    prop.flag = {24, 48, 70, 0};
    map::StageStates stage;
    CHECK(stage.shownState(piece, 3) == std::optional<int>(3));
    CHECK(stage.shownState(prop, 3) == std::nullopt);
    stage.scripts = {"Tomb1"};
    stage.pieces[2] = map::PieceState{1, 0};
    CHECK(stage.shownState(prop, 3) == std::optional<int>(1));
}

TEST_CASE("the tower draws its pieces in the state shown", "[render][map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    INFO(templates.failure());
    REQUIRE(templates.index() != nullptr);
    const map::TemplateIndex& index = *templates.index();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const Result<map::Map> tower = map::loadMap(mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(tower);
    const map::Entity* throne = entityOf(*tower, kThroneEntity);
    REQUIRE(throne != nullptr);

    // the pieces with a model in each state: 152 pieces list states
    CHECK(map::structureStateCounts(*tower, index) ==
          std::vector<map::StateCount>{{0, 127}, {1, 56}, {2, 29}, {3, 29}, {4, 27}, {5, 39}, {6, 16}, {7, 16}});

    const render::MapScene broken = towerIn(*tower, index, *installation, 0);
    CHECK(broken.objects.state == 0);
    // 127 have a model in state 0 and 122 draw it: no pack holds the one of
    // Tower_Exterior_Scaffolding1, and the four SpellObjects name a _BLOCK
    // model whose mesh no pack holds (they stand as markers)
    CHECK(drawnPieces(broken, index) == 122);
    // and the cage of the jewel, a prop whose field 31 is the stand-in, while
    // no stage gives it a state, the 58 pieces of the stand-in alone and the
    // two of models of helper boxes alone (the forge walk planes, the armory)
    CHECK(broken.objects.undrawn.size() == 152 - 127 + 1 + 58 + 2);
    checkThrone(broken, throne->position, "[OVERLORDTOWER_BROKEN_OPTIMIZED]OBJ\\140");
    checkUndrawn(broken);

    const render::MapScene fixed = towerIn(*tower, index, *installation, 1);
    CHECK(drawnPieces(fixed, index) == 56);
    CHECK(fixed.objects.undrawn.size() == 152 - 56 + 1 + 58 + 2);
    checkThrone(fixed, throne->position, "[OVERLORDTOWER_STATES_OPTIMIZED]OBJ\\141");
    checkUndrawn(fixed);

    // state 5, the final corrupt look: the throne 56.89, 57.08 and 57.02
    // units from the middle of its model in the states 0, 1 and 5
    const render::MapScene corrupt = towerIn(*tower, index, *installation, 5);
    checkThrone(corrupt, throne->position, "[OVERLORDTOWER_STATES_OPTIMIZED]OBJ\\145");

    // the hull piece names the helper box of the throne first, with a floor
    // material: its box is that of its 17 other meshes (90.41 with the box)
    const map::Entity* hull = entityOf(*tower, kHullEntity);
    const render::MapPick* hullPick = pickOf(broken, kHullEntity);
    REQUIRE(hull != nullptr);
    REQUIRE(hullPick != nullptr);
    CHECK(pivotOf(broken, *hullPick, hull->position) == Approx(95.35f).margin(0.01f));
}

namespace {

/// The model an entity is drawn with in `built`, empty where it draws none.
std::string drawnChunk(const render::MapScene& built, u32 entityId)
{
    const render::MapPick* pick = pickOf(built, entityId);
    REQUIRE(pick != nullptr);
    return pick->model >= 0 ? built.objects.models[static_cast<size_t>(pick->model)].chunk : std::string();
}

} // namespace

TEST_CASE("the stand-in of the tower draws nothing unless the helper boxes are shown", "[render][map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    REQUIRE(templates.index() != nullptr);
    const map::TemplateIndex& index = *templates.index();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const Result<map::Map> tower = map::loadMap(mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(tower);

    // the 58 pieces whose template lists no states and names the stand-in: 55
    // invisible walk planes, 2 skewed ones and the vision block by the Heart
    size_t without = 0;
    for (const map::EntityGroup& group : tower->groups) {
        for (const map::Entity& entity : group.entities) {
            const map::ObjectTemplate* tpl = index.find(entity.templateId);
            without += tpl != nullptr && !tpl->hasStates() && tpl->modelChunk == kStandIn ? 1 : 0;
        }
    }
    CHECK(without == 58);

    // hidden: none drawn, each held by a pick no click names, no marker
    const render::MapScene hidden = towerIn(*tower, index, *installation, 0);
    CHECK(modelNamed(hidden, kStandIn) == nullptr);
    CHECK(hidden.objects.undrawn.size() == 152 - 127 + 1 + 58 + 2);
    const render::MapPick* vision = pickOf(hidden, kVisionBlock);
    REQUIRE(vision != nullptr);
    CHECK(vision->undrawn >= 0);
    checkUndrawn(hidden);

    // shown: the stand-in drawn and picked wherever a piece names it
    render::MapObjectOptions options;
    options.helperBoxes = true;
    const render::MapScene shown = towerWith(*tower, index, *installation, std::move(options));
    const render::MapModel* standIn = modelNamed(shown, kStandIn);
    REQUIRE(standIn != nullptr);
    // the 58, the 23 pieces whose state 0 falls back to it and the cage of the
    // jewel; the two whose template names no model at all stay undrawn
    CHECK(standIn->instances.size() == 58 + 23 + 1);
    CHECK(shown.objects.undrawn.size() == 2);
    CHECK(drawnChunk(shown, kVisionBlock) == kStandIn);
}

TEST_CASE("the props of a map take the states a stage gives them", "[render][map][stage][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    INFO(templates.failure());
    REQUIRE(templates.index() != nullptr);
    const map::TemplateIndex& index = *templates.index();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const Result<map::Map> tower = map::loadMap(mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(tower);
    constexpr u32 kCage = 33'554'488;  // CAGE_JEWEL, Jewel Cage
    constexpr u32 kHeart = 33'555'621; // HEART, TowerHeart

    // no stage: the cage keeps its field 31, the stand-in, and draws nothing;
    // the Heart its dark stone, not the bright one of its state 0
    const render::MapScene opened = towerIn(*tower, index, *installation, 0);
    CHECK(drawnChunk(opened, kCage).empty());
    CHECK(pickOf(opened, kCage)->undrawn >= 0);
    CHECK(drawnChunk(opened, kHeart) == "[HALF_PROP_WORLDSTONE]OBJ\\4");
    // the structure state of the view leaves the props as they are
    CHECK(drawnChunk(towerIn(*tower, index, *installation, 1), kCage).empty());

    // the jewel captured: both scripts that set the cage give it state 1
    for (const char* script : {"_S04_Jewel", "CS Jewel - OnEnd - D5_CAPTUREJEWEL2"}) {
        INFO(script);
        const render::MapScene jewel = towerAt(*tower, index, *installation, {script});
        CHECK(drawnChunk(jewel, kCage) == "[OVERLORDTOWER_STATES_OPTIMIZED]OBJ\\316");
        CHECK(jewel.objects.shownState(*entityOf(*tower, kCage)) == std::optional<int>(1));
    }

    // a rubble tower of the Paladin main domain, brought down by the script
    // that ends the second fight: field 31 standing, state 1 fallen
    const Result<map::Map> paladin = map::loadMap(root / "Maps" / "domain_03" / "Main Domain" / "PaladinMain.omp");
    REQUIRE(paladin);
    constexpr u32 kRubbleTower = 33'560'946; // TOWER1, TowerState
    CHECK(drawnChunk(towerIn(*paladin, index, *installation, 0), kRubbleTower) ==
          "[STRUCTURE_PAL_WARRIORRUBBLE]OBJ\\8");
    CHECK(drawnChunk(towerAt(*paladin, index, *installation, {"CS_Fight2_off"}), kRubbleTower) ==
          "[STRUCTURE_PAL_WARRIORRUBBLE]OBJ\\9");
}

TEST_CASE("the tower draws each piece in the state a stage gives it", "[render][map][stage][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    INFO(templates.failure());
    REQUIRE(templates.index() != nullptr);
    const map::TemplateIndex& index = *templates.index();
    const std::unique_ptr<Installation> installation = openInstallation(root);
    REQUIRE(installation);
    const Result<map::Map> tower = map::loadMap(mapFile(root, "Tower", "Tower.omp"));
    REQUIRE(tower);
    const map::Entity* throne = entityOf(*tower, kThroneEntity);
    REQUIRE(throne != nullptr);
    const map::ObjectTemplate* throneTemplate = index.find(throne->templateId);
    REQUIRE(throneTemplate != nullptr);

    // the fixed tower over state 0: the throne draws its Fixed model, which
    // state 1 of the one number showed for every piece
    const render::MapScene fixed = towerAt(*tower, index, *installation, {"_S03_Fixed"});
    CHECK(fixed.objects.state == 0);
    CHECK(fixed.objects.stage.scripts == std::vector<std::string>{"_S03_Fixed"});
    CHECK(fixed.objects.stateOf(kThroneEntity) == 1);
    checkThrone(fixed, throne->position, "[OVERLORDTOWER_STATES_OPTIMIZED]OBJ\\141");
    // 121 pieces draw, where state 1 for all drew 56: the pieces the stage
    // leaves alone stay in state 0 and draw their models there
    CHECK(drawnPieces(fixed, index) == 121);
    checkUndrawn(fixed);

    // a mistress level laid over it: the throne goes to state 2
    const render::MapScene level = towerAt(*tower, index, *installation, {"_S03_Fixed", "_S03_M01_Lvl1"});
    CHECK(level.objects.stateOf(kThroneEntity) == 2);
    checkThrone(level, throne->position, map::stateModel(*throneTemplate, 2));
    CHECK(drawnPieces(level, index) == 123);

    // the broken tower draws what state 0 draws: every piece it sets goes to 0
    const render::MapScene broken = towerAt(*tower, index, *installation, {"_S00_Broken"});
    CHECK(drawnPieces(broken, index) == 122);
    checkThrone(broken, throne->position, "[OVERLORDTOWER_BROKEN_OPTIMIZED]OBJ\\140");
}

TEST_CASE("the maps offer state 0 and the states one of their pieces links another model in", "[map][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    INFO(templates.failure());
    REQUIRE(templates.index() != nullptr);
    const auto offered = [&](const char* folder, const char* name) {
        INFO(name);
        const Result<map::Map> m = map::loadMap(mapFile(root, folder, name));
        REQUIRE(m);
        return map::structureStateCounts(*m, *templates.index());
    };
    using Offered = std::vector<map::StateCount>;
    // every piece has a model in every state, field 50 where its link names
    // none, and none links a chunk past state 0: no list (the tower keeps
    // its eight, see the case above)
    CHECK(offered("domain_03/Sub 01 - Blue Cave", "BlueCave.omp").empty());
    CHECK(offered("domain_04/Sub 03 - Homey Halls", "HomeyHalls1of2.omp").empty());
    CHECK(offered("domain_04/Sub 03 - Homey Halls", "HomeyHalls2of2.omp").empty());
    CHECK(offered("domain_05/Main Domain", "WarriorMain.omp").empty());
    // one piece with a chunk in state 0 alone
    CHECK(offered("domain_02/Sub 03 - Troll Temple", "TrollTemple.omp").empty());
    // 17 of the 41 pieces link a chunk in 0 and 1, the one of state 0 in both
    CHECK(offered("domain_01/Sub 02 - Halfling Homes", "HalflingHomes1of2.omp").empty());
    // the links of state 7 name the models of state 0
    CHECK(offered("domain_04/Sub 05 - Royal Halls", "RoyalHalls.omp") ==
          Offered{{0, 62}, {1, 62}, {2, 62}, {3, 62}, {4, 62}});
}

TEST_CASE("census of the states the maps offer", "[map][game][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const TemplateFixture& templates = TemplateFixture::instance();
    REQUIRE(templates.index() != nullptr);
    size_t placing = 0; // maps that place a piece whose template lists states
    size_t states = 0;  // states past 0 offered over all maps
    std::vector<std::string> listed;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        REQUIRE(m);
        bool places = false;
        for (const map::EntityGroup& group : m->groups) {
            for (const map::Entity& entity : group.entities) {
                const map::ObjectTemplate* tpl = templates.index()->find(entity.templateId);
                places = places || (tpl != nullptr && tpl->hasStates() && entity.hasTransform &&
                                    entity.family() == map::EntityFamily::Structure);
            }
        }
        placing += places ? 1 : 0;
        const std::vector<map::StateCount> counts = map::structureStateCounts(*m, *templates.index());
        if (!counts.empty()) {
            listed.push_back(file::toUtf8(f.relative.filename()));
            states += counts.size() - 1;
        }
    }
    std::sort(listed.begin(), listed.end());
    CHECK(placing == 34);
    // 11 show a list with 28 states past 0 (the tower 7, the Royal Halls 4,
    // 2P_RockyRace, Hell's Kitchen, the Dwarf main domain and the Quarry 3
    // each, the five others 1); the other 23 link no other model past state 0
    CHECK(listed == std::vector<std::string>{"2P_Plunder.omp", "2P_RockyRace.omp", "Citadel.omp", "DwarfMain.omp",
                                             "ElfMain.omp", "GoldMine.omp", "HellsKitchen.omp", "PaladinMain.omp",
                                             "Quarry.omp", "RoyalHalls.omp", "Tower.omp"});
    CHECK(states == 28);
}
