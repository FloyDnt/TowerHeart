#pragma once

#include <th/core/result.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace th::exporter {

/// Everything a glTF 2.0 document needs for one model: meshes with
/// materials, the skeleton as a skin, animations as samplers.
struct GltfScene
{
    std::string name;
    std::vector<geometry::Mesh> meshes;
    std::vector<geometry::Material> materials;
    geometry::Skeleton skeleton; // empty for static props
    std::vector<geometry::Animation> animations;
    std::vector<image::Image> textures; // referenced by material texture chunks
};

struct GltfOptions
{
    bool binary = false;        // .glb instead of .gltf + .bin
    bool embedTextures = false; // data URIs / GLB buffers instead of side files
    bool yUp = true;            // glTF is Y up, +Z toward the viewer (right handed)
};

/// Writes `scene` as glTF 2.0 next to `outputPath`. Coordinate conversion:
/// game space is Y up / +Z forward right handed, which maps onto glTF with a
/// 180 degree turn around Y (so models face the glTF viewer). Triangle winding
/// is flipped to counter clockwise.
[[nodiscard]] Result<std::vector<std::filesystem::path>>
writeGltf(const GltfScene& scene, const std::filesystem::path& outputPath, const GltfOptions& options = {});

} // namespace th::exporter
