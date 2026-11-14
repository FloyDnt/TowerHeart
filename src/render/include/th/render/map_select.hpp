#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>

#include <glm/glm.hpp>

#include <span>
#include <vector>

// Several entities of a map at once: the ones a box drawn on the viewport
// takes, where a move of the current entity of a selection carries the
// others, and a turn of all of them about one pivot. Arithmetic alone, free of
// the window, so the viewport and the tests run the same code.
namespace th::render {

/// An entity a box can take: its id and where it is shown.
struct BoxCandidate
{
    u32 entityId = 0;
    glm::vec3 position{0.0f};
};

/// The candidates whose position projects inside the box between the corners
/// `a` and `b` of a viewport of `size` (logical pixels from the top left, any
/// two opposite corners, the edges inside) seen through `viewProj`; a
/// position behind the eye is outside. In the order of the candidates.
[[nodiscard]] std::vector<u32> entitiesInBox(std::span<const BoxCandidate> candidates, const glm::mat4& viewProj,
                                             const glm::vec2& size, const glm::vec2& a, const glm::vec2& b);

/// Where an entity standing at `position` goes when the current entity of its
/// selection moved by `delta`: by the same delta. A move `sideways` (over the
/// ground or a plane, a nudge or an arrow along x or z) takes the horizontal
/// part alone, and an entity on the terrain then stands on the ground at its
/// new place while any other keeps its height, each as a drag of its own would
/// decide (nudgedPosition()); any other move is the plain sum.
[[nodiscard]] glm::vec3 groupMovedPosition(const map::Terrain& terrain, const glm::vec3& position,
                                           const glm::vec3& delta, bool sideways);

/// One entity of a move: where it is shown and where it is to go.
struct EntityMove
{
    u32 entityId = 0;
    glm::vec3 from{0.0f};
    glm::vec3 to{0.0f};
};

/// The moves that change something, in their order: those whose target
/// differs from where the entity is shown, compared as the floats field 20
/// holds. The shown place given again, or typed in fewer digits that read back
/// to the same floats, is no move, so a selection whose members all stay
/// gives none and records nothing.
[[nodiscard]] std::vector<EntityMove> changingMoves(std::span<const EntityMove> moves);

/// An entity turned with its selection: where it stands and how it is turned.
struct TurnedPlace
{
    glm::vec3 position{0.0f};
    Quat rotation;
};

/// The entity standing at `position`, turned by `rotation`, turned with its
/// selection by `radians` about the world axis `axis` through `pivot`: the
/// position carried round the pivot, p' = pivot + R (p - pivot), in double
/// precision and exact for whole quarter turns, and the rotation turned after
/// the one it had (turnedRotation()).
[[nodiscard]] TurnedPlace turnedAbout(const glm::vec3& pivot, const glm::vec3& axis, f32 radians,
                                      const glm::vec3& position, const Quat& rotation);

} // namespace th::render
