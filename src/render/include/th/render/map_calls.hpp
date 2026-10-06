#pragma once

#include <th/core/types.hpp>
#include <th/map/map.hpp>
#include <th/map/script_calls.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

namespace th::render {

struct MapFilter;

/// Colour of the arrows of one family of calls: teleports violet, moves
/// green, spawns pink, waypoint calls lime - hues the markers and the links
/// leave free.
[[nodiscard]] glm::vec4 callColor(map::CallFamily family);

/// Length of the two lines of an arrow head in world units; an arrow shorter
/// than three heads takes a head of a third of its length.
inline constexpr f32 kCallHeadLength = 1.5f;

/// How far the two lines of the head spread sideways at their back, as a
/// share of the head length.
inline constexpr f32 kCallHeadSpread = 0.5f;

/// Appends one arrow to `batch`: the shaft from `from` to `to` and the two
/// lines of the head at `to`, in `color`, every point lifted kLinkLift above
/// the entities the way the links are. The head lies flat, spreading in the
/// horizontal plane. An arrow of no length adds nothing.
void addCallArrow(LineBatch& batch, const glm::vec3& from, const glm::vec3& to, const glm::vec4& color);

/// The arrows `filter` lets through, as one line batch in the colours of
/// their families. An arrow follows the group switch of its source entity
/// and the calls switch itself; an empty batch draws nothing.
[[nodiscard]] LineBatch callLines(const map::MapScriptCalls& calls, const MapFilter& filter);

/// How many arrows `filter` lets through.
[[nodiscard]] size_t shownCalls(const map::MapScriptCalls& calls, const MapFilter& filter);

/// The arrows that start or end on `selected`, in `color` and without depth
/// test, so the calls of the picked entity read through the layer and the
/// huts. Empty when no call reaches the entity.
[[nodiscard]] LineBatch selectionCalls(const map::MapScriptCalls& calls, const map::Entity& selected,
                                       const glm::vec4& color);

} // namespace th::render
