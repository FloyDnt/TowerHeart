#include <th/render/scene.hpp>

#include <algorithm>
#include <cstring>
#include <limits>

namespace th::render {

namespace {

/// The row-vector matrices of the files keep their bytes on the way into
/// column-major glm: that reinterpretation is the transpose which turns the
/// row product v * M into the column product M * v.
glm::mat4 columnTransform(const Mat4& matrix)
{
    glm::mat4 out;
    std::memcpy(&out, matrix.m, sizeof(matrix.m));
    return out;
}

} // namespace

void Scene::clear()
{
    items.clear();
    lines.clear();
}

bool Scene::bounds(glm::vec3& outMin, glm::vec3& outMax) const
{
    bool any = false;
    outMin = glm::vec3(std::numeric_limits<float>::max());
    outMax = glm::vec3(std::numeric_limits<float>::lowest());
    for (const LineBatch& batch : lines) {
        for (const glm::vec3& p : batch.points) {
            const glm::vec3 w = glm::vec3(batch.transform * glm::vec4(p, 1.0f));
            outMin = glm::min(outMin, w);
            outMax = glm::max(outMax, w);
            any = true;
        }
    }
    return any;
}

std::vector<glm::mat4> skinPalette(const geometry::Mesh& mesh, const geometry::Skeleton& skeleton,
                                   const std::vector<Mat4>& worlds)
{
    std::vector<glm::mat4> palette;
    palette.reserve(mesh.skinIds.size());
    for (size_t i = 0; i < mesh.skinIds.size(); ++i) {
        glm::mat4 world(1.0f);
        const int bone = skeleton.findSkinId(mesh.skinIds[i]);
        if (bone >= 0 && static_cast<size_t>(bone) < worlds.size()) {
            world = columnTransform(worlds[static_cast<size_t>(bone)]);
        }
        // the row product inverseBind * world reads world * inverseBind on columns
        palette.push_back(i < mesh.inverseBind.size() ? world * columnTransform(mesh.inverseBind[i]) : world);
    }
    return palette;
}

LineBatch makeGrid(float extent, float step, const glm::vec4& color, const glm::vec4& axisColor)
{
    LineBatch batch;
    const int n = static_cast<int>(extent / step);
    for (int i = -n; i <= n; ++i) {
        const float t = static_cast<float>(i) * step;
        const glm::vec4 c = i == 0 ? axisColor : color;
        batch.points.emplace_back(t, 0.0f, -extent);
        batch.points.emplace_back(t, 0.0f, extent);
        batch.colors.push_back(c);
        batch.colors.push_back(c);
        batch.points.emplace_back(-extent, 0.0f, t);
        batch.points.emplace_back(extent, 0.0f, t);
        batch.colors.push_back(c);
        batch.colors.push_back(c);
    }
    return batch;
}

LineBatch makeBox(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color)
{
    LineBatch batch;
    const glm::vec3 c[8] = {
        {min.x, min.y, min.z}, {max.x, min.y, min.z}, {max.x, max.y, min.z}, {min.x, max.y, min.z},
        {min.x, min.y, max.z}, {max.x, min.y, max.z}, {max.x, max.y, max.z}, {min.x, max.y, max.z},
    };
    const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                              {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : edges) {
        batch.points.push_back(c[e[0]]);
        batch.points.push_back(c[e[1]]);
        batch.colors.push_back(color);
        batch.colors.push_back(color);
    }
    return batch;
}

} // namespace th::render
