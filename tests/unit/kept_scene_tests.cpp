// Two scenes of documents alive on one context: each is drawn whole after the
// other was, and a scene that goes gives back what it held on the card.

#include "gl_fixture.hpp"

#include <th/render/gpu_resources.hpp>
#include <th/render/renderer.hpp>
#include <th/render/scene.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <memory>

using namespace th;
using namespace th::test;

namespace {

constexpr u32 kSize = 64;

/// A scene of one unlit quad over the whole frame, flat `color` multiplied by
/// a white texture of its own, drawn through an instance batch of one copy:
/// a mesh, a texture and an instance buffer on the card.
render::Scene quadScene(const glm::vec4& color)
{
    render::Scene scene;
    scene.showGrid = false;
    render::DrawItem item;
    item.mesh = std::make_shared<render::GpuMesh>();
    REQUIRE(item.mesh->upload(quadMesh(4.0f)));
    item.material.diffuse = std::make_shared<render::GpuTexture>();
    REQUIRE(item.material.diffuse->uploadSolid(255, 255, 255));
    item.material.color = color;
    item.material.unlit = true;
    item.instances = std::make_shared<render::GpuInstances>();
    REQUIRE(item.instances->upload({glm::mat4(1.0f)}));
    scene.items.push_back(std::move(item));
    return scene;
}

render::Camera frontCamera()
{
    render::Camera camera;
    camera.setTarget(glm::vec3(0.0f));
    camera.setDistance(3.0f);
    camera.setAngles(0.0f, 0.0f);
    return camera;
}

bool sameFrame(const Bytes& a, const Bytes& b)
{
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size()) == 0;
}

} // namespace

TEST_CASE("two scenes stay whole on one context, each drawn after the other", "[render][gl][keep]")
{
    GlFixture& gl = GlFixture::instance();
    if (!gl.ready()) {
        SKIP("OpenGL 4.5 is not available: " << gl.failure());
    }
    REQUIRE(gl.context().makeCurrent());
    const render::Camera camera = frontCamera();

    const u64 before = render::videoBytesAllocated();
    render::Scene red = quadScene(glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    const u64 withRed = render::videoBytesAllocated();
    render::Scene blue = quadScene(glm::vec4(0.0f, 0.0f, 1.0f, 1.0f));
    const u64 withBoth = render::videoBytesAllocated();
    // what a scene holds is what was allocated for it
    CHECK(render::videoBytesOf(red) == withRed - before);
    CHECK(render::videoBytesOf(blue) == withBoth - withRed);
    CHECK(render::videoBytesOf(red) > 0);

    const Result<Bytes> redFirst = gl.renderer().renderToImage(red, camera, kSize, kSize);
    const Result<Bytes> blueFrame = gl.renderer().renderToImage(blue, camera, kSize, kSize);
    const Result<Bytes> redAgain = gl.renderer().renderToImage(red, camera, kSize, kSize);
    REQUIRE(redFirst);
    REQUIRE(blueFrame);
    REQUIRE(redAgain);
    const size_t middle = (static_cast<size_t>(kSize / 2) * kSize + kSize / 2) * 4;
    CHECK((*redFirst)[middle] > 200);
    CHECK((*redFirst)[middle + 2] < 50);
    CHECK((*blueFrame)[middle] < 50);
    CHECK((*blueFrame)[middle + 2] > 200);
    CHECK(sameFrame(*redFirst, *redAgain));

    // the scene that goes gives its objects back, the other stays whole
    blue = render::Scene{};
    CHECK(render::videoBytesAllocated() == withRed);
    const Result<Bytes> redLast = gl.renderer().renderToImage(red, camera, kSize, kSize);
    REQUIRE(redLast);
    CHECK(sameFrame(*redFirst, *redLast));
    red = render::Scene{};
    CHECK(render::videoBytesAllocated() == before);
}
