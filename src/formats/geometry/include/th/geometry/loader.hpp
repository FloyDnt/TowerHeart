#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/geometry/model.hpp>

#include <array>
#include <string>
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

/// Reads geometry assets out of a pack. One loader per open pack; results
/// are plain value types that the caller may cache.
class GeometryLoader
{
public:
    explicit GeometryLoader(const container::Pack& pack);

    [[nodiscard]] std::vector<const container::AssetRecord*> models() const;
    [[nodiscard]] std::vector<const container::AssetRecord*> meshes() const;
    [[nodiscard]] std::vector<const container::AssetRecord*> animations() const;
    [[nodiscard]] std::vector<const container::AssetRecord*> materials() const;

    [[nodiscard]] Result<Model> loadModel(const std::string& chunk) const;
    [[nodiscard]] Result<Mesh> loadMesh(const std::string& chunk) const;
    [[nodiscard]] Result<Skeleton> loadSkeleton(const std::string& modelChunk) const;
    [[nodiscard]] Result<Animation> loadAnimation(const std::string& chunk) const;
    [[nodiscard]] Result<Material> loadMaterial(const std::string& chunk) const;

private:
    [[nodiscard]] const container::AssetRecord* find(const std::string& chunk) const;

    const container::Pack& m_pack;
    std::vector<container::AssetRecord> m_records;
};

} // namespace th::geometry
