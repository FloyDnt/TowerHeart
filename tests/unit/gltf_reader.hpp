#pragma once

// A small glTF 2.0 reader for the tests: it parses a document the writer
// produced, checks the parts of the specification the writer touches and hands
// the geometry back as plain vectors. Nothing of the writer is reused, so a
// file that comes back is a file another reader could open. Shared by the
// model, skin and scene export tests.

#include <th/core/json.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace thtest {

struct GltfPrimitive
{
    std::vector<th::Vec3> positions;
    std::vector<th::Vec3> normals;
    std::vector<th::Vec2> uvs;
    std::vector<th::u32> indices;
    th::Vec3 min;
    th::Vec3 max;
    bool hasBounds = false;
    bool hasNormals = false;
    bool hasUvs = false;
    bool shortIndices = false; // the u16 form rather than u32
    int material = -1;
};

struct GltfMesh
{
    std::string name;
    std::vector<GltfPrimitive> primitives;
};

struct GltfNode
{
    std::string name;
    int mesh = -1;
    std::vector<int> children;
};

struct GltfMaterial
{
    std::string name;
    int baseColorTexture = -1; // index into GltfDocument::images, through the texture list
    int normalTexture = -1;
    std::string alphaMode = "OPAQUE";
    double alphaCutoff = 0.5;
    double metallic = -1;
    double roughness = -1;
    bool doubleSided = false;
};

struct GltfImage
{
    std::string name;
    std::string uri; // empty for a picture inside the buffer
    th::Bytes bytes; // the file itself, wherever it came from
    bool embedded = false;
};

struct GltfDocument
{
    th::json::Value json;
    th::Bytes buffer;
    bool binary = false; // read out of a .glb
    std::vector<GltfMesh> meshes;
    std::vector<GltfNode> nodes;
    std::vector<GltfMaterial> materials;
    std::vector<GltfImage> images;
    std::vector<int> sceneNodes;
    /// Every rule of the document that does not hold. Empty is the only good
    /// answer; a test prints them all rather than the first.
    std::vector<std::string> problems;

    [[nodiscard]] bool valid() const { return problems.empty(); }
    [[nodiscard]] size_t triangleCount() const;
    [[nodiscard]] std::string report() const;
    /// The node whose name matches, or -1.
    [[nodiscard]] int findNode(const std::string& name) const;
};

/// Reads `path` (a .gltf whose .bin lies beside it, or a .glb) and checks it.
/// A file it cannot parse at all comes back with one problem and nothing else.
[[nodiscard]] GltfDocument readGltf(const std::filesystem::path& path);

} // namespace thtest
