#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/image.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <vector>

namespace th::render {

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
    /// Rest pose palette; empty on a part the skeleton does not deform.
    std::vector<glm::mat4> skinMatrices;
    /// Draw transform of a part without a palette: the rotation out of the
    /// storage space of its mesh. A palette already lands in game space.
    glm::mat4 transform{1.0f};
    u32 vertexCount = 0;
    u32 triangleCount = 0;
    bool skinned = false;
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
    /// Box over the positions that are drawn, deformed by the rest pose. Not
    /// the box of the record: that one bounds the model with room to spare and
    /// leaves a framed model small in its frame.
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};

    [[nodiscard]] const geometry::Skeleton* skeleton() const;
    [[nodiscard]] size_t drawableParts() const;
    [[nodiscard]] u32 vertexCount() const;
    [[nodiscard]] u32 triangleCount() const;
    /// Distinct diffuse maps behind the drawable parts.
    [[nodiscard]] size_t textureCount() const;
};

/// Reads the model record `chunk` of `pack` with its meshes, materials,
/// diffuse maps and clips, poses the skeleton in its rest pose and prepares
/// the palette of every skinned part. `source` resolves what other packs hold
/// and may be null; a slot that stays unresolved becomes a part with a note
/// instead of an error. Fails when the record is not a model, or when no part
/// of it can be drawn.
[[nodiscard]] Result<ModelScene> loadModelScene(const container::Pack& pack, const std::string& chunk,
                                                const geometry::PackSource* source);

/// Uploads the drawable parts of `built` and appends them to `scene`, noting
/// on every part the item it became. Needs the OpenGL context to be current.
/// Parts sharing a texture chunk share one texture. Pick ids are the index of
/// the part plus one, so `pickId - 1` names the part; the caller drops the
/// items of a previous model first, or those ids collide.
[[nodiscard]] Status uploadModelScene(ModelScene& built, Scene& scene);

} // namespace th::render
