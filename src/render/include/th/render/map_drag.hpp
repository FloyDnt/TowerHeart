#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>

#include <glm/glm.hpp>

#include <optional>

// Moving an entity of a map with the pointer: the ray through a pixel, where
// it meets the ground, and the position a drag gives the entity. Arithmetic
// alone, so the viewport and the tests run the same code.
namespace th::render {

/// A half line in game space; `direction` has unit length.
struct Ray
{
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
};

/// The ray through `pixel` (logical pixels from the top left corner) of a
/// viewport of `size` that sees the world through `viewProj`. It starts on the
/// near plane, so a view without perspective gets the right origin too.
[[nodiscard]] Ray pixelRay(const glm::mat4& viewProj, const glm::vec2& pixel, const glm::vec2& size);

/// Where `point` lands on a viewport of `size`, in the pixels pixelRay()
/// takes; none when the point lies behind the eye.
[[nodiscard]] std::optional<glm::vec2> projectToPixel(const glm::mat4& viewProj, const glm::vec3& point,
                                                      const glm::vec2& size);

/// Step of the walk along a ray over the height field: a quarter of a cell,
/// fine enough that no ridge of the game's grids (one height per unit) is
/// stepped over between two samples.
inline constexpr f32 kTerrainRayStep = 0.25f;

/// Farthest a ray is followed, in world units: the diagonal of the largest
/// grid of the game (512 x 512) with room to spare.
inline constexpr f32 kRayReach = 2000.0f;

/// The first point where `ray` comes down onto the ground of `terrain`
/// (groundHeight(), the surface entities stand on) within `reach`; none when
/// it passes over the grid, or starts under the ground.
[[nodiscard]] std::optional<glm::vec3> rayTerrain(const map::Terrain& terrain, const Ray& ray, f32 reach = kRayReach);

/// Where `ray` meets the plane through `point` with `normal`, ahead of its
/// origin and within `reach`; none when it runs parallel or away.
[[nodiscard]] std::optional<glm::vec3> rayPlane(const Ray& ray, const glm::vec3& point, const glm::vec3& normal,
                                                f32 reach = kRayReach);

/// An entity this close to the height field (in world units, above or below)
/// stands on the terrain, and a drag keeps it there; one farther away stands
/// on something else (the floor of a structure, the deck of a tower) and a
/// drag keeps its height. Outdoor entities of the game sit within 0.032 of
/// the ground (the median of twenty maps), interior ones a hundred units and
/// more above it.
inline constexpr f32 kOnGroundTolerance = 0.25f;

/// What a drag moves the entity over.
enum class DragGround : u8
{
    Terrain, // the height field: the entity follows the ground, its y the height under it
    Plane,   // the horizontal plane at the height the entity had: its y stays
    Vertical // the upright plane through the entity facing the eye: only its y changes
};

/// Whether an entity standing at `position` stands on the terrain.
[[nodiscard]] bool standsOnTerrain(const map::Terrain& terrain, const glm::vec3& position);

/// One drag of one entity: where it stood when the pointer took it, and where
/// the pointer met the surface the drag runs over. A change of mode in the
/// middle of a drag (Shift pressed or let go) starts a new one from where the
/// entity is shown at that moment.
struct EntityDrag
{
    glm::vec3 start{0.0f};
    glm::vec3 grab{0.0f};
    DragGround ground = DragGround::Terrain;
    /// The normal of the upright plane of a vertical drag.
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
};

/// Takes the entity standing at `position` with the pointer `ray`: a vertical
/// drag over the upright plane facing `viewForward` when `vertical`, else a
/// drag over the terrain or over the horizontal plane at its height
/// (standsOnTerrain()). None when the ray meets no such surface.
[[nodiscard]] std::optional<EntityDrag> beginEntityDrag(const map::Terrain& terrain, const glm::vec3& position,
                                                        const Ray& ray, const glm::vec3& viewForward, bool vertical);

/// The position the entity takes while the pointer is at `ray`: the start
/// moved by what the pointer moved over the surface of the drag, that move
/// rounded to whole units when `snap`; over the terrain y is the height under
/// the new place. None when the ray misses the surface (the caller keeps the
/// position it showed last).
[[nodiscard]] std::optional<glm::vec3> dragPosition(const map::Terrain& terrain, const EntityDrag& drag, const Ray& ray,
                                                    bool snap);

/// The position of an entity standing at `position` moved by `delta`: an
/// entity on the terrain that moves sideways only stays on the ground (its y
/// the height under the new place); any other move is the plain sum.
[[nodiscard]] glm::vec3 nudgedPosition(const map::Terrain& terrain, const glm::vec3& position, const glm::vec3& delta);

/// The world axis an arrow key moves along for a camera looking along
/// `viewForward`: the horizontal axis (+x, -x, +z or -z) nearest the view for
/// Up, its opposite for Down, and the axes to the right and left of it for
/// Right and Left, so every nudge moves along one axis by whole steps.
enum class NudgeKey : u8
{
    Up,
    Down,
    Left,
    Right
};
[[nodiscard]] glm::vec3 nudgeAxis(NudgeKey key, const glm::vec3& viewForward);

} // namespace th::render
