#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/geometry/model.hpp>

#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace th::geometry {

/// Record class flags of the main asset list that this module understands.
namespace recordClass {
inline constexpr std::array<u8, 4> kMesh{53, 0, 65, 0};
inline constexpr std::array<u8, 4> kModel{75, 0, 65, 0};
inline constexpr std::array<u8, 4> kAnimation{5, 0, 65, 0};
inline constexpr std::array<u8, 4> kTexture{61, 0, 65, 0};
inline constexpr std::array<u8, 4> kCubeMap{153, 0, 65, 0};
/// Materials: (shaderClass, 6, 65, 0)
[[nodiscard]] inline bool isMaterial(const std::array<u8, 4>& flag)
{
    return flag[1] == 6 && flag[2] == 65 && flag[3] == 0;
}
/// The record classes a texture slot of a material names.
[[nodiscard]] inline bool isTexture(const std::array<u8, 4>& flag)
{
    return flag == kTexture || flag == kCubeMap;
}
} // namespace recordClass

/// The packs of the installation seen from a single chunk. Models name meshes,
/// materials and clips that live in shared packs, so a loader hands every chunk
/// its own pack does not hold to a source of the layer that knows the whole
/// installation.
class PackSource
{
public:
    PackSource() = default;
    PackSource(const PackSource&) = delete;
    PackSource& operator=(const PackSource&) = delete;
    virtual ~PackSource() = default;

    /// The pack whose main asset list holds `chunk`, or null when none does.
    /// The pack has to stay open at least as long as the loader asking for it.
    [[nodiscard]] virtual const container::Pack* packFor(const std::string& chunk) const = 0;
};

/// What becomes of a reference whose chunk no pack of the installation holds.
/// The game ships 2 336 of them: a copy of a namespace kept the numbering of
/// the original while records were cut, and materials moved to another
/// namespace kept their display name.
enum class DanglingReference
{
    LeaveEmpty,  // the slot stays empty and the stored chunk is kept
    MatchByName, // the one record of the wanted class in the own pack that carries the stored name takes the slot
};

/// Reads geometry assets out of a pack. One loader per open pack; a chunk the
/// pack does not hold is looked up through the pack source when one is given,
/// and stays unresolved when none is. Parsed meshes and materials are kept for
/// the life of the loader, so a record read by several models is read once.
///
/// A reference that neither the pack nor the source answers may fall back to
/// the display name it stores (DanglingReference::MatchByName): exactly one
/// record of the wanted class in the own pack with that name takes it, and a
/// mesh only when it fits the bone palette of the slot. The fallback needs a
/// source, since only then "no pack holds the chunk" is known rather than
/// assumed; a chunk any pack does hold is never touched.
class GeometryLoader
{
public:
    explicit GeometryLoader(const container::Pack& pack, const PackSource* source = nullptr,
                            DanglingReference dangling = DanglingReference::MatchByName);
    ~GeometryLoader();

    [[nodiscard]] std::vector<const container::AssetRecord*> models() const;
    [[nodiscard]] std::vector<const container::AssetRecord*> meshes() const;
    [[nodiscard]] std::vector<const container::AssetRecord*> animations() const;
    [[nodiscard]] std::vector<const container::AssetRecord*> materials() const;

    [[nodiscard]] Result<Model> loadModel(const std::string& chunk) const;
    [[nodiscard]] Result<Mesh> loadMesh(const std::string& chunk) const;
    [[nodiscard]] Result<Skeleton> loadSkeleton(const std::string& modelChunk) const;
    [[nodiscard]] Result<Animation> loadAnimation(const std::string& chunk) const;
    [[nodiscard]] Result<Material> loadMaterial(const std::string& chunk) const;

    /// The mesh of a chunk with the bone palette of one model slot applied, or
    /// the record as stored when `skinIds` is empty. The same chunk and palette
    /// always give the same pointer.
    [[nodiscard]] Result<std::shared_ptr<const Mesh>> mesh(const std::string& chunk,
                                                           const std::vector<i32>& skinIds = {}) const;
    /// The material of a chunk, texture slots already resolved.
    [[nodiscard]] Result<std::shared_ptr<const Material>> material(const std::string& chunk) const;

private:
    /// A record together with the pack holding it: the loader's own pack, or
    /// one the source named.
    struct Located
    {
        const container::Pack* pack = nullptr;
        const container::AssetRecord* record = nullptr;

        [[nodiscard]] explicit operator bool() const { return record != nullptr; }
    };

    [[nodiscard]] Located locate(const std::string& chunk) const;

    using ClassCheck = bool (*)(const std::array<u8, 4>&);
    /// The fallback of a dangling reference made by a record of `owner`:
    /// `chunk` is in no pack and exactly one record of the owner's pack passing
    /// `wanted` carries `name`. Only the loader's own pack is indexed by name,
    /// so a reference made from a record of another pack is left to the loader
    /// of that pack. Empty whenever the chunk does resolve, so a reference the
    /// chunk answers never changes.
    [[nodiscard]] Located matchByName(const Located& owner, const std::string& chunk, const std::string& name,
                                      ClassCheck wanted) const;

    [[nodiscard]] Result<std::shared_ptr<const Mesh>> meshOf(const Located& located, const std::string& chunk,
                                                             const std::vector<i32>& skinIds) const;
    [[nodiscard]] Result<std::shared_ptr<const Material>> materialOf(const Located& located,
                                                                     const std::string& chunk) const;

    /// One mesh record: the mesh as stored plus one copy per bone palette a
    /// model put on it. Nearly every mesh of the game is used with one palette.
    struct MeshEntry
    {
        std::shared_ptr<const Mesh> parsed;
        std::vector<std::shared_ptr<const Mesh>> palettes;
    };

    [[nodiscard]] std::shared_ptr<const Mesh> cachedMesh(const std::string& chunk) const;
    [[nodiscard]] std::shared_ptr<const Mesh> publishMesh(const std::string& chunk,
                                                          std::shared_ptr<const Mesh> parsed) const;
    [[nodiscard]] std::shared_ptr<const Mesh> cachedPalette(const std::string& chunk,
                                                            const std::vector<i32>& skinIds) const;
    [[nodiscard]] std::shared_ptr<const Mesh> publishPalette(const std::string& chunk,
                                                             std::shared_ptr<const Mesh> variant) const;
    [[nodiscard]] std::shared_ptr<const Material> cachedMaterial(const std::string& chunk) const;
    [[nodiscard]] std::shared_ptr<const Material> publishMaterial(const std::string& chunk,
                                                                  std::shared_ptr<const Material> parsed) const;

    /// Parsed records behind their own mutex, the way Pack keeps its record
    /// cache: loading is const and several threads may race the first access to
    /// the same chunk. A record is parsed outside the lock so that the source is
    /// never called with the lock held; the copy that reaches the map first is
    /// the one every caller gets.
    struct Cache
    {
        std::mutex mutex;
        std::unordered_map<std::string, MeshEntry> meshes;
        std::unordered_map<std::string, std::shared_ptr<const Material>> materials;
    };

    const container::Pack& m_pack;
    const PackSource* m_source = nullptr;
    DanglingReference m_dangling = DanglingReference::MatchByName;
    /// The main list of the own pack, the copy the pack keeps for its life.
    const std::vector<container::AssetRecord>& m_records;
    /// Display name -> records of the own pack carrying it; the name fallback
    /// reads it, and it points into m_records, which never changes.
    std::unordered_map<std::string, std::vector<const container::AssetRecord*>> m_byName;
    std::unique_ptr<Cache> m_cache = std::make_unique<Cache>();
};

} // namespace th::geometry
