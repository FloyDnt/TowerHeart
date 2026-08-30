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

/// Corners in the order min/max per axis, the near face first:
/// 0 (---), 1 (+--), 2 (++-), 3 (-+-), 4 (--+), 5 (+-+), 6 (+++), 7 (-++).
void appendBoxEdges(LineBatch& batch, const glm::vec3 (&corners)[8], const glm::vec4& color)
{
    const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                              {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : edges) {
        batch.points.push_back(corners[e[0]]);
        batch.points.push_back(corners[e[1]]);
        batch.colors.push_back(color);
        batch.colors.push_back(color);
    }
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

float gridStep(float span)
{
    if (!(span > 0.0f)) {
        return 1.0f;
    }
    const float wanted = span / kGridCellsAcrossModel;
    if (wanted >= 1.0f) {
        return 1.0f;
    }
    return wanted >= 0.5f ? 0.5f : 0.1f;
}

Frustum frustumOf(const glm::mat4& viewProj)
{
    // rows of the matrix, since glm keeps columns: row i is the dot product
    // that produces clip component i
    const glm::vec4 row[4] = {
        {viewProj[0][0], viewProj[1][0], viewProj[2][0], viewProj[3][0]},
        {viewProj[0][1], viewProj[1][1], viewProj[2][1], viewProj[3][1]},
        {viewProj[0][2], viewProj[1][2], viewProj[2][2], viewProj[3][2]},
        {viewProj[0][3], viewProj[1][3], viewProj[2][3], viewProj[3][3]},
    };
    // -w <= clip.i <= w on the inside, which is the pair of planes w +- clip.i
    Frustum out;
    out.planes[0] = row[3] + row[0];
    out.planes[1] = row[3] - row[0];
    out.planes[2] = row[3] + row[1];
    out.planes[3] = row[3] - row[1];
    out.planes[4] = row[3] + row[2];
    out.planes[5] = row[3] - row[2];
    for (glm::vec4& plane : out.planes) {
        const float length = glm::length(glm::vec3(plane));
        if (length > 0.0f) {
            plane /= length;
        }
    }
    return out;
}

bool intersects(const Frustum& frustum, const glm::vec3& min, const glm::vec3& max)
{
    for (const glm::vec4& plane : frustum.planes) {
        // corner of the box that reaches furthest along the plane normal: if
        // even that one is behind, the whole box is
        const glm::vec3 corner(plane.x >= 0.0f ? max.x : min.x, plane.y >= 0.0f ? max.y : min.y,
                               plane.z >= 0.0f ? max.z : min.z);
        if (glm::dot(glm::vec3(plane), corner) + plane.w < 0.0f) {
            return false;
        }
    }
    return true;
}

void transformBounds(const glm::mat4& transform, const glm::vec3& min, const glm::vec3& max, glm::vec3& outMin,
                     glm::vec3& outMax)
{
    outMin = glm::vec3(std::numeric_limits<float>::max());
    outMax = glm::vec3(std::numeric_limits<float>::lowest());
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 corner((i & 1) ? max.x : min.x, (i & 2) ? max.y : min.y, (i & 4) ? max.z : min.z);
        const glm::vec3 moved(transform * glm::vec4(corner, 1.0f));
        outMin = glm::min(outMin, moved);
        outMax = glm::max(outMax, moved);
    }
}

geometry::Obb transformedObb(const glm::mat4& transform, const glm::vec3& min, const glm::vec3& max)
{
    const glm::vec3 center = (min + max) * 0.5f;
    const glm::vec3 half = (max - min) * 0.5f;
    const glm::vec3 moved(transform * glm::vec4(center, 1.0f));
    // a column of the matrix is where the local axis points, and its length is
    // the scale that axis was given
    glm::vec3 direction[3];
    glm::vec3 size(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column(transform[axis]);
        const float length = glm::length(column);
        direction[axis] = length > 0.0f ? column / length : glm::vec3(0.0f);
        size[axis] = half[axis] * length;
    }
    geometry::Obb box;
    box.center = {moved.x, moved.y, moved.z};
    box.halfSize = {size.x, size.y, size.z};
    for (int axis = 0; axis < 3; ++axis) {
        box.axes[axis] = {direction[axis].x, direction[axis].y, direction[axis].z};
    }
    return box;
}

std::array<u8, 4> pickBytes(u32 id)
{
    return {static_cast<u8>(id & 0xFFu), static_cast<u8>((id >> 8) & 0xFFu), static_cast<u8>((id >> 16) & 0xFFu),
            static_cast<u8>((id >> 24) & 0xFFu)};
}

u32 pickIdOf(const std::array<u8, 4>& bytes)
{
    return static_cast<u32>(bytes[0]) | (static_cast<u32>(bytes[1]) << 8) | (static_cast<u32>(bytes[2]) << 16) |
           (static_cast<u32>(bytes[3]) << 24);
}

LineBatch makeBox(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color)
{
    LineBatch batch;
    const glm::vec3 c[8] = {
        {min.x, min.y, min.z}, {max.x, min.y, min.z}, {max.x, max.y, min.z}, {min.x, max.y, min.z},
        {min.x, min.y, max.z}, {max.x, min.y, max.z}, {max.x, max.y, max.z}, {min.x, max.y, max.z},
    };
    appendBoxEdges(batch, c, color);
    return batch;
}

LineBatch makeObb(const geometry::Obb& box, const glm::vec4& color)
{
    const glm::vec3 center(box.center.x, box.center.y, box.center.z);
    const glm::vec3 axis[3] = {
        glm::vec3(box.axes[0].x, box.axes[0].y, box.axes[0].z) * box.halfSize.x,
        glm::vec3(box.axes[1].x, box.axes[1].y, box.axes[1].z) * box.halfSize.y,
        glm::vec3(box.axes[2].x, box.axes[2].y, box.axes[2].z) * box.halfSize.z,
    };
    const int sign[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                            {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
    glm::vec3 c[8];
    for (int i = 0; i < 8; ++i) {
        c[i] = center + axis[0] * static_cast<float>(sign[i][0]) + axis[1] * static_cast<float>(sign[i][1]) +
               axis[2] * static_cast<float>(sign[i][2]);
    }
    LineBatch batch;
    appendBoxEdges(batch, c, color);
    return batch;
}

LineBatch makeSkeleton(const geometry::Skeleton& skeleton, const std::vector<Mat4>& worlds, float jointSize,
                       const glm::vec4& boneColor, const glm::vec4& jointColor)
{
    LineBatch batch;
    batch.depthTest = false;
    const size_t count = std::min(skeleton.bones.size(), worlds.size());
    // the last row of a world matrix is where the bone sits
    const auto positionOf = [&worlds](size_t index) {
        return glm::vec3(worlds[index].at(3, 0), worlds[index].at(3, 1), worlds[index].at(3, 2));
    };
    for (size_t i = 0; i < count; ++i) {
        const glm::vec3 joint = positionOf(i);
        const i32 parent = skeleton.bones[i].parent;
        if (parent >= 0 && static_cast<size_t>(parent) < count) {
            batch.points.push_back(positionOf(static_cast<size_t>(parent)));
            batch.points.push_back(joint);
            batch.colors.push_back(boneColor);
            batch.colors.push_back(boneColor);
        }
        if (jointSize <= 0.0f) {
            continue;
        }
        for (int axis = 0; axis < 3; ++axis) {
            glm::vec3 arm(0.0f);
            arm[axis] = jointSize;
            batch.points.push_back(joint - arm);
            batch.points.push_back(joint + arm);
            batch.colors.push_back(jointColor);
            batch.colors.push_back(jointColor);
        }
    }
    return batch;
}

int nearestJoint(const std::vector<Mat4>& worlds, const glm::mat4& viewProj, const glm::vec2& point,
                 const glm::vec2& viewport, float radius)
{
    if (viewport.x <= 0.0f || viewport.y <= 0.0f || radius <= 0.0f) {
        return -1;
    }
    int best = -1;
    float bestDistance = radius * radius;
    for (size_t i = 0; i < worlds.size(); ++i) {
        const glm::vec4 clip = viewProj * glm::vec4(worlds[i].at(3, 0), worlds[i].at(3, 1), worlds[i].at(3, 2), 1.0f);
        if (clip.w <= 0.0f) {
            continue;
        }
        const glm::vec2 screen((clip.x / clip.w * 0.5f + 0.5f) * viewport.x,
                               (0.5f - clip.y / clip.w * 0.5f) * viewport.y);
        const glm::vec2 offset = screen - point;
        if (const float distance = glm::dot(offset, offset); distance < bestDistance) {
            bestDistance = distance;
            best = static_cast<int>(i);
        }
    }
    return best;
}

} // namespace th::render
