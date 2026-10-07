#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

using test::MeshOptions;
using test::MeshSlot;
using test::ModelOptions;

/// A skinned mesh, a mesh tied to one bone and a mesh that stays in game
/// space, so a model can point at each of them.
MeshOptions skinnedMesh()
{
    MeshOptions options;
    options.chunk = "[TEST]MESH\\1";
    options.name = "Skinned";
    return options;
}

MeshOptions rigidMesh(std::string chunk, bool inGameSpace, bool onTurnedNode = false)
{
    MeshOptions options;
    options.chunk = std::move(chunk);
    options.name = "Rigid";
    options.skinned = false;
    options.matrices = 0;
    options.stride = static_cast<i32>(test::kRigidStride);
    if (onTurnedNode) {
        // hung on a local node carrying the quarter turn of skin space, the
        // way the records store a prop tied to one bone
        options.localNodes = 1;
        options.nodeTurn = true;
    }
    // the box of element 14 holds the three vertices, the one of element 16
    // only does when the mesh is stored in game space
    options.boundsCenter[0] = 1.0f;
    options.boundsCenter[1] = 1.5f;
    options.boundsCenter[2] = 2.0f;
    options.gameBoundsCenter[0] = inGameSpace ? 1.0f : 50.0f;
    options.gameBoundsCenter[1] = inGameSpace ? 1.5f : 50.0f;
    options.gameBoundsCenter[2] = inGameSpace ? 2.0f : 50.0f;
    return options;
}

Bytes packWith(const ModelOptions& model)
{
    return test::packOf({test::meshRecord(skinnedMesh()), test::meshRecord(rigidMesh("[TEST]MESH\\2", false, true)),
                         test::meshRecord(rigidMesh("[TEST]MESH\\3", true)),
                         test::meshRecord(rigidMesh("[TEST]MESH\\4", false)), test::modelRecord(model)},
                        "Model Test");
}

ModelOptions twoMeshModel()
{
    MeshSlot skinned;
    skinned.chunk = "[]MESH\\1";
    skinned.name = "Body";
    skinned.skinIds = {5, 7};

    MeshSlot rigid;
    rigid.chunk = "[]MESH\\2";
    rigid.name = "Eye";
    rigid.skinIds = {3};

    ModelOptions model;
    model.slots = {skinned, rigid};
    model.bones = test::boneChain(4);
    return model;
}

Result<geometry::Model> load(const ModelOptions& options)
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(options));
    REQUIRE(pack);
    return geometry::GeometryLoader(*pack).loadModel(options.chunk);
}

} // namespace

TEST_CASE("GeometryLoader wires a synthetic model to its meshes", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(twoMeshModel()));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    REQUIRE(loader.models().size() == 1);

    Result<geometry::Model> result = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(result);
    const geometry::Model& model = *result;

    CHECK(model.chunk == "[TEST]OBJ\\0");
    CHECK(model.name == "Synthetic Model");
    CHECK(model.hasSkeleton());
    CHECK(model.skinned); // one slot addresses more than one bone
    CHECK(model.scale.x == Approx(2.0f));
    CHECK(model.scale.z == Approx(4.0f));
    CHECK(model.bounds.halfSize.y == Approx(3.0f));
    CHECK(model.bounds.center.x == Approx(1.0f));
    CHECK(model.bounds.center.z == Approx(3.0f));

    REQUIRE(model.meshes.size() == 2);

    const geometry::ModelMesh& body = model.meshes[0];
    CHECK(body.chunk == "[TEST]MESH\\1"); // "[]MESH\1" borrows the namespace of the model
    CHECK(body.name == "Body");
    CHECK(body.materialChunk == "[TEST]MAT\\0");
    CHECK(body.skinIds == std::vector<i32>{5, 7});
    REQUIRE(body.mesh);
    CHECK(body.mesh->chunk == "[TEST]MESH\\1");
    CHECK(body.mesh->skinned);
    CHECK(body.mesh->skinIds == std::vector<i32>{5, 7}); // the palette reaches the mesh
    CHECK(body.mesh->inverseBind.size() == 2);
    CHECK(body.mesh->space == geometry::Space::Skin);

    const geometry::ModelMesh& eye = model.meshes[1];
    CHECK(eye.chunk == "[TEST]MESH\\2");
    CHECK(eye.skinIds == std::vector<i32>{3});
    REQUIRE(eye.mesh);
    CHECK_FALSE(eye.mesh->skinned);
    CHECK(eye.mesh->inverseBind.empty());
    CHECK(eye.mesh->skinIds == std::vector<i32>{3});
    // the record hangs the mesh on a local node carrying the quarter turn:
    // the vertices are stored in the space of its bone
    CHECK(eye.mesh->space == geometry::Space::Skin);
}

TEST_CASE("GeometryLoader leaves a mesh of another pack unresolved", "[geometry]")
{
    ModelOptions options = twoMeshModel();
    options.slots[1].chunk = "[]MESH\\9";

    Result<geometry::Model> result = load(options);
    REQUIRE(result); // a chunk this pack does not hold is not a parse error
    REQUIRE(result->meshes.size() == 2);
    CHECK(result->meshes[0].mesh);
    CHECK_FALSE(result->meshes[1].mesh);
    CHECK(result->meshes[1].chunk == "[TEST]MESH\\9");
    CHECK(result->meshes[1].skinIds == std::vector<i32>{3}); // the palette survives
}

TEST_CASE("GeometryLoader keeps a rigid mesh without local nodes in game space", "[geometry]")
{
    ModelOptions options = twoMeshModel();
    options.slots[1].chunk = "[]MESH\\3";
    options.bones.clear();

    Result<geometry::Model> result = load(options);
    REQUIRE(result);
    CHECK_FALSE(result->hasSkeleton());
    REQUIRE(result->meshes.size() == 2);
    REQUIRE(result->meshes[1].mesh);
    CHECK(result->meshes[1].mesh->space == geometry::Space::Game);

    // the boxes of a record have no say: a mesh without nodes whose game
    // space box misses its vertices is still read as stored in game space,
    // which is what the 32 such meshes of the game ask for
    options.slots[1].chunk = "[]MESH\\4";
    Result<geometry::Model> other = load(options);
    REQUIRE(other);
    REQUIRE(other->meshes[1].mesh);
    CHECK(other->meshes[1].mesh->space == geometry::Space::Game);
    CHECK(other->meshes[1].mesh->placement.at(1, 1) == Approx(1.0f));
}

TEST_CASE("GeometryLoader keeps the volume sphere of a model only when a mesh of it stores the sphere", "[geometry]")
{
    MeshOptions carrier = rigidMesh("[TEST]MESH\\9", true);
    carrier.boxCenters = {5.0f};
    carrier.sphere[0] = 1.0f;
    carrier.sphere[1] = 2.0f;
    carrier.sphere[2] = 3.0f;
    carrier.sphere[3] = 4.0f;

    MeshSlot slot;
    slot.chunk = "[]MESH\\9";
    slot.name = "Carrier";
    ModelOptions copied;
    copied.slots = {slot};
    copied.sphere[0] = 1.0f;
    copied.sphere[1] = 2.0f;
    copied.sphere[2] = 3.0f;
    copied.sphere[3] = 4.0f;

    ModelOptions stale = copied;
    stale.chunk = "[TEST]OBJ\\1";
    stale.sphere[3] = 9.0f;

    ModelOptions filler = copied;
    filler.chunk = "[TEST]OBJ\\2";
    filler.sphereFiller = true;

    Result<container::Pack> pack = container::Pack::fromMemory(test::packOf(
        {test::meshRecord(carrier), test::modelRecord(copied), test::modelRecord(stale), test::modelRecord(filler)},
        "Spheres"));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    Result<geometry::Model> first = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(first);
    REQUIRE_FALSE(first->volumeSphere.empty());
    CHECK(first->volumeSphere.center.y == Approx(2.0f));
    CHECK(first->volumeSphere.radius == Approx(4.0f));

    // a sphere no mesh of the model stores is what the exporter left behind
    Result<geometry::Model> second = loader.loadModel("[TEST]OBJ\\1");
    REQUIRE(second);
    CHECK(second->volumeSphere.empty());

    // the 0xED filler reads as a number far below zero and is dropped too
    Result<geometry::Model> third = loader.loadModel("[TEST]OBJ\\2");
    REQUIRE(third);
    CHECK(third->volumeSphere.empty());
}

TEST_CASE("GeometryLoader rejects broken models without crashing", "[geometry]")
{
    SECTION("the bone map does not match the inverse bind matrices")
    {
        ModelOptions options = twoMeshModel();
        options.slots[0].skinIds = {5, 7, 9}; // the mesh carries two matrices

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("bone map of [TEST]MESH\\1") != std::string::npos);
    }

    SECTION("a mesh without matrices gets a palette of more than one bone")
    {
        ModelOptions options = twoMeshModel();
        options.slots[1].skinIds = {3, 4};

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("inverse bind matrices") != std::string::npos);
    }

    SECTION("there are fewer bone maps than meshes")
    {
        ModelOptions options = twoMeshModel();
        options.dropLastMap = true;

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("bone maps") != std::string::npos);
    }

    SECTION("the reference points at a record that is not a mesh")
    {
        ModelOptions options = twoMeshModel();
        options.slots[0].chunk = "[]OBJ\\0"; // the model itself

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("points at a") != std::string::npos);
    }
}

TEST_CASE("GeometryLoader reports a chunk that is not a model", "[geometry]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(packWith(twoMeshModel()));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    CHECK_FALSE(loader.loadModel("[TEST]OBJ\\7"));
    Result<geometry::Model> mesh = loader.loadModel("[TEST]MESH\\1");
    REQUIRE_FALSE(mesh);
    CHECK(mesh.error().message.find("not a model record") != std::string::npos);
}

// ------------------------------------------------------------ the whole game

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("every model of the installation parses", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    size_t models = 0;
    size_t withSkeleton = 0;
    size_t skinnedModels = 0;
    size_t slots = 0;          // mesh references of every model
    size_t nameless = 0;       // references that name no mesh at all
    size_t otherPack = 0;      // references this pack cannot resolve
    size_t pairs = 0;          // references resolved inside the same pack
    size_t paletteMatches = 0; // palette size == number of inverse bind matrices
    size_t maxPalette = 0;     // the largest bone palette of any slot
    size_t rigidPairs = 0;     // one palette entry, no matrices: the mesh hangs off one bone
    size_t skinSpacePairs = 0; // of those, the ones whose record stores them in the space of the bone
    size_t skinSpaceMeshes = 0;
    size_t volumeSpheres = 0; // models whose field 37 is the sphere of one of their meshes

    const ContentRoot content(root);
    REQUIRE(content.valid());
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);

        const geometry::GeometryLoader loader(*pack);
        std::unordered_set<std::string> skinSpace;

        for (const container::AssetRecord* record : loader.models()) {
            INFO(record->chunk);
            Result<geometry::Model> result = loader.loadModel(record->chunk);
            REQUIRE(result);
            const geometry::Model& model = *result;

            ++models;
            withSkeleton += model.hasSkeleton() ? 1 : 0;
            skinnedModels += model.skinned ? 1 : 0;
            slots += model.meshes.size();
            volumeSpheres += model.volumeSphere.empty() ? 0 : 1;

            for (const geometry::ModelMesh& slot : model.meshes) {
                maxPalette = std::max(maxPalette, slot.skinIds.size());
                if (!slot.mesh) {
                    (slot.chunk.empty() ? nameless : otherPack) += 1;
                    continue;
                }
                ++pairs;
                CHECK(slot.mesh->skinIds == slot.skinIds);
                if (slot.skinIds.size() == slot.mesh->inverseBind.size()) {
                    ++paletteMatches;
                } else {
                    ++rigidPairs;
                    CHECK(slot.skinIds.size() == 1);
                    CHECK(slot.mesh->inverseBind.empty());
                    if (slot.mesh->space != geometry::Space::Game) {
                        ++skinSpacePairs;
                        skinSpace.insert(slot.chunk);
                    }
                }
            }
        }
        skinSpaceMeshes += skinSpace.size();
    }

    CHECK(models == 7741);
    CHECK(withSkeleton == 1043);
    CHECK(skinnedModels == 733);
    CHECK(slots == 26603);

    // every reference either resolves here, names a mesh of another pack, or
    // names no mesh at all
    CHECK(pairs == 25655);
    CHECK(otherPack == 942);
    CHECK(nameless == 6);
    CHECK(pairs + otherPack + nameless == slots);

    // a palette holds one entry per inverse bind matrix, or one single entry
    // and no matrices at all, which is a mesh rigidly tied to one bone
    CHECK(paletteMatches == 24997);
    CHECK(rigidPairs == 658);

    // the largest palette of the game; the renderer holds 128 entries, so no
    // mesh ever needs splitting
    CHECK(maxPalette == 59);

    // most of those single bone meshes are stored in the space of their
    // bone, which the local node of the record says by itself: the 520 pairs
    // the box test of the earlier loader found and six more whose node
    // carries a transform although the game space box holds the stored
    // vertices as well
    CHECK(skinSpacePairs == 526);
    CHECK(skinSpaceMeshes == 459);

    // field 37 is the sphere of the mesh carrying the volumes, on the models
    // that have one; the rest hold leftovers and read as no sphere
    CHECK(volumeSpheres == 3859);
}
