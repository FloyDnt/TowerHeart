#pragma once

// A small glTF 2.0 reader for the tests: it parses a document the writer
// produced, checks the parts of the specification the writer touches and hands
// the geometry back as plain vectors. Nothing of the writer is reused, so a
// file that comes back is a file another reader could open. Shared by the
// model, skin and scene export tests. The pose functions at the end evaluate
// a document the way a viewer does, column vectors and all, so that a written
// skin can be held against the skinning of the game.

#include <th/core/json.hpp>
#include <th/core/types.hpp>

#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace thtest {

struct GltfPrimitive
{
    std::vector<th::Vec3> positions;
    std::vector<th::Vec3> normals;
    std::vector<th::Vec2> uvs;
    std::vector<th::u32> indices;
    std::vector<std::array<th::u16, 4>> joints;  // JOINTS_0, one entry per vertex
    std::vector<std::array<th::f32, 4>> weights; // WEIGHTS_0
    std::vector<std::array<th::u8, 4>> colors;   // COLOR_0 as normalised bytes, red first; 255 for a VEC3 alpha
    /// Every attribute of the writer's own (its name starts with an
    /// underscore) by name: one float per vertex, the only form it may take.
    std::map<std::string, std::vector<th::f32>> toolAttributes;
    std::vector<th::u8> vertexAlpha; // _VERTEX_ALPHA back as the stored byte, the alpha a VEC3 COLOR_0 leaves out
    th::Vec3 min;
    th::Vec3 max;
    bool hasBounds = false;
    bool hasNormals = false;
    bool hasUvs = false;
    bool hasColors = false;
    size_t colorComponents = 0; // 3 or 4
    bool hasVertexAlpha = false;
    bool hasSkin = false;      // JOINTS_0 and WEIGHTS_0 present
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
    int skin = -1;
    std::vector<int> children;
    /// The local transform as the document spells it: translation, rotation
    /// and scale, or one matrix in column-major order.
    th::Vec3 translation;
    th::Quat rotation;
    th::Vec3 scale{1.0f, 1.0f, 1.0f};
    bool hasMatrix = false;
    std::array<double, 16> matrix{};
};

struct GltfSkin
{
    std::string name;
    std::vector<int> joints; // node indices
    /// One matrix per joint, the sixteen floats in the column-major order the
    /// accessor stores them; empty when the skin declares none.
    std::vector<std::array<th::f32, 16>> inverseBind;
    int skeleton = -1;
};

struct GltfSampler
{
    std::vector<th::f32> input;  // seconds
    std::vector<th::f32> output; // components * input.size() values for LINEAR and STEP
    size_t components = 0;       // 4 for a rotation, 3 for a translation or a scale
    std::string interpolation = "LINEAR";
};

struct GltfChannel
{
    int sampler = -1;
    int node = -1;
    std::string path; // translation | rotation | scale | weights
};

struct GltfAnimation
{
    std::string name;
    std::vector<GltfSampler> samplers;
    std::vector<GltfChannel> channels;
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
    std::vector<GltfSkin> skins;
    std::vector<GltfAnimation> animations;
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
    /// The animation whose name matches, or -1.
    [[nodiscard]] int findAnimation(const std::string& name) const;
    /// The parent of a node, -1 for a node no other node lists.
    [[nodiscard]] int parentOf(int node) const;
};

/// Reads `path` (a .gltf whose .bin lies beside it, or a .glb) and checks it.
/// A file it cannot parse at all comes back with one problem and nothing else.
[[nodiscard]] GltfDocument readGltf(const std::filesystem::path& path);

/// A 4x4 matrix in the form glTF reads: column vectors, column-major storage,
/// so that element (row, col) sits at col * 4 + row.
struct GltfMatrix
{
    std::array<double, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    [[nodiscard]] double& at(int row, int col) { return m[static_cast<size_t>(col * 4 + row)]; }
    [[nodiscard]] double at(int row, int col) const { return m[static_cast<size_t>(col * 4 + row)]; }
    /// This matrix applied after `other`: this * other.
    [[nodiscard]] GltfMatrix times(const GltfMatrix& other) const;
    [[nodiscard]] th::Vec3 apply(const th::Vec3& point) const;
    /// The same matrix in the row-vector form of the game: the transpose.
    [[nodiscard]] th::Mat4 transposed() const;
};

/// The global transform of every node at `seconds` into `animation` (-1 for
/// the plain rest pose), evaluated the way a viewer does: the local transform
/// is translation * rotation * scale, or the node matrix; a channel replaces
/// the property it targets with its sampled value, LINEAR interpolating the
/// two keys around the time (the rotation along the arc between the two keys
/// as written, no hemisphere fix of its own) and STEP holding the earlier one,
/// a time outside the keys holding the nearest; the global transform is the
/// parent's times the local.
[[nodiscard]] std::vector<GltfMatrix> globalTransforms(const GltfDocument& doc, int animation, double seconds);

/// The vertices of the mesh of `node` in world space: through the skin of the
/// node when it has one, every vertex the weighted sum over its joints of
/// inverse(global of the node) * global(joint) * inverseBind(joint) * p, as the
/// specification spells it; through the global transform of the node alone
/// otherwise. Every primitive of the mesh, in order.
[[nodiscard]] std::vector<th::Vec3> worldPositions(const GltfDocument& doc, int node,
                                                   const std::vector<GltfMatrix>& globals);

/// Do all neighbouring keys of a rotation sampler lie on one hemisphere
/// (dot product not negative)? That is what keeps an interpolating viewer on
/// the short arc.
[[nodiscard]] bool shortArcs(const GltfSampler& sampler);

} // namespace thtest
