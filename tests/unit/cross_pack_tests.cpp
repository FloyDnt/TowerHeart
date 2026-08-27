#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/geometry/loader.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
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

/// Pack source over the whole installation: the chunk index names the packs
/// holding a chunk and the pack cache reads them. A pack handed out stays open
/// for the life of the source, since the loader keeps the bare pointer.
class InstallationPacks final : public geometry::PackSource
{
public:
    InstallationPacks(const project::ChunkIndex& index, project::PackCache& cache) : m_index(index), m_cache(cache) {}

    [[nodiscard]] const container::Pack* packFor(const std::string& chunk) const override
    {
        // the files of a chunk come sorted, so the pick is the same on every run
        for (const std::filesystem::path* file : m_index.filesOf(chunk)) {
            const std::shared_ptr<const container::Pack> pack = open(*file);
            if (pack && pack->findRecord(chunk)) {
                return pack.get();
            }
        }
        return nullptr;
    }

private:
    [[nodiscard]] std::shared_ptr<const container::Pack> open(const std::filesystem::path& file) const
    {
        const std::string key = file::toUtf8(file);
        const std::lock_guard lock(m_mutex);
        const auto known = m_open.find(key);
        if (known != m_open.end()) {
            return known->second;
        }
        Result<std::shared_ptr<const container::Pack>> pack = m_cache.open(file);
        return m_open.emplace(key, pack ? *pack : nullptr).first->second;
    }

    const project::ChunkIndex& m_index;
    project::PackCache& m_cache;
    mutable std::mutex m_mutex;
    mutable std::unordered_map<std::string, std::shared_ptr<const container::Pack>> m_open;
};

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
    size_t textureMissing = 0;

    size_t meshMaterials = 0;
    size_t meshMaterialsOwn = 0;
    size_t meshMaterialsCrossPack = 0;
    size_t meshMaterialsMissing = 0;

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
        const InstallationPacks source(index, packs);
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
                    ++slotsMissing;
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
                    ++textureMissing;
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
                ++meshMaterialsMissing;
                continue;
            }
            (((*pack)->findRecord(chunk) != nullptr) ? meshMaterialsOwn : meshMaterialsCrossPack) += 1;
        }
    }

    // the references a pack cannot answer itself split in two: the shared packs
    // hold most of them, the rest name a record the installation does not ship
    CHECK(slots == 26603);
    CHECK(slotsNameless == 6);
    CHECK(slotsOwn == 25655);
    CHECK(slotsCrossPack == 269);
    CHECK(slotsMissing == 673);
    CHECK(slotsOwn + slotsCrossPack + slotsNameless + slotsMissing == slots);
    // one mesh record does get two different bone palettes, which is why the
    // palette lives in a copy of the mesh rather than in the shared record
    CHECK(paletteVariants == 258);

    CHECK(clips == 542);
    CHECK(clipsOwn == 427);
    CHECK(clipsCrossPack == 29);
    CHECK(clipsMissing == 86);

    CHECK(textureSlots == 8661);
    CHECK(textureNameless == 1); // the one slot that carries a name and no chunk
    CHECK(textureOwn == 7031);
    CHECK(textureCrossPack == 1409);
    CHECK(textureMissing == 220);

    CHECK(meshMaterials == 13700);
    CHECK(meshMaterialsOwn == 10902);
    CHECK(meshMaterialsCrossPack == 1441);
    CHECK(meshMaterialsMissing == 1357);

    // shared content is copied into several packs, so a chunk alone is not a
    // key of the installation: the first file by path is the pick. The copies
    // agree, which is what makes any of them a usable answer: a chunk stored
    // twice carries the same record name and the same class.
    size_t differentName = 0;
    size_t differentGeometryName = 0;
    size_t differentClass = 0;
    std::unordered_map<std::string, const project::AssetEntry*> byChunk;
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (entry.chunk.empty() || entry.kind == AssetKind::Template || entry.kind == AssetKind::Effect ||
            entry.kind == AssetKind::Action || entry.kind == AssetKind::Editor) {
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
