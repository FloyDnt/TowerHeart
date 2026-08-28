#include "mini_pack.hpp"

#include <th/container/pack.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

// The whole geometry pipeline over the mini pack of mini_pack.hpp, without a
// single file of the game. Every number of that pack is exact in float, so the
// poses and the skinned vertices are checked bit for bit against hand computed
// answers, the way golden_tests.cpp checks the Beetle.

using namespace th;

namespace {

void checkExact(const Mat4& matrix, const std::array<f32, 16>& want)
{
    for (size_t i = 0; i < want.size(); ++i) {
        CAPTURE(i);
        CHECK(matrix.m[i] == want[i]);
    }
}

} // namespace

TEST_CASE("a synthetic mini pack runs the whole geometry pipeline", "[geometry][image]")
{
    Result<container::Pack> pack = container::Pack::fromMemory(test::miniPack());
    REQUIRE(pack);
    const geometry::GeometryLoader geometryLoader(*pack);

    Result<geometry::Model> model = geometryLoader.loadModel("[TEST]OBJ\\0");
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    CHECK(model->skinned);
    const geometry::Skeleton& skeleton = *model->skeleton;
    REQUIRE(skeleton.bones.size() == 3);

    REQUIRE(model->meshes.size() == 1);
    const geometry::ModelMesh& slot = model->meshes[0];
    CHECK(slot.materialChunk == "[TEST]MAT\\0"); // "[]MAT\0" took the namespace of the model
    REQUIRE(slot.mesh);
    CHECK(slot.mesh->materialChunk == "[TEST]MAT\\0"); // "[]MAT\0" took the namespace of the mesh itself

    // material -> diffuse texture -> decoded pixels
    Result<geometry::Material> material = geometryLoader.loadMaterial(slot.materialChunk);
    REQUIRE(material);
    const geometry::TextureSlot* diffuse = material->diffuse();
    REQUIRE(diffuse);
    CHECK(diffuse->resolved);

    const image::TextureLoader imageLoader(*pack);
    Result<image::Image> texture = imageLoader.load(diffuse->chunk);
    REQUIRE(texture);
    CHECK(texture->format == image::PixelFormat::Bc1);
    Result<Bytes> rgba = image::toRgba8(*texture);
    REQUIRE(rgba);
    CHECK(rgba->size() == 4 * 4 * 4);

    // animation -> pose -> skinned vertices
    REQUIRE(model->animations.size() == 1);
    CHECK(model->animations[0] == "[TEST]ANIM\\1"); // "[]ANIM\1" took the namespace of the model
    Result<geometry::Animation> animation = geometryLoader.loadAnimation(model->animations[0]);
    REQUIRE(animation);
    const std::vector<int> bones = geometry::bind(*animation, skeleton);
    REQUIRE(bones.size() == 1);
    CHECK(bones[0] == 1); // the only track drives the mid bone

    // the last frame: mid spins 180 degrees around Z, root and tip stay put
    const std::vector<Mat4> worlds = geometry::poseSkeleton(skeleton, *animation, bones, 100000);
    REQUIRE(worlds.size() == 3);
    checkExact(worlds[0], {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    checkExact(worlds[1], {-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 10, 0, 0, 1});
    checkExact(worlds[2], {-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});

    const std::vector<Vec3> skinned = geometry::skinVertices(*slot.mesh, skeleton, worlds);
    REQUIRE(skinned.size() == 3);
    CHECK(skinned[0].x == 5.0f);
    CHECK(skinned[0].y == 0.0f);
    CHECK(skinned[0].z == 0.0f);
    CHECK(skinned[1].x == 9.0f);
    CHECK(skinned[1].y == 0.0f);
    CHECK(skinned[1].z == 0.0f);
    CHECK(skinned[2].x == 0.0f);
    CHECK(skinned[2].y == -1.0f);
    CHECK(skinned[2].z == 0.0f);
}
