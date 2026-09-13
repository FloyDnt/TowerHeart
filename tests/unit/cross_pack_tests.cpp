#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace th;

namespace {

using test::MeshOptions;
using test::MeshSlot;
using test::ModelOptions;

constexpr const char* kSharedMesh = "[SHARED]MESH\\5";
constexpr const char* kSharedTexture = "[SHARED]TX\\9";

MeshOptions meshOptions(std::string chunk, bool skinned)
{
    MeshOptions options;
    options.chunk = std::move(chunk);
    options.name = "Part";
    options.skinned = skinned;
    options.matrices = skinned ? 2 : 0;
    options.stride = static_cast<i32>(skinned ? test::kSkinnedStride : test::kRigidStride);
    return options;
}

/// A model naming one mesh of its own pack and one of the shared pack.
ModelOptions crossPackModel()
{
    MeshSlot own;
    own.chunk = "[]MESH\\1";
    own.name = "Body";
    own.skinIds = {5, 7};

    MeshSlot shared;
    shared.chunk = kSharedMesh;
    shared.name = "Shield";
    shared.skinIds = {3};

    ModelOptions model;
    model.slots = {own, shared};
    model.bones = test::boneChain(4);
    return model;
}

/// A material whose second texture slot points into the shared pack.
test::MaterialOptions crossPackMaterial()
{
    test::MaterialOptions material;
    material.chunk = "[TEST]MAT\\1";
    material.slots = {
        {geometry::materialSlot::kDiffuse, "[]TX\\0", "Colour.dds", false},
        {geometry::materialSlot::kReflectionMap, kSharedTexture, "Reflection.dds", false},
    };
    return material;
}

Bytes ownPackBytes(const ModelOptions& model)
{
    return test::packOf({test::meshRecord(meshOptions("[TEST]MESH\\1", true)),
                         test::textureRecord("[TEST]TX\\0", "Colour.dds"), test::materialRecord(crossPackMaterial()),
                         test::modelRecord(model)},
                        "Own");
}

Bytes sharedPackBytes()
{
    return test::packOf(
        {test::meshRecord(meshOptions(kSharedMesh, false)), test::textureRecord(kSharedTexture, "Reflection.dds")},
        "Shared");
}

/// Pack source over a single other pack, the smallest shape the interface has.
class SharedPack final : public geometry::PackSource
{
public:
    explicit SharedPack(const container::Pack& pack) : m_pack(pack) {}

    [[nodiscard]] const container::Pack* packFor(const std::string& chunk) const override
    {
        lookups.fetch_add(1);
        return m_pack.findRecord(chunk) ? &m_pack : nullptr;
    }

    mutable std::atomic<int> lookups{0};

private:
    const container::Pack& m_pack;
};

/// The two packs of the synthetic tests plus the source over the second one.
struct TwoPacks
{
    explicit TwoPacks(const ModelOptions& model = crossPackModel())
    {
        Result<container::Pack> ownPack = container::Pack::fromMemory(ownPackBytes(model));
        REQUIRE(ownPack);
        Result<container::Pack> sharedPack = container::Pack::fromMemory(sharedPackBytes());
        REQUIRE(sharedPack);
        own = std::make_unique<container::Pack>(std::move(*ownPack));
        shared = std::make_unique<container::Pack>(std::move(*sharedPack));
        source = std::make_unique<SharedPack>(*shared);
    }

    std::unique_ptr<container::Pack> own;
    std::unique_ptr<container::Pack> shared;
    std::unique_ptr<SharedPack> source;
};

} // namespace

TEST_CASE("a pack source resolves the mesh a model names in another pack", "[geometry]")
{
    const TwoPacks packs;
    const geometry::GeometryLoader loader(*packs.own, packs.source.get());

    Result<geometry::Model> model = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(model);
    REQUIRE(model->meshes.size() == 2);

    CHECK(model->meshes[0].chunk == "[TEST]MESH\\1");
    REQUIRE(model->meshes[0].mesh);

    const geometry::ModelMesh& shared = model->meshes[1];
    CHECK(shared.chunk == kSharedMesh);
    REQUIRE(shared.mesh);
    CHECK(shared.mesh->chunk == kSharedMesh);
    CHECK(shared.mesh->vertices.size() == 3);
    CHECK(shared.mesh->skinIds == std::vector<i32>{3}); // the palette of the model reaches it
    CHECK(packs.source->lookups.load() > 0);
}

TEST_CASE("without a pack source the mesh of another pack stays unresolved", "[geometry]")
{
    const TwoPacks packs;
    const geometry::GeometryLoader loader(*packs.own);

    Result<geometry::Model> model = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(model); // a chunk out of reach is not a parse error
    REQUIRE(model->meshes.size() == 2);
    CHECK(model->meshes[0].mesh);
    CHECK_FALSE(model->meshes[1].mesh);
    CHECK(model->meshes[1].chunk == kSharedMesh);
    CHECK(model->meshes[1].skinIds == std::vector<i32>{3}); // the palette survives
    CHECK(packs.source->lookups.load() == 0);
}

TEST_CASE("a mesh chunk no pack holds leaves the slot empty", "[geometry]")
{
    // the game ships references whose record it no longer holds, so a chunk
    // nothing answers is data rather than a broken model
    ModelOptions options = crossPackModel();
    options.slots[1].chunk = "[NOWHERE]MESH\\1";
    const TwoPacks packs(options);

    const geometry::GeometryLoader loader(*packs.own, packs.source.get());
    Result<geometry::Model> model = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(model);
    REQUIRE(model->meshes.size() == 2);
    CHECK(model->meshes[0].mesh);
    CHECK_FALSE(model->meshes[1].mesh);

    // asked for on its own the chunk does report the miss
    Result<std::shared_ptr<const geometry::Mesh>> mesh = loader.mesh("[NOWHERE]MESH\\1");
    REQUIRE_FALSE(mesh);
    CHECK(mesh.error().message.find("[NOWHERE]MESH\\1") != std::string::npos);
}

TEST_CASE("a pack source resolves the texture slot of another pack", "[geometry]")
{
    const TwoPacks packs;

    SECTION("with a source both slots resolve")
    {
        const geometry::GeometryLoader loader(*packs.own, packs.source.get());
        Result<geometry::Material> material = loader.loadMaterial("[TEST]MAT\\1");
        REQUIRE(material);
        REQUIRE(material->textures.size() == 2);
        CHECK(material->textures[0].resolved);
        CHECK(material->textures[1].chunk == kSharedTexture);
        CHECK(material->textures[1].resolved);
    }

    SECTION("without one the shared slot stays unresolved")
    {
        const geometry::GeometryLoader loader(*packs.own);
        Result<geometry::Material> material = loader.loadMaterial("[TEST]MAT\\1");
        REQUIRE(material);
        REQUIRE(material->textures.size() == 2);
        CHECK(material->textures[0].resolved);
        CHECK_FALSE(material->textures[1].resolved);
    }
}

TEST_CASE("the loader parses a record once", "[geometry]")
{
    const TwoPacks packs;
    const geometry::GeometryLoader loader(*packs.own, packs.source.get());

    Result<geometry::Model> first = loader.loadModel("[TEST]OBJ\\0");
    Result<geometry::Model> second = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(first->meshes.size() == 2);
    REQUIRE(second->meshes.size() == 2);

    // the same chunk with the same bone palette gives the same mesh, in the own
    // pack as well as in the shared one
    CHECK(first->meshes[0].mesh == second->meshes[0].mesh);
    CHECK(first->meshes[1].mesh == second->meshes[1].mesh);

    Result<std::shared_ptr<const geometry::Material>> material = loader.material("[TEST]MAT\\1");
    Result<std::shared_ptr<const geometry::Material>> again = loader.material("[TEST]MAT\\1");
    REQUIRE(material);
    REQUIRE(again);
    CHECK(*material == *again);

    // the mesh without a palette is a value of its own, and it too is kept
    Result<std::shared_ptr<const geometry::Mesh>> plain = loader.mesh("[TEST]MESH\\1");
    REQUIRE(plain);
    CHECK((*plain)->skinIds.empty());
    CHECK(*plain != first->meshes[0].mesh);
    Result<std::shared_ptr<const geometry::Mesh>> plainAgain = loader.mesh("[TEST]MESH\\1");
    REQUIRE(plainAgain);
    CHECK(*plain == *plainAgain);
}

TEST_CASE("loading the same model concurrently hands out one mesh", "[geometry]")
{
    const TwoPacks packs;
    const geometry::GeometryLoader loader(*packs.own, packs.source.get());

    // every thread races the very first load, which is the one that fills the cache
    constexpr int kThreads = 8;
    constexpr int kRounds = 20;
    std::promise<void> go;
    const std::shared_future<void> started = go.get_future().share();
    std::mutex mutex;
    std::vector<std::shared_ptr<const geometry::Mesh>> seen;
    std::atomic<int> failures{0};

    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&]() {
            started.wait();
            for (int i = 0; i < kRounds; ++i) {
                Result<geometry::Model> model = loader.loadModel("[TEST]OBJ\\0");
                if (!model || model->meshes.size() != 2 || !model->meshes[0].mesh || !model->meshes[1].mesh) {
                    failures.fetch_add(1);
                    continue;
                }
                const std::lock_guard lock(mutex);
                seen.push_back(model->meshes[0].mesh);
                seen.push_back(model->meshes[1].mesh);
            }
        });
    }
    go.set_value();
    for (std::thread& thread : threads) {
        thread.join();
    }

    REQUIRE(failures.load() == 0);
    REQUIRE(seen.size() == static_cast<size_t>(kThreads) * kRounds * 2);
    for (size_t i = 2; i < seen.size(); i += 2) {
        CHECK(seen[i] == seen[0]);
        CHECK(seen[i + 1] == seen[1]);
    }
}

// ------------------------------------------------ dead chunks and the name rule

TEST_CASE("a dead material chunk falls back to the material of that name in the own pack", "[geometry]")
{
    // the mesh names "[TEST]MAT\9" under the name "Stone"; no pack holds that
    // chunk, and the own pack holds exactly one material called Stone
    MeshOptions mesh = meshOptions("[TEST]MESH\\1", false);
    mesh.materialChunk = "[TEST]MAT\\9";
    test::MaterialOptions stone;
    stone.chunk = "[TEST]MAT\\0";
    stone.name = "Stone";
    Result<container::Pack> own =
        container::Pack::fromMemory(test::packOf({test::meshRecord(mesh), test::materialRecord(stone)}, "Own"));
    REQUIRE(own);
    Result<container::Pack> shared = container::Pack::fromMemory(sharedPackBytes());
    REQUIRE(shared);
    const SharedPack source(*shared);

    SECTION("with a source the name decides, and the stored chunk is kept beside it")
    {
        const geometry::GeometryLoader loader(*own, &source);
        Result<std::shared_ptr<const geometry::Mesh>> loaded = loader.mesh("[TEST]MESH\\1");
        REQUIRE(loaded);
        CHECK((*loaded)->materialChunk == "[TEST]MAT\\0");
        CHECK((*loaded)->storedMaterialChunk == "[TEST]MAT\\9");
        CHECK((*loaded)->materialName == "Stone");
        Result<std::shared_ptr<const geometry::Material>> material = loader.material((*loaded)->materialChunk);
        REQUIRE(material);
        CHECK((*material)->name == "Stone");
    }

    SECTION("without a source nothing tells a dead chunk from one of another pack")
    {
        const geometry::GeometryLoader loader(*own);
        Result<std::shared_ptr<const geometry::Mesh>> loaded = loader.mesh("[TEST]MESH\\1");
        REQUIRE(loaded);
        CHECK((*loaded)->materialChunk == "[TEST]MAT\\9");
        CHECK((*loaded)->storedMaterialChunk.empty());
    }

    SECTION("the fallback can be switched off")
    {
        const geometry::GeometryLoader loader(*own, &source, geometry::DanglingReference::LeaveEmpty);
        Result<std::shared_ptr<const geometry::Mesh>> loaded = loader.mesh("[TEST]MESH\\1");
        REQUIRE(loaded);
        CHECK((*loaded)->materialChunk == "[TEST]MAT\\9");
        CHECK((*loaded)->storedMaterialChunk.empty());
    }

    SECTION("a chunk another pack does hold is never replaced, whatever its name")
    {
        test::MaterialOptions other;
        other.chunk = "[TEST]MAT\\9";
        other.name = "Other";
        Result<container::Pack> holder = container::Pack::fromMemory(test::packOf({test::materialRecord(other)}, "H"));
        REQUIRE(holder);
        const SharedPack holding(*holder);
        const geometry::GeometryLoader loader(*own, &holding);
        Result<std::shared_ptr<const geometry::Mesh>> loaded = loader.mesh("[TEST]MESH\\1");
        REQUIRE(loaded);
        CHECK((*loaded)->materialChunk == "[TEST]MAT\\9");
        CHECK((*loaded)->storedMaterialChunk.empty());
        Result<std::shared_ptr<const geometry::Material>> material = loader.material((*loaded)->materialChunk);
        REQUIRE(material);
        CHECK((*material)->name == "Other");
    }

    SECTION("two materials of that name decide nothing")
    {
        test::MaterialOptions twin = stone;
        twin.chunk = "[TEST]MAT\\1";
        Result<container::Pack> doubled = container::Pack::fromMemory(
            test::packOf({test::meshRecord(mesh), test::materialRecord(stone), test::materialRecord(twin)}, "Own"));
        REQUIRE(doubled);
        const geometry::GeometryLoader loader(*doubled, &source);
        Result<std::shared_ptr<const geometry::Mesh>> loaded = loader.mesh("[TEST]MESH\\1");
        REQUIRE(loaded);
        CHECK((*loaded)->materialChunk == "[TEST]MAT\\9");
        CHECK((*loaded)->storedMaterialChunk.empty());
    }
}

TEST_CASE("a dead mesh chunk falls back to the mesh of that name when it fits the palette", "[geometry]")
{
    // the second slot names "[TEST]MESH\7" under the name Shield with a palette
    // of one bone; the own pack holds one mesh called Shield
    ModelOptions model = crossPackModel();
    model.slots[1].chunk = "[]MESH\\7";
    Result<container::Pack> shared = container::Pack::fromMemory(sharedPackBytes());
    REQUIRE(shared);
    const SharedPack source(*shared);

    const auto packWith = [&model](const MeshOptions& shield) {
        return container::Pack::fromMemory(
            test::packOf({test::meshRecord(meshOptions("[TEST]MESH\\1", true)), test::meshRecord(shield),
                          test::textureRecord("[TEST]TX\\0", "Colour.dds"), test::materialRecord(crossPackMaterial()),
                          test::modelRecord(model)},
                         "Own"));
    };

    SECTION("a rigid mesh takes the slot of one bone")
    {
        MeshOptions shield = meshOptions("[TEST]MESH\\5", false);
        shield.name = "Shield";
        Result<container::Pack> own = packWith(shield);
        REQUIRE(own);
        const geometry::GeometryLoader loader(*own, &source);
        Result<geometry::Model> loaded = loader.loadModel("[TEST]OBJ\\0");
        REQUIRE(loaded);
        REQUIRE(loaded->meshes.size() == 2);
        const geometry::ModelMesh& slot = loaded->meshes[1];
        CHECK(slot.chunk == "[TEST]MESH\\5");
        CHECK(slot.storedChunk == "[TEST]MESH\\7");
        REQUIRE(slot.mesh);
        CHECK(slot.mesh->chunk == "[TEST]MESH\\5");
        CHECK(slot.mesh->name == "Shield");
        CHECK(slot.mesh->skinIds == std::vector<i32>{3}); // the palette of the slot reaches it
        // the first slot resolved by chunk and was not touched
        CHECK(loaded->meshes[0].storedChunk.empty());
        CHECK(loaded->meshes[0].chunk == "[TEST]MESH\\1");
    }

    SECTION("a skinned mesh does not take a slot of one bone")
    {
        MeshOptions shield = meshOptions("[TEST]MESH\\5", true);
        shield.name = "Shield";
        Result<container::Pack> own = packWith(shield);
        REQUIRE(own);
        const geometry::GeometryLoader loader(*own, &source);
        Result<geometry::Model> loaded = loader.loadModel("[TEST]OBJ\\0");
        REQUIRE(loaded);
        REQUIRE(loaded->meshes.size() == 2);
        const geometry::ModelMesh& slot = loaded->meshes[1];
        CHECK_FALSE(slot.mesh);
        CHECK(slot.chunk == "[TEST]MESH\\7");
        CHECK(slot.storedChunk.empty());
        CHECK(slot.skinIds == std::vector<i32>{3});
    }
}

TEST_CASE("a dead texture chunk falls back to the texture of that name in the own pack", "[geometry]")
{
    // the reflection slot names "[TEST]TX\9" under the name Reflection.dds; the
    // own pack holds one texture of that name and the shared pack another one,
    // which the rule does not reach: the own pack alone answers by name
    test::MaterialOptions material = crossPackMaterial();
    material.slots[1].chunk = "[]TX\\9";
    Result<container::Pack> own = container::Pack::fromMemory(
        test::packOf({test::textureRecord("[TEST]TX\\0", "Colour.dds"),
                      test::textureRecord("[TEST]TX\\1", "Reflection.dds"), test::materialRecord(material)},
                     "Own"));
    REQUIRE(own);
    Result<container::Pack> shared = container::Pack::fromMemory(sharedPackBytes());
    REQUIRE(shared);
    const SharedPack source(*shared);

    SECTION("with a source the slot resolves to the record of that name")
    {
        const geometry::GeometryLoader loader(*own, &source);
        Result<geometry::Material> loaded = loader.loadMaterial("[TEST]MAT\\1");
        REQUIRE(loaded);
        REQUIRE(loaded->textures.size() == 2);
        CHECK(loaded->textures[0].resolved);
        CHECK(loaded->textures[0].storedChunk.empty());
        CHECK(loaded->textures[1].resolved);
        CHECK(loaded->textures[1].chunk == "[TEST]TX\\1");
        CHECK(loaded->textures[1].storedChunk == "[TEST]TX\\9");
    }

    SECTION("without a source the slot stays as stored")
    {
        const geometry::GeometryLoader loader(*own);
        Result<geometry::Material> loaded = loader.loadMaterial("[TEST]MAT\\1");
        REQUIRE(loaded);
        REQUIRE(loaded->textures.size() == 2);
        CHECK_FALSE(loaded->textures[1].resolved);
        CHECK(loaded->textures[1].chunk == "[TEST]TX\\9");
        CHECK(loaded->textures[1].storedChunk.empty());
    }
}

// ------------------------------------------------------------ the whole game

namespace {

/// The record classes this module reads, the ones a wrong pick would hurt.
bool geometryKind(AssetKind kind)
{
    return kind == AssetKind::Model || kind == AssetKind::Mesh || kind == AssetKind::Material ||
           kind == AssetKind::Animation || kind == AssetKind::Texture;
}

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("every geometry reference of the installation resolves", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    const ContentRoot content(root);
    REQUIRE(content.valid());
    Result<project::Catalog> catalog = project::Catalog::build(content);
    REQUIRE(catalog);
    const project::ChunkIndex index = project::ChunkIndex::build(*catalog);

    size_t slots = 0;         // mesh references of every model
    size_t slotsNameless = 0; // references that name no mesh at all
    size_t slotsOwn = 0;
    size_t slotsCrossPack = 0;
    size_t slotsByName = 0;     // the chunk is dead, the mesh of that name in the own pack took the slot
    size_t slotsMissing = 0;    // the chunk is in no pack of the installation
    size_t paletteVariants = 0; // one mesh record used with two different bone palettes

    size_t clips = 0; // animation references of every model
    size_t clipsOwn = 0;
    size_t clipsCrossPack = 0;
    size_t clipsMissing = 0;

    size_t textureSlots = 0;
    size_t textureNameless = 0;
    size_t textureOwn = 0;
    size_t textureCrossPack = 0;
    size_t textureByName = 0;
    size_t textureMissing = 0;

    size_t meshMaterials = 0;
    size_t meshMaterialsOwn = 0;
    size_t meshMaterialsCrossPack = 0;
    size_t meshMaterialsByName = 0;
    size_t meshMaterialsMissing = 0;

    // a reference the name rule answered names a chunk no pack of the
    // installation holds, and the record it took is one of the own pack
    // carrying the very name the reference stored
    const auto checkByName = [&index](const container::Pack& pack, const std::string& storedChunk,
                                      const std::string& chunk, const std::string& storedName,
                                      const std::string& recordName) {
        INFO(storedChunk << " -> " << chunk);
        CHECK(index.file(storedChunk) == nullptr);
        CHECK(pack.findRecord(storedChunk) == nullptr);
        CHECK(pack.findRecord(chunk) != nullptr);
        CHECK(recordName == storedName);
    };

    project::PackCache packs;
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<std::shared_ptr<const container::Pack>> pack = packs.open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);

        // one source per pack: it holds every pack it opened, so only the packs
        // this one reaches into have to stay in memory
        const project::InstallationPacks source(index, packs);
        const geometry::GeometryLoader loader(**pack, &source);
        std::map<std::string, std::shared_ptr<const geometry::Mesh>> firstMesh;

        for (const container::AssetRecord* record : loader.models()) {
            INFO(record->chunk);
            Result<geometry::Model> model = loader.loadModel(record->chunk);
            INFO((model ? std::string() : model.error().message));
            REQUIRE(model);

            for (const geometry::ModelMesh& slot : model->meshes) {
                ++slots;
                if (slot.chunk.empty()) {
                    ++slotsNameless;
                    continue;
                }
                if (!slot.mesh) {
                    CHECK(slot.storedChunk.empty());
                    ++slotsMissing;
                    continue;
                }
                if (!slot.storedChunk.empty()) {
                    ++slotsByName;
                    checkByName(**pack, slot.storedChunk, slot.chunk, slot.name, slot.mesh->name);
                    continue;
                }
                (((*pack)->findRecord(slot.chunk) != nullptr) ? slotsOwn : slotsCrossPack) += 1;
                const auto known = firstMesh.emplace(slot.chunk, slot.mesh);
                paletteVariants += !known.second && known.first->second != slot.mesh ? 1 : 0;
            }

            for (const std::string& chunk : model->animations) {
                ++clips;
                INFO(chunk);
                Result<geometry::Animation> clip = loader.loadAnimation(chunk);
                if (!clip) {
                    ++clipsMissing;
                    continue;
                }
                (((*pack)->findRecord(chunk) != nullptr) ? clipsOwn : clipsCrossPack) += 1;
            }
        }

        for (const container::AssetRecord* record : loader.materials()) {
            INFO(record->chunk);
            Result<geometry::Material> material = loader.loadMaterial(record->chunk);
            INFO((material ? std::string() : material.error().message));
            REQUIRE(material);
            for (const geometry::TextureSlot& slot : material->textures) {
                ++textureSlots;
                if (slot.chunk.empty()) {
                    ++textureNameless;
                    continue;
                }
                if (!slot.resolved) {
                    CHECK(slot.storedChunk.empty());
                    ++textureMissing;
                    continue;
                }
                if (!slot.storedChunk.empty()) {
                    ++textureByName;
                    const container::AssetRecord* texture = (*pack)->findRecord(slot.chunk);
                    checkByName(**pack, slot.storedChunk, slot.chunk, slot.name,
                                texture ? texture->name : std::string());
                    continue;
                }
                (((*pack)->findRecord(slot.chunk) != nullptr) ? textureOwn : textureCrossPack) += 1;
            }
        }

        for (const container::AssetRecord* record : loader.meshes()) {
            INFO(record->chunk);
            Result<std::shared_ptr<const geometry::Mesh>> mesh = loader.mesh(record->chunk);
            REQUIRE(mesh);
            const std::string chunk = (*mesh)->materialChunk;
            if (chunk.empty()) {
                continue;
            }
            ++meshMaterials;
            INFO(chunk);
            Result<std::shared_ptr<const geometry::Material>> material = loader.material(chunk);
            if (!material) {
                CHECK((*mesh)->storedMaterialChunk.empty());
                ++meshMaterialsMissing;
                continue;
            }
            if (!(*mesh)->storedMaterialChunk.empty()) {
                ++meshMaterialsByName;
                checkByName(**pack, (*mesh)->storedMaterialChunk, chunk, (*mesh)->materialName, (*material)->name);
                continue;
            }
            (((*pack)->findRecord(chunk) != nullptr) ? meshMaterialsOwn : meshMaterialsCrossPack) += 1;
        }
    }

    // the references a pack cannot answer itself split in three: the shared
    // packs hold most of them; of the rest, which name a record the installation
    // does not ship, some find the record of the same name in their own pack
    // (the name rule of 11.13), and the others stay empty. Before the rule the
    // dead references were 673 / 86 / 220 / 1 357, the sums below
    CHECK(slots == 26603);
    CHECK(slotsNameless == 6);
    CHECK(slotsOwn == 25655);
    CHECK(slotsCrossPack == 269);
    CHECK(slotsByName == 9);
    CHECK(slotsMissing == 664);
    CHECK(slotsByName + slotsMissing == 673);
    CHECK(slotsOwn + slotsCrossPack + slotsNameless + slotsByName + slotsMissing == slots);
    // one mesh record does get two different bone palettes, which is why the
    // palette lives in a copy of the mesh rather than in the shared record
    CHECK(paletteVariants == 258);

    // no clip reference has a record of its name in its own pack: the rule
    // does not reach the animations, and the 86 stay as they were
    CHECK(clips == 542);
    CHECK(clipsOwn == 427);
    CHECK(clipsCrossPack == 29);
    CHECK(clipsMissing == 86);

    CHECK(textureSlots == 8661);
    CHECK(textureNameless == 1); // the one slot that carries a name and no chunk
    CHECK(textureOwn == 7031);
    CHECK(textureCrossPack == 1409);
    CHECK(textureByName == 12);
    CHECK(textureMissing == 208);
    CHECK(textureByName + textureMissing == 220);

    CHECK(meshMaterials == 13700);
    CHECK(meshMaterialsOwn == 10902);
    CHECK(meshMaterialsCrossPack == 1441);
    CHECK(meshMaterialsByName == 820);
    CHECK(meshMaterialsMissing == 537);
    CHECK(meshMaterialsByName + meshMaterialsMissing == 1357);

    // shared content is copied into several packs, so a chunk alone is not a
    // key of the installation: the first file by path is the pick. The copies
    // agree, which is what makes any of them a usable answer: a chunk stored
    // twice carries the same record name and the same class.
    size_t differentName = 0;
    size_t differentGeometryName = 0;
    size_t differentClass = 0;
    std::unordered_map<std::string, const project::AssetEntry*> byChunk;
    for (const project::AssetEntry& entry : catalog->assets()) {
        // the same records the chunk index leaves out: those of the
        // namespaces, and the campaign records whose key is a field path
        if (entry.chunk.empty() || entry.kind == AssetKind::Template || entry.kind == AssetKind::Effect ||
            entry.kind == AssetKind::Action || entry.kind == AssetKind::Editor || entry.kind == AssetKind::Script) {
            continue;
        }
        const auto known = byChunk.emplace(entry.chunk, &entry);
        if (known.second) {
            continue;
        }
        differentClass += known.first->second->flag != entry.flag ? 1 : 0;
        if (known.first->second->name == entry.name) {
            continue;
        }
        ++differentName;
        differentGeometryName += geometryKind(entry.kind) ? 1 : 0;
    }
    CHECK(differentClass == 0);
    // the copies that do differ are all spoken lines renamed between the
    // localised voice packs; no mesh, material, clip or texture is among them
    CHECK(differentName == 92);
    CHECK(differentGeometryName == 0);
    CHECK(index.chunkCount() == byChunk.size()); // the index covers every one of them
    CHECK(index.ambiguousCount() == 8790);
}
