#include <th/render/point_lights.hpp>

#include <algorithm>
#include <numeric>

namespace th::render {

glm::vec3 attenuationOf(f32 radius, bool quadratic)
{
    const f32 r = radius > 0.0f ? radius : 1.0f;
    if (quadratic) {
        return glm::vec3(1.0f, 0.0f, 4.0f / (r * r));
    }
    return glm::vec3(1.0f, 1.0f / r, 0.0f);
}

std::vector<ScenePointLight> nearestPointLights(const std::vector<ScenePointLight>& lights, const glm::vec3& eye,
                                                size_t count)
{
    std::vector<size_t> order(lights.size());
    std::iota(order.begin(), order.end(), size_t{0});
    const auto nearer = [&](size_t a, size_t b) {
        const glm::vec3 da = lights[a].position - eye;
        const glm::vec3 db = lights[b].position - eye;
        return glm::dot(da, da) < glm::dot(db, db);
    };
    const size_t kept = std::min(count, order.size());
    std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(kept), order.end(), nearer);
    std::vector<ScenePointLight> out;
    out.reserve(kept);
    for (size_t i = 0; i < kept; ++i) {
        out.push_back(lights[order[i]]);
    }
    return out;
}

} // namespace th::render
