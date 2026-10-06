#pragma once

#include <th/core/types.hpp>

#include <glm/glm.hpp>

#include <vector>

namespace th::render {

/// A point light of a scene in the terms of the TerrainLightMap pass of the
/// game: the pass sums, over its five lights, the colour times the lambert
/// term divided by `att.x + att.y * d + att.z * d * d` with d the distance to
/// the light, and adds the ambient of the preset. The game builds the three
/// attenuation numbers from the radius and the falloff flag of the light
/// block; how is not in the files, so attenuationOf() below is this tool's
/// own choice.
struct ScenePointLight
{
    glm::vec3 position{0.0f};
    glm::vec3 color{1.0f}; // linear
    glm::vec3 attenuation{1.0f, 0.0f, 0.0f};
};

/// Lights the terrain shader takes per frame, the count of the PL array of
/// the TerrainLightMap program.
inline constexpr size_t kTerrainPointLights = 5;

/// The attenuation of a light of `radius`: constant 1 and either a linear
/// term that reaches 1 at the radius (the light is half as bright there) or
/// a quadratic one that reaches 4 (a fifth as bright). Both keep the light
/// finite at its centre and let it fade past the radius rather than cut off,
/// which is what the division of the pass does with any numbers. A radius
/// of zero or less falls back to one unit.
[[nodiscard]] glm::vec3 attenuationOf(f32 radius, bool quadratic);

/// The up to `count` lights of `lights` nearest to `eye`, nearest first.
[[nodiscard]] std::vector<ScenePointLight> nearestPointLights(const std::vector<ScenePointLight>& lights,
                                                              const glm::vec3& eye, size_t count);

} // namespace th::render
