#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>
#include <th/image/image.hpp>
#include <th/render/gpu_resources.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace th::render {

/// The maps and numbers of a material beyond its colour map, read off the
/// record through its shader class (geometry::materialClass): how it blends,
/// which of its pictures are the normal map, the mask and the colour of the
/// highlight, and the highlight itself.
struct MaterialLook
{
    geometry::BlendMode blendMode = geometry::BlendMode::Opaque;
    float blendValue = 1.0f; // field 41, the alpha multiplier
    /// The alpha the shader tests is the red of the mask (Metal, Relief, Overlord).
    bool alphaFromMask = false;
    /// The part is drawn alpha tested: the blend byte says so, or the alpha
    /// of its colour map is a coverage mask (image::isCutoutAlpha) on a class
    /// whose alpha is that of the colour map. The second half keeps the 25
    /// materials whose byte says opaque over a cut out map, the bush of the
    /// halfling set among them, cut out the way their map asks.
    bool cutout = false;
    float specularPower = 0.0f; // zero when the class has no highlight or the record states none
    float specularStrength = 0.0f;
    /// The programs of the class carry no light (Fill and the unlit Default):
    /// what the record names goes to the screen as it is.
    bool unlit = false;
    /// The class has no colour map at all and paints `color` over the whole
    /// surface (Fill); every other class leaves this false and `color` white.
    bool flatColor = false;
    glm::vec3 color{1.0f, 1.0f, 1.0f};
    /// How the vertex program of the class reads the colour element of a
    /// vertex: the whole colour on most classes, its red on the wind and
    /// tree classes, nothing on Fill and the unlit Default.
    geometry::VertexColorUse vertexColor = geometry::VertexColorUse::Tint;
    std::string normalMapChunk;
    std::shared_ptr<const image::Image> normalMap;
    std::string specularMapChunk;
    std::shared_ptr<const image::Image> specularMap;
    std::string maskChunk;
    std::shared_ptr<const image::Image> mask;
};

/// Pictures decoded once and shared between the models of one map: the
/// records name the same bark, stone and cloth over and over, and every
/// reading would cost a decode and its own copy in memory. Keyed by the pack
/// and the chunk, so a chunk two packs store under one name keeps both
/// readings. A slot that gave no picture is remembered too and not tried
/// again. For one thread at a time.
class PictureCache
{
public:
    /// The picture `chunk` of `pack` gave when it was asked for before (null
    /// when it gave none), or nothing when it never was.
    [[nodiscard]] std::optional<std::shared_ptr<const image::Image>> find(const container::Pack& pack,
                                                                          const std::string& chunk) const;
    void put(const container::Pack& pack, const std::string& chunk, std::shared_ptr<const image::Image> picture);

    [[nodiscard]] size_t size() const { return m_pictures.size(); }
    /// The packs a picture was read from (Pack::path()), each once in the order
    /// first met: what a document drew of which files.
    [[nodiscard]] const std::vector<std::filesystem::path>& files() const { return m_files; }

private:
    std::unordered_map<std::string, std::shared_ptr<const image::Image>> m_pictures;
    std::vector<std::filesystem::path> m_files;
};

/// What loadModelScene() reads beside the meshes and the materials. The
/// viewport wants everything; a map placing hundreds of models wants no clips
/// (its copies stand in their rest pose), the one loader of each pack so its
/// meshes and materials are parsed once, and the pictures shared.
struct ModelSceneOptions
{
    /// Read the clips the record names; off, the scene's `animations` stay
    /// empty.
    bool animations = true;
    /// The loader to read the pack through, built over the same pack and
    /// source; null makes one for the call.
    const geometry::GeometryLoader* loader = nullptr;
    /// Pictures shared with other calls; null decodes afresh.
    PictureCache* pictures = nullptr;
};

/// Uploads the pictures of parts once per chunk and fills the material of a
/// draw item from them; one per scene upload, so parts naming one picture
/// share one texture.
class MaterialUploader
{
public:
    void apply(DrawMaterial& material, const std::string& diffuseChunk,
               const std::shared_ptr<const image::Image>& diffuse, const MaterialLook& look);

private:
    std::shared_ptr<GpuTexture> textureOf(const std::string& chunk, const image::Image& image, bool srgb);

    std::unordered_map<std::string, std::shared_ptr<GpuTexture>> m_textures;
};

/// One mesh slot of a model record, read and made ready to draw. A slot whose
/// mesh no reachable pack holds keeps its place in the list with an empty
/// `mesh` and a note saying so: 816 chunks the records of the game name are
/// stored by no pack at all, which is data, not an error.
struct ModelPart
{
    std::string chunk;         // mesh chunk the slot names
    std::string name;          // mesh name, the slot name while the mesh is out of reach
    std::string materialChunk; // material of the slot, the one of the mesh when it names none
    std::string textureChunk;  // diffuse map of that material
    std::shared_ptr<const geometry::Mesh> mesh;
    /// Null leaves the part on the neutral grey the renderer keeps.
    std::shared_ptr<const image::Image> diffuse;
    /// The rest of the material: its blend mode, highlight and other maps.
    MaterialLook look;
    /// Rest pose palette; empty on a part the skeleton does not deform.
    std::vector<glm::mat4> skinMatrices;
    /// Draw transform of a part without a palette: the placement of its mesh,
    /// the world matrix of the local node the record hangs it on. A palette
    /// already lands in game space.
    glm::mat4 transform{1.0f};
    u32 vertexCount = 0;
    u32 triangleCount = 0;
    bool skinned = false;
    /// The mesh is a sheet of sprite quads around per vertex anchors (the
    /// leaves of a tree): drawn facing the camera, its quads expanded around
    /// the anchors instead of laid flat where the record stores them.
    bool spriteSheet = false;
    /// The part has geometry to draw. One that has none carries `note`.
    bool drawable = false;
    /// Why the part is not drawn: "missing" when no pack holds its mesh.
    std::string note;
    /// Item of the Scene the part was uploaded into, -1 while there is none.
    int item = -1;
    bool visible = true;
};

/// A model record read into everything a viewport, a thumbnail or a test needs
/// of it. Building one touches no OpenGL, so it may run on a worker thread;
/// uploadModelScene() then fills a Scene on the thread owning the context.
struct ModelScene
{
    geometry::Model model;
    /// Rest pose world matrices of the skeleton, empty without one.
    std::vector<Mat4> worlds;
    /// One entry per mesh slot of the record, in record order.
    std::vector<ModelPart> parts;
    /// Clips the model names, read in record order; empty without a skeleton,
    /// which is the only thing a clip could pose. A chunk no reachable pack
    /// holds is left out of the list. The application may append shared clips
    /// matched to the skeleton after the record's own, so the list can grow
    /// while the model stays open.
    std::vector<std::shared_ptr<const geometry::Animation>> animations;
    /// Box over the positions that are drawn, deformed by the rest pose, of
    /// the parts boxParts() names: a helper box stays out of it while the
    /// model draws anything else. Not the box of the record: that one bounds
    /// the model with room to spare and leaves a framed model small in its
    /// frame.
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};

    [[nodiscard]] const geometry::Skeleton* skeleton() const;
    [[nodiscard]] size_t drawableParts() const;
    [[nodiscard]] u32 vertexCount() const;
    [[nodiscard]] u32 triangleCount() const;
    /// Distinct diffuse maps behind the drawable parts.
    [[nodiscard]] size_t textureCount() const;
};

using geometry::isHelperBox;

/// Takes the helper boxes of `scene` out of what it draws (drawable off, so
/// nothing draws or picks them) where the model draws anything else; a model
/// of helper boxes alone keeps them, as its box does (boxParts).
void hideHelperBoxes(ModelScene& scene);

/// The parts the box of a model spans, by index: its drawable parts without
/// the helper boxes, or the helper boxes when the model draws nothing else.
/// The helper box of the throne of the tower lies at the origin of the piece,
/// 57 units from the throne it carries the volumes of; drawn, picked and
/// exported as any part, it is only kept out of the box.
[[nodiscard]] std::vector<size_t> boxParts(const std::vector<ModelPart>& parts);

/// Reads the model record `chunk` of `pack` with its meshes, materials,
/// diffuse maps and clips, poses the skeleton in its rest pose and prepares
/// the palette of every skinned part. `source` resolves what other packs hold
/// and may be null; a slot that stays unresolved becomes a part with a note
/// instead of an error. Fails when the record is not a model, or when no part
/// of it can be drawn.
[[nodiscard]] Result<ModelScene> loadModelScene(const container::Pack& pack, const std::string& chunk,
                                                const geometry::PackSource* source,
                                                const ModelSceneOptions& options = {});

/// Uploads the drawable parts of `built` and appends them to `scene`, noting
/// on every part the item it became. Needs the OpenGL context to be current.
/// Parts sharing a texture chunk share one texture. Pick ids are the index of
/// the part plus one, so `pickId - 1` names the part; the caller drops the
/// items of a previous model first, or those ids collide.
[[nodiscard]] Status uploadModelScene(ModelScene& built, Scene& scene);

/// Bytes the CPU side of a model holds in the memory of the process: the
/// meshes and the pictures of its parts, each once however many parts share
/// it. The record, the skeleton and the clips are left out.
[[nodiscard]] u64 privateBytesOf(const ModelScene& scene);

} // namespace th::render
