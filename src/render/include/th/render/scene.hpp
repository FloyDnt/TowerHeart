#pragma once

#include <th/core/types.hpp>
#include <th/geometry/material_class.hpp>
#include <th/render/gpu_resources.hpp>
#include <th/render/point_lights.hpp>

#include <glm/glm.hpp>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace th::render {

/// Textures of a terrain draw beyond the tile atlas, which rides in the
/// diffuse slot: the per cell data plane (palette index, flags, side weights
/// as raw bytes, read with texelFetch) and the four side textures that paint
/// cliff faces. The sixteen tiles of a map share one of these.
struct TerrainMaps
{
    GpuTexture cells;
    std::array<GpuTexture, 4> sides;
    /// World units one atlas tile repeat covers on the ground.
    float tileSpan = 4.0f;
    /// World units one side texture repeat covers on a cliff face.
    float sideSpan = 8.0f;
};

/// Material as the renderer sees it: the diffuse map of the material record
/// plus a few switches. Texture pointers are shared between draw items. An
/// empty diffuse slot draws against a neutral grey the renderer keeps; `color`
/// is a linear tint on top of the map.
struct DrawMaterial
{
    std::shared_ptr<GpuTexture> diffuse;
    /// Set on the terrain tiles of a map: the fragment stage then picks its
    /// colour per cell out of the atlas in `diffuse` and the maps here instead
    /// of sampling `diffuse` by the vertex uv.
    std::shared_ptr<TerrainMaps> terrain;
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    /// The other maps of a material record, null when its class has no such
    /// slot or no pack holds the picture. The normal map is the two channel
    /// kind of the game, x in alpha and y in green; the mask carries the
    /// alpha in red and the scale of the highlight in green.
    std::shared_ptr<GpuTexture> normalMap;
    std::shared_ptr<GpuTexture> specularMap;
    std::shared_ptr<GpuTexture> mask;
    /// The alpha that is tested or blended is the red channel of `mask`, not
    /// the alpha of `diffuse` (the Metal, Relief and Overlord classes).
    bool alphaFromMask = false;
    /// Highlight of the record: exponent and multiplier, zero for none, and
    /// the colour of the highlight where no specular map tints it (white on
    /// the materials of the game; the water of a map takes the SpecColor of
    /// its environment preset).
    float specularPower = 0.0f;
    float specularStrength = 0.0f;
    glm::vec3 specularColor{1.0f, 1.0f, 1.0f};
    bool alphaTest = false;
    bool doubleSided = true;
    bool unlit = false;
    /// What the lit colour is multiplied by when the mesh of the item carries
    /// the colour element: the whole vertex colour, its red alone, or nothing,
    /// the way the vertex program of the class of the record reads it. A mesh
    /// without the element is drawn as if white.
    geometry::VertexColorUse vertexColor = geometry::VertexColorUse::Tint;
    /// The material has no colour map by its class (the flat fill of the
    /// game, the markers of a map): `color` is the whole of the surface and no
    /// stand-in picture is multiplied into it.
    bool flatColor = false;
    /// The alpha of the item is coverage, not a cutout: it is drawn after the
    /// opaque items and leaves the depth buffer alone. Items of one scene are
    /// not sorted against each other, so this is for the few surfaces that do
    /// not overlap (the water plane of a map).
    bool blend = false;
};

/// One thing to draw: a mesh with a transform and, for posed meshes, the bone
/// palette (see skinPalette). A palette already lands in game space, so the
/// transform of a posed item stays identity: no spaceToGame on top. A palette
/// of one entry on a mesh without bone columns rides that matrix whole (a
/// prop tied to a single bone).
struct DrawItem
{
    std::shared_ptr<GpuMesh> mesh;
    DrawMaterial material;
    glm::mat4 transform{1.0f};
    std::vector<glm::mat4> skinMatrices; // empty for static meshes
    /// Per instance transforms. When set, the item is one instanced draw of
    /// `instances->count()` copies and `transform` is the matrix applied
    /// before each of them, so a mesh keeps its own space change while the
    /// instance matrix places the copy in the world.
    std::shared_ptr<GpuInstances> instances;
    /// World box of everything the item draws, instances included. An item
    /// that carries one is left out of a frame its box misses entirely.
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    bool hasBounds = false;
    /// The mesh is a sheet of sprite quads (geometry::Mesh::isSpriteSheet):
    /// the anchor attribute is placed by the transform and the position is a
    /// corner offset laid out in the plane of the camera, so every quad faces
    /// the viewer the way the leaves of a tree do in the game.
    bool spriteSheet = false;
    u32 pickId = 0; // 0 = not pickable
    bool visible = true;
    bool selected = false;
    /// The renderer has logged that it skips the item, whose palette it cannot
    /// draw: once for as long as the item stands, not every frame and pass.
    mutable bool skipLogged = false;
};

/// Coloured line list (grid, skeleton, bounds, gizmos).
struct LineBatch
{
    std::vector<glm::vec3> points; // pairs
    std::vector<glm::vec4> colors; // per point
    glm::mat4 transform{1.0f};
    bool depthTest = true;
    bool visible = true;

    /// One segment in one colour.
    void addLine(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color);
    /// The segments of another batch in their colours; its transform and
    /// switches stay behind.
    void append(const LineBatch& other);
};

struct Light
{
    glm::vec3 direction{-0.4f, -1.0f, -0.3f};
    glm::vec3 color{1.0f, 0.97f, 0.9f};
    float intensity = 1.0f;
    glm::vec3 ambient{0.28f, 0.3f, 0.35f};
    /// Second directional light. The environment presets of the game light
    /// their maps with two of them (a key and a fill); a black colour, the
    /// default, adds nothing and keeps every other scene a one light one.
    glm::vec3 direction2{0.0f, -1.0f, 0.0f};
    glm::vec3 color2{0.0f, 0.0f, 0.0f};
};

/// Linear fog over the distance from the eye: shading fades to `color`
/// between `start` and `end` world units. Disabled by default; a map scene
/// turns it on from its environment preset. UI items (unlit materials) and
/// the debug view modes stay unfogged.
struct Fog
{
    glm::vec3 color{0.0f, 0.0f, 0.0f};
    float start = 0.0f;
    float end = 0.0f;
    bool enabled = false;
};

/// The sky of a map: the colour grid of its environment preset, five bands
/// from the horizon to the zenith by eight sectors of azimuth, drawn behind
/// everything as the colour of the view direction. Disabled, the frame keeps
/// the clear colour. The colours are the stored gamma bytes, like the
/// background: nothing encodes them on the way to the frame.
struct Sky
{
    static constexpr size_t kRows = 5;
    static constexpr size_t kColumns = 8;
    bool enabled = false;
    std::array<glm::vec3, kRows * kColumns> colors{};
    /// Degrees of azimuth (atan2(z, x)) column 0 is centred on; the columns
    /// go on at 45 degree steps.
    float azimuthOffset = 0.0f;

    [[nodiscard]] const glm::vec3& at(size_t row, size_t column) const { return colors[row * kColumns + column]; }
};

struct Scene
{
    std::vector<DrawItem> items;
    std::vector<LineBatch> lines;
    Light light;
    Sky sky;
    /// Point lights of a map; the terrain items take the kTerrainPointLights
    /// nearest to the eye each frame, the way the game lights its landscape.
    std::vector<ScenePointLight> pointLights;
    Fog fog;
    glm::vec4 background{0.12f, 0.13f, 0.16f, 1.0f};
    /// Display colour of the selection: the border around a selected item and,
    /// mixed into the shading, the tint on the item itself.
    glm::vec4 selectionColor{1.0f, 0.8f, 0.2f, 1.0f};
    /// Width of that border in pixels; zero leaves the tint alone.
    float selectionWidth = 3.0f;
    bool showGrid = true;
    float gridSize = 10.0f;

    void clear();
    /// The look a document starts from: the default light and fog, no sky and
    /// `clearColor` behind it. A map puts the look of its environment on top
    /// (applyEnvironmentLook()); a model keeps this one, so nothing of a map
    /// before it stays on screen.
    void resetLook(const glm::vec4& clearColor);
    [[nodiscard]] bool bounds(glm::vec3& outMin, glm::vec3& outMax) const;
};

/// Bytes the items of `scene` hold on the card: every mesh, instance batch,
/// texture and terrain map counted once, however many items share it, as
/// GpuMesh::bytes() and its kin give them.
[[nodiscard]] u64 videoBytesOf(const Scene& scene);

/// The six clip planes of a view projection matrix in world space, each as
/// (nx, ny, nz, d) with the inside on the positive side.
struct Frustum
{
    glm::vec4 planes[6];
};

/// Planes of the volume `viewProj` maps onto the clip cube, in the order
/// left, right, bottom, top, near, far. Normals point inwards and are
/// normalised, so plane . (p, 1) is the signed distance of a world point.
[[nodiscard]] Frustum frustumOf(const glm::mat4& viewProj);

/// Does the axis aligned box touch the frustum? A box that lies fully behind
/// one plane is out; anything else is in, which lets a few boxes near a corner
/// through. That is the cheap half of the test and the safe half: it rejects
/// nothing that could show.
[[nodiscard]] bool intersects(const Frustum& frustum, const glm::vec3& min, const glm::vec3& max);

/// Box of `min`..`max` carried through `transform`, as the axis aligned box of
/// the eight moved corners.
void transformBounds(const glm::mat4& transform, const glm::vec3& min, const glm::vec3& max, glm::vec3& outMin,
                     glm::vec3& outMax);

/// The same box as an oriented one: the centre and the three half axes after
/// the matrix. A box turned by an instance matrix keeps its shape here, where
/// transformBounds() grows it into the axis aligned box around the turned one.
[[nodiscard]] geometry::Obb transformedObb(const glm::mat4& transform, const glm::vec3& min, const glm::vec3& max);

/// The four bytes the pick pass writes for `id`, and the id read back out of
/// them. The pick target is RGBA8, so an id rides as its own bytes, low one
/// first, and every value of the range survives the trip.
[[nodiscard]] std::array<u8, 4> pickBytes(u32 id);
[[nodiscard]] u32 pickIdOf(const std::array<u8, 4>& bytes);

/// Bone palette for DrawItem::skinMatrices, mirroring the palette of
/// geometry::skinVertices: entry i is inverseBind[i] * world(bone named by
/// skin id i), identity for a bone the skeleton misses, and the world matrix
/// whole for a rigid palette that stores no matrices. The space change from
/// skin to game is baked into the inverse bind matrices. `worlds` is the
/// geometry::poseSkeleton result; empty when the mesh carries no palette.
[[nodiscard]] std::vector<glm::mat4> skinPalette(const geometry::Mesh& mesh, const geometry::Skeleton& skeleton,
                                                 const std::vector<Mat4>& worlds);

/// Builds the reference grid on the XZ plane (Y up) centred at the origin.
[[nodiscard]] LineBatch makeGrid(float extent, float step, const glm::vec4& color, const glm::vec4& axisColor);

/// Cells the reference grid of a Scene lays to each side of the origin: the
/// renderer spaces its lines by a tenth of Scene::gridSize, so the extent and
/// the step of that grid are one number.
inline constexpr float kGridCellsPerSide = 10.0f;

/// Cells gridStep() fits across the model it is chosen for.
inline constexpr float kGridCellsAcrossModel = 4.0f;

/// Step of the reference grid under a model spanning `span` game units on its
/// longest axis: the coarsest of one unit, a half and a tenth that still lays
/// kGridCellsAcrossModel cells across it. Whole unit squares say nothing under
/// a model narrower than one, and a tenth of a unit under a large one draws a
/// grid ten times smaller than the model, which reads as a plain floor tile.
/// A model without a size keeps the default step of one.
[[nodiscard]] float gridStep(float span);

/// Wire box helper.
[[nodiscard]] LineBatch makeBox(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color);

/// The twelve edges of an oriented box, corners spanned by the axes and the
/// half sizes around the centre. Meshes and models store their bounds this way.
[[nodiscard]] LineBatch makeObb(const geometry::Obb& box, const glm::vec4& color);

/// Wire skeleton of a pose: a segment from every bone to its parent plus a
/// cross of `jointSize` on every joint. The positions are the translation rows
/// of the poseSkeleton() world matrices, so the batch lands in game space
/// beside the meshes the palette of the same pose deforms. The batch comes back
/// without depth test: bones sit inside their mesh and would never show.
[[nodiscard]] LineBatch makeSkeleton(const geometry::Skeleton& skeleton, const std::vector<Mat4>& worlds,
                                     float jointSize, const glm::vec4& boneColor, const glm::vec4& jointColor);

/// Bone of a pose whose joint lands nearest to `point` on the screen, or -1
/// when none of them falls within `radius` of it. `viewProj` and `viewport`
/// (width and height in the pixels `point` is given in) turn a world position
/// into window coordinates, y downwards the way a widget reports the cursor;
/// a joint behind the camera is left out and a tie goes to the lower bone.
/// The scan is linear over the pose, a hundred or two of matrices, which is
/// what a mouse move can afford.
[[nodiscard]] int nearestJoint(const std::vector<Mat4>& worlds, const glm::mat4& viewProj, const glm::vec2& point,
                               const glm::vec2& viewport, float radius);

} // namespace th::render
