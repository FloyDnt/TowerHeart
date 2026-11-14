#pragma once

#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/geometry/model.hpp>
#include <th/image/image.hpp>

#include <array>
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
    std::string name;  // name the picture carries inside the document
    /// Stem of the file written beside the document, when it is not the chunk:
    /// a picture built here out of two records is named after both of them
    /// ("<colour>_cutout_<mask>"), so documents sharing an output folder agree
    /// on one file instead of each writing its own.
    std::string file;
    std::shared_ptr<const image::Image> image;
    /// The picture was built for this document rather than read from a record
    /// (the baked albedo of a map terrain), so a file of that name left by an
    /// earlier run is written over: what it holds follows from the options of
    /// the run, not from a chunk.
    bool derived = false;
};

/// How the alpha of a material is meant to be read: the blend byte of the
/// record (field 40) says it, 0x7f cutting out and 1 or 6 blending.
enum class GltfAlphaMode
{
    Opaque,
    Mask,
    Blend
};

/// A byte of the vertex colour that the program of a material reads as a
/// weight rather than as colour, and the attribute it goes out under.
struct GltfVertexWeight
{
    std::string attribute; // starts with an underscore: an attribute of the tool's own
    u8 byte = 0;           // 0 red, 1 green, 2 blue, 3 alpha
};

/// A material reduced to what glTF carries: a base colour map, a normal map,
/// the colour of the highlight and how the alpha is read. The highlight of
/// the game is an exponent and a multiplier, which the metallic roughness
/// model has no honest place for, so those numbers travel as extras.
struct GltfMaterial
{
    std::string name;
    int baseColorTexture = -1; // index into GltfScene::textures, -1 for none
    /// Colour the material carries of its own, written as baseColorFactor
    /// when it is not plain white: the flat fill of a Fill record, its alpha
    /// the blend value of a blended one.
    std::array<f32, 4> baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    /// The class of the record carries no light, written as
    /// KHR_materials_unlit.
    bool unlit = false;
    int normalTexture = -1;
    /// Colour of the highlight, written as the specular colour texture of
    /// KHR_materials_specular.
    int specularColorTexture = -1;
    GltfAlphaMode alphaMode = GltfAlphaMode::Opaque;
    f32 alphaCutoff = 0.5f; // only written for Mask
    bool doubleSided = true;
    /// The program of the class lets the alpha of the vertex colour through
    /// to the pixel, so COLOR_0 goes out with its alpha. Otherwise it goes
    /// out as red, green and blue, and a stored alpha other than 255 travels
    /// as _VERTEX_ALPHA, the byte over 255 as a float, which no viewer
    /// multiplies into the surface.
    bool vertexAlpha = false;
    /// The program multiplies the lit colour by the red byte alone, so COLOR_0
    /// carries the red as a grey: the green and the blue are no colour.
    bool vertexLight = false;
    /// The programs of the class read some of the colour of the vertex; where
    /// they read none, no COLOR_0 is written: its bytes have no name to go out
    /// under, and the alpha travels as it does for any other class.
    bool vertexColor = true;
    /// The bytes the program reads as weights, each written beside COLOR_0 as
    /// a float attribute of its own, the byte over 255. An alpha written so
    /// does not travel as _VERTEX_ALPHA as well.
    std::vector<GltfVertexWeight> vertexWeights;
    /// What the record says beyond glTF: the shader class and its type, how
    /// its program reads the vertex colour, the blend byte and every number by
    /// field id. Written as the extras of the material when not empty.
    json::Value extras;
};

/// One mesh slot of a model, ready to be written. A slot goes out one of
/// three ways:
///  * static: `joints` empty and `bone` -1, the mesh in game space under the
///    root node;
///  * skinned: `joints` names the bone behind every palette entry, the mesh
///    stays in the space the record stores it and the skin brings it into
///    game space, since the space change rides inside the bind matrices;
///  * rigid: `joints` empty and `bone` set, the mesh stored in the local
///    space of that bone and hung under its node, so it follows the bone.
struct GltfPart
{
    std::string name;
    /// Triangles wound clockwise seen from outside, as the records wind them.
    /// On a skinned slot the vertex bone indices select an entry of `joints`.
    /// A declared colour element goes out as COLOR_0, with or without its
    /// alpha and its green and blue as the material of the slot says, or not
    /// at all where its programs read no colour; a slot without a material
    /// keeps the bytes as stored and the alpha out of COLOR_0.
    geometry::Mesh mesh;
    int material = -1; // index into GltfScene::materials, -1 for none
    /// Palette of a skinned slot: entry i is the index of a bone of
    /// GltfScene::skeleton, in the order the vertex bone indices count. Empty
    /// on a slot without a skin.
    std::vector<int> joints;
    /// One matrix per palette entry as the mesh record stores it (row vectors,
    /// translation in the last row); an entry beyond the end stands for the
    /// identity.
    std::vector<Mat4> inverseBind;
    /// The bone a rigid slot hangs under, -1 for a slot under the root.
    int bone = -1;
    /// What the slot says beyond glTF, written when it is a non-empty object:
    /// as the extras of the mesh of a slot that stands on its own, of its
    /// primitive in a group. The leaf cards of a tree say there that the game
    /// turns them to its camera.
    json::Value extras;
};

/// Slots written once and placed by nodes: the parts listed here become the
/// primitives of one glTF mesh, and a copy of the group is then a single node
/// carrying that mesh. What a map scene needs - a model stands on it hundreds
/// of times - and what keeps the node count down to one per copy.
struct GltfGroup
{
    std::string name;
    std::vector<int> parts; // indices into GltfScene::parts
};

/// One node of a scene beside the slots: a copy of a group, or, with `group`
/// left at -1, an empty node that only marks a place. `parent` is an earlier
/// entry of GltfScene::instances, -1 hanging the node under the root.
struct GltfInstance
{
    std::string name;
    /// The transform in the row-vector form of the project (translation in
    /// the last row); the document holds its transpose, which is the same
    /// sixteen floats.
    Mat4 transform;
    int group = -1;
    int parent = -1;
};

/// Everything a glTF 2.0 document needs for one model: mesh slots with their
/// materials and pictures, the skeleton the skins and the rigid slots refer
/// to, and the clips that become animations. Tracks are matched to bones by
/// name, the way the game does it; a track naming no bone is left out.
///
/// A scene of several models - a map - fills `groups` and `instances` as well:
/// a part named by a group is written as a primitive of the mesh of that group
/// instead of becoming a node of its own, and every instance is a node over
/// it. Groups and skins are not mixed: an instanced part carries no palette.
struct GltfScene
{
    std::string name;
    std::vector<GltfPart> parts;
    std::vector<GltfMaterial> materials;
    std::vector<GltfTexture> textures;
    geometry::Skeleton skeleton;
    std::vector<geometry::Animation> animations;
    std::vector<GltfGroup> groups;
    std::vector<GltfInstance> instances;
    /// What the document says beyond glTF as a whole (a map: the state its
    /// structure pieces go out in); written as the extras of the document when
    /// not empty.
    json::Value extras;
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
///
/// Matrices are stored for row vectors (translation in the last row) and glTF
/// reads column vectors: the two are transposes, and a row-major array of the
/// one is byte for byte the column-major array of the other, so the sixteen
/// floats of a bind matrix go out as they lie. Every bone becomes a node whose
/// translation and rotation are taken apart from its rest matrix; a rest
/// matrix that is not a pure rotation keeps its scale and earns a warning.
/// A clip becomes one animation: rotation keys on the frame grid of the record
/// fps, neighbours turned onto one hemisphere so that an interpolating viewer
/// takes the short arc, position keys at their own times, both linear.
///
/// An attribute of the tool's own, its name starting with an underscore, is
/// written as one float per vertex, never as an integer: a reader makes an
/// integer attribute of an integer accessor it does not know, and may refuse
/// the file over it.
[[nodiscard]] Result<GltfOutput> writeGltf(const GltfScene& scene, const std::filesystem::path& outputPath,
                                           const GltfOptions& options = {});

} // namespace th::exporter
