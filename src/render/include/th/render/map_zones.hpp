#pragma once

#include <th/core/types.hpp>
#include <th/map/environment.hpp>
#include <th/render/scene.hpp>

#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace th::render {

struct MapFilter;

/// One environment zone of an open map with the preset it switches to looked
/// up: the name for the panels, and the radii of the preset filled in where
/// the entity stored none of its own (see map::EnvironmentZone).
using MapZone = map::ResolvedZone;

/// Colour of the zone rings: a cyan the markers, the links and the arrows
/// leave free.
[[nodiscard]] glm::vec4 zoneColor();

/// Line segments one ring is drawn with.
inline constexpr u32 kZoneSegments = 48;

/// World units the rings and the centre cross are lifted above the entity,
/// the lift of the links.
inline constexpr f32 kZoneLift = 0.5f;

/// Half the width of the cross at the centre of a zone, in world units.
inline constexpr f32 kZoneCross = 1.0f;

/// Appends a horizontal ring of `radius` around `centre` to `batch`; a radius
/// of nothing adds nothing.
void addZoneRing(LineBatch& batch, const glm::vec3& centre, f32 radius, const glm::vec4& color);

/// Appends the drawing of one zone: a cross at the centre, the ring of the
/// outer radius and, when it differs, the ring of the inner one in a fainter
/// shade. A zone whose radii are unknown draws the cross alone.
void addZone(LineBatch& batch, const map::EnvironmentZone& zone, const glm::vec4& color);

/// The zones `filter` lets through, as one line batch. A zone follows the
/// group switch of its entity and the zones switch itself; an empty batch
/// draws nothing.
[[nodiscard]] LineBatch zoneLines(const std::vector<MapZone>& zones, const MapFilter& filter);

/// How many zones `filter` lets through.
[[nodiscard]] size_t shownZones(const std::vector<MapZone>& zones, const MapFilter& filter);

/// The drawing of the zone of entity `entityId`, in `color` and without depth
/// test, so the rings of the picked zone read through the huts; empty when
/// the entity is no zone.
[[nodiscard]] LineBatch selectionZone(const std::vector<MapZone>& zones, u32 entityId, const glm::vec4& color);

/// The zone of entity `entityId`, or null.
[[nodiscard]] const MapZone* findZone(const std::vector<MapZone>& zones, u32 entityId);

} // namespace th::render
