#include "image_builders.hpp"

#include <th/container/pack.hpp>
#include <th/geometry/loader.hpp>
#include <th/image/loader.hpp>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

// A self contained pack rehearsing the whole geometry pipeline without a
// single file of the game: a model with a three bone skeleton, a skinned
// mesh, a two frame animation and a material naming a BC1 texture. Every
// number below is exact in float, so the poses and the skinned vertices are
// checked bit for bit against hand computed answers, the way golden_tests.cpp
// checks the Beetle.

using namespace th;

namespace {

using test::BoneSpec;
using test::MaterialOptions;
using test::MaterialSlotSpec;
using test::MeshSlot;
using test::ModelOptions;

/// Declaration + one vertex block written by hand instead of
/// `test::vertexBlock`, so each vertex can carry the exact position and bone
/// weight the hand computed answers below assume.
struct SkinVertex
{
    f32 position[3];
    u8 boneIndex; // full weight on this palette entry, the second slot unused
};

Bytes vertexBufferBytes(const std::vector<SkinVertex>& vertices)
{
    ByteWriter w;
    for (const SkinVertex& v : vertices) {
        w.f32v(v.position[0]);
        w.f32v(v.position[1]);
        w.f32v(v.position[2]); // position
        w.f32v(0);
        w.f32v(1);
        w.f32v(0); // normal, not used by this test
        w.f32v(0);
        w.f32v(0); // uv, not used by this test
        w.u8v(v.boneIndex);
        w.u8v(0);
        w.u8v(255); // full weight on boneIndex, the second slot implied zero
        w.f32v(1);
        w.f32v(0);
        w.f32v(0);
        w.f32v(0); // tangent, not used by this test
    }
    return w.take();
}

/// Element 13 of the mesh: one identity matrix per palette entry, so the
/// skinned position of a vertex is exactly the world matrix of its bone.
ListBuilder identityBindBlock(i32 count)
{
    ByteWriter data;
    for (i32 i = 0; i < count; ++i) {
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                data.f32v(row == col ? 1.0f : 0.0f);
            }
        }
    }
    ListBuilder inner;
    inner.add(21, test::i32Bytes(count));
    inner.add(22, data.buffer());
    ListBuilder block;
    block.addList(24, inner);
    return block;
}

/// The mesh record: three vertices, one per bone of the skeleton below, a
/// triangle over them and a material reference that still needs the "[]"
/// namespace substituted, the case `mesh_tests.cpp` leaves untested otherwise.
Bytes skinMeshRecord()
{
    const std::vector<SkinVertex> vertices{
        {{5.0f, 0.0f, 0.0f}, 0}, // rides the root
        {{1.0f, 0.0f, 0.0f}, 1}, // rides the mid bone, which the clip turns
        {{0.0f, 1.0f, 0.0f}, 2}, // rides the tip
    };
    const Bytes vertexBytes = vertexBufferBytes(vertices);

    ListBuilder vertexBlock;
    vertexBlock.addList(20, test::declarationBlock(static_cast<i32>(test::kSkinnedStride), true));
    vertexBlock.add(21, test::i32Bytes(static_cast<i32>(vertices.size())));
    vertexBlock.add(22, vertexBytes);

    ListBuilder geometry;
    geometry.addList(10, test::indexBlock(1, {0, 1, 2}));
    geometry.addList(11, vertexBlock);
    geometry.addList(13, identityBindBlock(3));
    geometry.add(14, test::obbBytes(0, 0, 0));
    geometry.add(16, test::obbBytes(0, 0, 0));
    geometry.addList(18, test::referenceBlock("[]MAT\\0", "Material"));

    ListBuilder record;
    record.add(20, std::string_view{"[TEST]MESH\\1"});
    record.add(21, std::string_view{"Body"});
    record.add(19, test::i32Bytes(-1));
    record.addList(1, geometry);
    return test::recordBytes({53, 0, 65, 0}, record);
}

/// A single BC1 block: an opaque red to blue ramp, decoded already covers the
/// pixel math elsewhere; this test only needs the chain to resolve and decode.
Bytes bc1Block()
{
    ByteWriter w;
    w.u16v(0xF800); // c0: red
    w.u16v(0x001F); // c1: blue
    w.u32v(0);      // every texel picks c0
    return w.take();
}

Bytes diffuseTextureRecord()
{
    test::TextureOptions options;
    options.chunk = "[TEST]TX\\0";
    options.name = "Colour.dds";
    options.levels = {test::LevelSpec{4, 4, test::kCodeDxt1, bc1Block()}};
    return test::pixelTextureRecord(options);
}

/// Three bones ten units apart along X, identity rest rotation, so the rest
/// world matrices are plain translations and the frame world matrices below
/// come out exact once the mid bone spins 180 degrees around Z.
std::vector<BoneSpec> chainSkeleton()
{
    BoneSpec root;
    root.name = "Root";
    root.skinId = 0;
    root.child = 1;

    BoneSpec mid;
    mid.name = "Mid";
    mid.translation[0] = 10.0f;
    mid.skinId = 1;
    mid.parent = 0;
    mid.child = 2;

    BoneSpec tip;
    tip.name = "Tip";
    tip.translation[0] = 10.0f;
    tip.skinId = 2;
    tip.parent = 1;

    return {root, mid, tip};
}

/// Two rotation frames on the mid bone: identity, then 180 degrees around Z
/// (z = 32767, w = 0), both exactly representable, at 10 fps. No position
/// keys: the bone keeps its rest translation throughout.
Bytes clipAnimationRecord()
{
    test::TrackOptions mid;
    mid.bone = "Mid";
    mid.durationUs = 100000;
    mid.framesPerUs = 1e-5f;
    mid.rotations = {{0, 0, 0, false}, {0, 0, 32767, false}};

    test::AnimationOptions clip;
    clip.chunk = "[TEST]ANIM\\1";
    clip.name = "Turn";
    clip.durationUs = 100000;
    clip.fps = 10.0f;
    clip.tracks = {mid};
    return test::animationRecord(clip);
}

Bytes modelRecordBytes()
{
    MeshSlot body;
    body.chunk = "[]MESH\\1";
    body.name = "Body";
    body.materialChunk = "[]MAT\\0";
    body.skinIds = {0, 1, 2};

    ModelOptions model;
    model.slots = {body};
    model.bones = chainSkeleton();
    model.animationChunks = {"[]ANIM\\1"};
    return test::modelRecord(model);
}

MaterialOptions diffuseMaterial()
{
    MaterialOptions material;
    material.slots = {{geometry::materialSlot::kDiffuse, "[]TX\\0", "Colour.dds", false}};
    return material;
}

Bytes miniPack()
{
    return test::packOf({skinMeshRecord(), diffuseTextureRecord(), test::materialRecord(diffuseMaterial()),
                         modelRecordBytes(), clipAnimationRecord()},
                        "Mini Pack");
}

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
    Result<container::Pack> pack = container::Pack::fromMemory(miniPack());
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
