#include <th/geometry/model.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace th::geometry {

bool isHelperBox(const Mesh& mesh)
{
    // a cube with a normal of its own on every face: four corners per face
    constexpr size_t kVertices = 24;
    constexpr size_t kIndices = 36;
    constexpr float kHalf = 0.5f;
    // 457 of the boxes lie within a millionth of the halves; the pivot block
    // of Armory_Block_001 is 0.0004 off, the next box of that shape 0.0085
    constexpr float kTolerance = 1e-3f;
    if (mesh.vertices.size() != kVertices || mesh.indices.size() != kIndices) {
        return false;
    }
    std::array<bool, 3> below{};
    std::array<bool, 3> above{};
    for (const Vertex& vertex : mesh.vertices) {
        const std::array<f32, 4> v{vertex.position.x, vertex.position.y, vertex.position.z, 1.0f};
        for (int row = 0; row < 3; ++row) {
            // the placement as the record stores it, row vectors: a point is
            // the sum of its coordinates times the rows
            f32 p = 0.0f;
            for (int col = 0; col < 4; ++col) {
                p += mesh.placement.at(col, row) * v[static_cast<size_t>(col)];
            }
            if (std::fabs(std::fabs(p) - kHalf) > kTolerance) {
                return false;
            }
            below[static_cast<size_t>(row)] = below[static_cast<size_t>(row)] || p < 0.0f;
            above[static_cast<size_t>(row)] = above[static_cast<size_t>(row)] || p > 0.0f;
        }
    }
    // every corner at a half on every axis, and both halves met on each
    return std::all_of(below.begin(), below.end(), [](bool b) { return b; }) &&
           std::all_of(above.begin(), above.end(), [](bool b) { return b; });
}

bool helperBoxesAlone(const Model& model)
{
    return !model.meshes.empty() && std::all_of(model.meshes.begin(), model.meshes.end(), [](const ModelMesh& slot) {
        return slot.mesh != nullptr && isHelperBox(*slot.mesh);
    });
}

} // namespace th::geometry
