#pragma once

#include <th/core/types.hpp>
#include <th/render/gpu_resources.hpp>

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <vector>

namespace th::render {

/// Material as the renderer sees it: the diffuse map of the material record
/// plus a few switches. Texture pointers are shared between draw items. An
/// empty diffuse slot draws against a neutral grey the renderer keeps; `color`
/// is a linear tint on top of the map.
struct DrawMaterial
{
    std::shared_ptr<GpuTexture> diffuse;
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    bool alphaTest = false;
    bool doubleSided = true;
    bool unlit = false;
};

/// One thing to draw: a mesh with a transform and, for skinned meshes, the
/// palette of bone matrices (mesh bone index -> final skin matrix).
struct DrawItem
{
    std::shared_ptr<GpuMesh> mesh;
    DrawMaterial material;
    glm::mat4 transform{1.0f};
    std::vector<glm::mat4> skinMatrices; // empty for static meshes
    u32 pickId = 0;                      // 0 = not pickable
    bool visible = true;
    bool selected = false;
};

/// Coloured line list (grid, skeleton, bounds, gizmos).
struct LineBatch
{
    std::vector<glm::vec3> points; // pairs
    std::vector<glm::vec4> colors; // per point
    glm::mat4 transform{1.0f};
    bool depthTest = true;
    bool visible = true;
};

struct Light
{
    glm::vec3 direction{-0.4f, -1.0f, -0.3f};
    glm::vec3 color{1.0f, 0.97f, 0.9f};
    float intensity = 1.0f;
    glm::vec3 ambient{0.28f, 0.3f, 0.35f};
};

struct Scene
{
    std::vector<DrawItem> items;
    std::vector<LineBatch> lines;
    Light light;
    glm::vec4 background{0.12f, 0.13f, 0.16f, 1.0f};
    bool showGrid = true;
    float gridSize = 10.0f;

    void clear();
    [[nodiscard]] bool bounds(glm::vec3& outMin, glm::vec3& outMax) const;
};

/// Builds the reference grid on the XZ plane (Y up) centred at the origin.
[[nodiscard]] LineBatch makeGrid(float extent, float step, const glm::vec4& color, const glm::vec4& axisColor);

/// Wire box helper.
[[nodiscard]] LineBatch makeBox(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color);

} // namespace th::render
