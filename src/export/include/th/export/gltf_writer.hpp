#pragma once

#include <th/core/result.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace th::exporter {

/// One picture the document points at. Materials name it by index, so two
/// slots holding the same chunk share one file inside a document.
struct GltfTexture
{
    std::string chunk; // record the picture came from, empty for a loose file
    std::string name;  // stem of the file written beside the document
    std::shared_ptr<const image::Image> image;
};

/// How the alpha of a material is meant to be read. The material records of
/// the game carry no established transparency flag, so a writer that cannot
/// tell says Opaque and leaves a warning rather than guessing.
enum class GltfAlphaMode
{
    Opaque,
    Mask,
    Blend
};

/// A material reduced to what glTF carries: a base colour map, a normal map
/// and how the alpha is read. The game shades with numbers whose meaning is
/// not established, so nothing else of the record reaches the document.
struct GltfMaterial
{
    std::string name;
    int baseColorTexture = -1; // index into GltfScene::textures, -1 for none
    int normalTexture = -1;
    GltfAlphaMode alphaMode = GltfAlphaMode::Opaque;
    f32 alphaCutoff = 0.5f; // only written for Mask
    bool doubleSided = true;
};

/// One mesh slot of a model, ready to be written.
struct GltfPart
{
    std::string name;
    /// Geometry in game space: Y up, +Z forward, right handed, triangles wound
    /// clockwise seen from outside. A slot that rides a bone palette is put
    /// here already posed, so the writer never looks at a skeleton.
    geometry::Mesh mesh;
    int material = -1; // index into GltfScene::materials, -1 for none
};

/// Everything a glTF 2.0 document needs for one model: mesh slots with their
/// materials and pictures. The skeleton and the clips ride along for the task
/// that turns them into a skin and into samplers; the writer ignores them.
struct GltfScene
{
    std::string name;
    std::vector<GltfPart> parts;
    std::vector<GltfMaterial> materials;
    std::vector<GltfTexture> textures;
    geometry::Skeleton skeleton;
    std::vector<geometry::Animation> animations;
};

struct GltfOptions
{
    bool binary = false; // .glb instead of .gltf + .bin
    /// Pictures inside the document (a data URI in a .gltf, a buffer view in a
    /// .glb) instead of files beside it.
    bool embedTextures = false;
    bool overwrite = true; // a file left in place becomes a warning
    /// Stem the .bin is named after; the stem of the output path when left
    /// empty. A picture file is named after its own record instead, so the
    /// models of one folder share one copy of a picture they all use, and a
    /// picture file already there is left as it is.
    std::string baseName;
};

struct GltfOutput
{
    std::vector<std::filesystem::path> files;
    std::vector<std::string> warnings;
    u64 bytes = 0;
};

/// Writes `scene` as glTF 2.0 to `outputPath` (.gltf beside its .bin, or one
/// .glb).
///
/// Coordinates need no turning: game space is Y up, +Z forward, right handed,
/// and a model faces +Z, which is exactly what glTF asks of an asset, so
/// positions and normals go out as they lie (measured on the models of the
/// game, front and back told apart by rendering both ways). The v of a texture
/// coordinate is stored with the origin at the top left, the convention glTF
/// reads as well, and is written as it lies too.
///
/// What does change is the winding: the records wind triangles clockwise seen
/// from outside, which is why the renderer draws them with a clockwise front
/// face, and glTF reads counter clockwise as the front. Every triangle is
/// therefore written back to front. Normals are normalised on the way out.
[[nodiscard]] Result<GltfOutput> writeGltf(const GltfScene& scene, const std::filesystem::path& outputPath,
                                           const GltfOptions& options = {});

} // namespace th::exporter
