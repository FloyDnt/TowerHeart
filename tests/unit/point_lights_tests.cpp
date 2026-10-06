// The point lights of a map in renderer terms: the attenuation built from a
// radius, the pick of the lights nearest to the eye, and the look of an
// entity's light block. Pure arithmetic, no OpenGL.

#include <th/map/map.hpp>
#include <th/render/map_scene.hpp>
#include <th/render/point_lights.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace th;
using Catch::Approx;

namespace {

render::ScenePointLight lightAt(float x, float y, float z)
{
    render::ScenePointLight light;
    light.position = {x, y, z};
    return light;
}

} // namespace

TEST_CASE("the attenuation of a light halves or fifths it at the radius", "[render][map]")
{
    const glm::vec3 linear = render::attenuationOf(10.0f, false);
    CHECK(linear.x == Approx(1.0f));
    CHECK(linear.y == Approx(0.1f));
    CHECK(linear.z == Approx(0.0f));
    // the division of the pass: 1 / (x + y d + z d d) at d = radius
    CHECK(1.0f / (linear.x + linear.y * 10.0f + linear.z * 100.0f) == Approx(0.5f));

    const glm::vec3 quadratic = render::attenuationOf(10.0f, true);
    CHECK(quadratic.x == Approx(1.0f));
    CHECK(quadratic.y == Approx(0.0f));
    CHECK(quadratic.z == Approx(0.04f));
    CHECK(1.0f / (quadratic.x + quadratic.y * 10.0f + quadratic.z * 100.0f) == Approx(0.2f));

    // a radius of zero is not a division by zero
    const glm::vec3 degenerate = render::attenuationOf(0.0f, true);
    CHECK(degenerate.z == Approx(4.0f));
}

TEST_CASE("the terrain takes the lights nearest to the eye, nearest first", "[render][map]")
{
    const std::vector<render::ScenePointLight> lights = {lightAt(50.0f, 0.0f, 0.0f),     lightAt(1.0f, 0.0f, 0.0f),
                                                         lightAt(0.0f, 20.0f, 0.0f),     lightAt(0.0f, 0.0f, 3.0f),
                                                         lightAt(9.0f, 0.0f, 0.0f),      lightAt(0.0f, 0.0f, -2.0f),
                                                         lightAt(100.0f, 100.0f, 100.0f)};
    const std::vector<render::ScenePointLight> nearest =
        render::nearestPointLights(lights, glm::vec3(0.0f), render::kTerrainPointLights);
    REQUIRE(nearest.size() == 5);
    CHECK(nearest[0].position.x == Approx(1.0f));
    CHECK(nearest[1].position.z == Approx(-2.0f));
    CHECK(nearest[2].position.z == Approx(3.0f));
    CHECK(nearest[3].position.x == Approx(9.0f));
    CHECK(nearest[4].position.y == Approx(20.0f));

    // fewer lights than the count come back whole, and none come back as none
    CHECK(render::nearestPointLights({lights[0], lights[1]}, glm::vec3(0.0f), 5).size() == 2);
    CHECK(render::nearestPointLights({}, glm::vec3(0.0f), 5).empty());
    // the eye moves, the pick follows it
    const std::vector<render::ScenePointLight> far = render::nearestPointLights(lights, glm::vec3(100.0f), 1);
    REQUIRE(far.size() == 1);
    CHECK(far[0].position.x == Approx(100.0f));
}

TEST_CASE("the light of an entity shines from above it in the colour of its block", "[render][map]")
{
    map::Entity entity;
    entity.hasTransform = true;
    entity.position = Vec3{10.0f, 20.0f, 30.0f};
    entity.hasLight = true;
    entity.light.color = 0x0080FF; // red ff, green 80, blue 00 by increasing address
    entity.light.offset = Vec3{0.0f, 2.0f, 0.0f};
    entity.light.radius = 7.0f;
    entity.light.quadratic = false;

    const render::ScenePointLight look = render::pointLightLook(entity);
    CHECK(look.position.x == Approx(10.0f));
    CHECK(look.position.y == Approx(22.0f));
    CHECK(look.position.z == Approx(30.0f));
    // the colour takes the road of a preset colour (kEnvironmentLightScale)
    CHECK(look.color.r == Approx(1.0f));
    CHECK(look.color.g == Approx(1.0f).margin(0.01f));
    CHECK(look.color.b == Approx(0.0f));
    CHECK(look.attenuation.y == Approx(1.0f / 7.0f));
    CHECK(look.attenuation.z == Approx(0.0f));
}
