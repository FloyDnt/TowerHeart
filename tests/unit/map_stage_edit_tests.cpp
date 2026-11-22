// The scene of the Tower at a stage following an edit of its file: under
// _S03_Fixed with the first mistress level over it, a copy, a removal and a
// move updated in place, each compared with the scene built from the edited
// file; a copy the stage gives another state than its original refused, so
// the scene is built again.

#include "map_fixture.hpp"
#include "test_env.hpp"

#include <th/core/file.hpp>
#include <th/lab/edit_session.hpp>
#include <th/map/map.hpp>
#include <th/map/stage.hpp>
#include <th/map/template_index.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_objects.hpp>
#include <th/render/map_scene.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr u32 kThroneEntity = 33'554'446; // BLOCK_025, template 163578639, state 2 at the level
constexpr u32 kThroneTemplate = 163'578'639;
constexpr u32 kHullEntity = 33'554'468; // BLOCK_004, state 1 at _S03_Fixed
const std::vector<std::string> kStage{"_S03_Fixed", "_S03_M01_Lvl1"};

/// The Tower, its templates and its packs, and an edit session over its bytes.
struct TowerEdit
{
    const map::TemplateIndex* index = nullptr;
    std::unique_ptr<Installation> installation;
    std::optional<lab::EditSession> session;

    explicit TowerEdit(const std::filesystem::path& root)
    {
        const TemplateFixture& templates = TemplateFixture::instance();
        INFO(templates.failure());
        REQUIRE(templates.index() != nullptr);
        index = templates.index();
        installation = openInstallation(root);
        REQUIRE(installation);
        Result<Bytes> bytes = file::readAll(mapFile(root, "Tower", "Tower.omp"));
        REQUIRE(bytes);
        Result<lab::EditSession> opened = lab::EditSession::open(std::move(*bytes), "Maps/Tower/Tower.omp");
        REQUIRE(opened);
        session.emplace(std::move(*opened));
        session->setTemplateLookup([this](u32 globalId) -> std::optional<lab::TemplateFacts> {
            const map::ObjectTemplate* found = index->find(globalId);
            if (found == nullptr) {
                return std::nullopt;
            }
            return lab::TemplateFacts{found->id, found->flag, found->name};
        });
    }

    /// The file as the session holds it now.
    [[nodiscard]] map::Map file() const
    {
        Result<map::Map> parsed = map::parseMap(session->bytes(), "Tower.omp");
        REQUIRE(parsed);
        return std::move(*parsed);
    }

    /// One request applied; the id it gave a new entity, 0 for none.
    u32 apply(const std::string& line)
    {
        const Result<lab::EditRequest> request = lab::parseEditRequest(line);
        REQUIRE(request);
        const Result<lab::SessionEdit> applied = session->apply(*request);
        INFO(line << ": " << (applied ? std::string() : applied.error().message));
        REQUIRE(applied);
        return applied->request.newId;
    }

    /// The scene of `tower` built at a stage over a Structure state, as a
    /// reading of the map gives it.
    [[nodiscard]] render::MapScene sceneOf(const map::Map& tower, const std::vector<std::string>& scripts = kStage,
                                           int state = 0) const
    {
        render::MapObjectOptions options;
        options.state = state;
        Result<map::StageStates> stage = map::stageStates(tower, scripts);
        REQUIRE(stage.ok());
        options.stage = std::move(*stage);
        options.source = installation->source.get();
        render::MapScene built = render::buildMapScene(tower);
        CachePacks opener(installation->packs);
        built.objects = render::buildMapObjects(tower, *index, opener, options);
        built.markers = render::buildMapMarkers(tower, built.objects);
        render::numberMapPicks(built);
        return built;
    }
};

/// The chunks a scene draws for each entity, and the pieces it draws nothing for.
struct Drawn
{
    std::map<u32, std::vector<std::string>> models;
    std::set<u32> undrawn;
};

Drawn drawnBy(const render::MapScene& built)
{
    Drawn drawn;
    for (const render::MapModel& model : built.objects.models) {
        for (const render::MapInstance& instance : model.instances) {
            drawn.models[instance.entityId].push_back(model.chunk);
        }
    }
    for (auto& entry : drawn.models) {
        std::sort(entry.second.begin(), entry.second.end());
    }
    for (const render::MapUndrawnPiece& piece : built.objects.undrawn) {
        drawn.undrawn.insert(piece.entityId);
    }
    return drawn;
}

/// The scene updated in place draws what the scene built from the file does,
/// and holds the same stage.
void checkSame(const render::MapScene& updated, const render::MapScene& rebuilt)
{
    const Drawn a = drawnBy(updated);
    const Drawn b = drawnBy(rebuilt);
    size_t differ = 0;
    u32 first = 0;
    for (const auto& [entityId, chunks] : b.models) {
        const auto found = a.models.find(entityId);
        if (found == a.models.end() || found->second != chunks) {
            first = differ++ == 0 ? entityId : first;
        }
    }
    INFO("entities drawn otherwise: " << differ << ", the first " << first);
    CHECK(differ == 0);
    CHECK(a.models.size() == b.models.size());
    CHECK(a.undrawn == b.undrawn);
    CHECK(updated.objects.stage.scripts == rebuilt.objects.stage.scripts);
    CHECK(updated.objects.stage.pieces == rebuilt.objects.stage.pieces);
    CHECK(updated.objects.stage.missing == rebuilt.objects.stage.missing);
    CHECK(updated.objects.stage.unfolded.size() == rebuilt.objects.stage.unfolded.size());
}

const std::vector<std::string>* chunksOf(const render::MapScene& built, u32 entityId, Drawn& drawn)
{
    drawn = drawnBy(built);
    const auto found = drawn.models.find(entityId);
    return found == drawn.models.end() ? nullptr : &found->second;
}

} // namespace

TEST_CASE("the tower at a stage follows a copy, a removal and a move in place", "[render][map][stage][edit][game]")
{
    TowerEdit tower(gameRootOrSkip());
    render::MapScene built = tower.sceneOf(tower.file());
    REQUIRE(built.objects.stateOf(kThroneEntity) == 2);
    const map::ObjectTemplate* throne = tower.index->find(kThroneTemplate);
    REQUIRE(throne != nullptr);

    // a copy that keeps the script name: the stage sets it as it sets the
    // original, so it draws the same model and the stage counts it
    const u32 copyId = tower.apply("copy entity=33554446 keep-name");
    REQUIRE(copyId != 0);
    const map::Map copied = tower.file();
    REQUIRE(render::updateMapScene(built, copied, render::MapEntityChange::Added, copyId, kThroneEntity));
    CHECK(built.objects.stateOf(copyId) == 2);
    Drawn drawn;
    const std::vector<std::string>* copy = chunksOf(built, copyId, drawn);
    REQUIRE(copy != nullptr);
    CHECK(*copy == std::vector<std::string>{map::stateModel(*throne, 2)});
    checkSame(built, tower.sceneOf(copied));

    // a piece the stage sets taken out: the stage no longer counts it
    tower.apply("remove entity=33554468");
    const map::Map removed = tower.file();
    REQUIRE(render::updateMapScene(built, removed, render::MapEntityChange::Removed, kHullEntity));
    CHECK(built.objects.stage.find(kHullEntity) == nullptr);
    checkSame(built, tower.sceneOf(removed));

    // the throne moved: its state stays
    tower.apply("entity=33554446 20 300,40,300");
    const map::Map moved = tower.file();
    REQUIRE(render::updateMapScene(built, moved, render::MapEntityChange::Moved, kThroneEntity));
    checkSame(built, tower.sceneOf(moved));
}

TEST_CASE("the tower at a stage is built again for a copy the stage leaves in the Structure state",
          "[render][map][stage][edit][game]")
{
    TowerEdit tower(gameRootOrSkip());
    render::MapScene built = tower.sceneOf(tower.file());
    const map::ObjectTemplate* throne = tower.index->find(kThroneTemplate);
    REQUIRE(throne != nullptr);
    const Drawn before = drawnBy(built);

    // a copy without the script name: no script of the stage names it, so a
    // reading draws it in the Structure state, the broken throne, which the
    // copied instances of the level throne are not
    const u32 copyId = tower.apply("copy entity=33554446");
    const map::Map copied = tower.file();
    CHECK_FALSE(render::updateMapScene(built, copied, render::MapEntityChange::Added, copyId, kThroneEntity));
    CHECK(drawnBy(built).models == before.models); // left as it was
    CHECK(built.objects.stage.find(copyId) == nullptr);
    const render::MapScene rebuilt = tower.sceneOf(copied);
    CHECK(rebuilt.objects.stateOf(copyId) == 0);
    Drawn drawn;
    const std::vector<std::string>* copy = chunksOf(rebuilt, copyId, drawn);
    REQUIRE(copy != nullptr);
    CHECK(*copy == std::vector<std::string>{"[OVERLORDTOWER_BROKEN_OPTIMIZED]OBJ\\140"});

    // an entity placed from the template of the throne: the window copies the
    // instances of an entity of that template, the throne, and is refused alike
    const u32 placed = tower.apply("add template=163578639 position=310,40,310");
    REQUIRE(placed != 0);
    const map::Map added = tower.file();
    CHECK_FALSE(render::updateMapScene(built, added, render::MapEntityChange::Added, placed, kThroneEntity));
    // it carries no script name, so the stage leaves it in the Structure state
    CHECK(map::stageStates(added, kStage)->find(placed) == nullptr);
}

TEST_CASE("the tower at a stage is built again for a copy of a prop the stage set", "[render][map][stage][edit][game]")
{
    // the cage of the jewel at _S04_Jewel over state 1: the stage sets it to
    // 1, the cage; a copy without its name is set by nothing and draws field
    // 31, the stand-in, so nothing, though the Structure state is 1 as well
    constexpr u32 kCage = 33'554'488;
    const std::vector<std::string> jewel{"_S04_Jewel"};
    TowerEdit tower(gameRootOrSkip());
    render::MapScene built = tower.sceneOf(tower.file(), jewel, 1);
    REQUIRE(built.objects.stateOf(kCage) == 1);
    Drawn drawn;
    const std::vector<std::string>* cage = chunksOf(built, kCage, drawn);
    REQUIRE(cage != nullptr);
    CHECK(*cage == std::vector<std::string>{"[OVERLORDTOWER_STATES_OPTIMIZED]OBJ\\316"});

    const u32 copyId = tower.apply("copy entity=33554488");
    const map::Map copied = tower.file();
    CHECK_FALSE(render::updateMapScene(built, copied, render::MapEntityChange::Added, copyId, kCage));
    const render::MapScene rebuilt = tower.sceneOf(copied, jewel, 1);
    CHECK(chunksOf(rebuilt, copyId, drawn) == nullptr);
    CHECK(chunksOf(rebuilt, kCage, drawn) != nullptr);

    // a copy that keeps the name is set as the cage is: followed in place
    const u32 named = tower.apply("copy entity=33554488 keep-name");
    const map::Map both = tower.file();
    render::MapScene again = tower.sceneOf(copied, jewel, 1);
    REQUIRE(render::updateMapScene(again, both, render::MapEntityChange::Added, named, kCage));
    checkSame(again, tower.sceneOf(both, jewel, 1));
}
