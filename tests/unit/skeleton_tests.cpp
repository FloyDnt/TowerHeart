#include "geometry_builders.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/geometry/loader.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

using test::BoneSpec;
using test::ModelOptions;

/// A root with two children and one grandchild; bone 2 is a helper without a
/// skin id, the way tails and attachment points are stored.
ModelOptions skeletonModel()
{
    BoneSpec root;
    root.name = "Root";
    root.translation[1] = 0.5f;
    root.skinId = 0;
    root.child = 1;

    BoneSpec spine;
    spine.name = "Spine";
    spine.translation[0] = 1.0f;
    spine.translation[1] = 1.5f;
    spine.skinId = 1;
    spine.parent = 0;
    spine.sibling = 2;
    spine.child = 3;

    BoneSpec tail;
    tail.name = "Tail";
    tail.parent = 0;

    BoneSpec head;
    head.name = "Head";
    head.translation[2] = 2.0f;
    head.skinId = 2;
    head.parent = 1;

    ModelOptions model;
    model.bones = {root, spine, tail, head};
    return model;
}

Result<geometry::Model> load(const ModelOptions& options)
{
    Result<container::Pack> pack = container::Pack::fromMemory(test::packOf({test::modelRecord(options)}, "Bones"));
    REQUIRE(pack);
    return geometry::GeometryLoader(*pack).loadModel(options.chunk);
}

} // namespace

TEST_CASE("GeometryLoader reads the skeleton of a synthetic model", "[geometry]")
{
    Result<container::Pack> pack =
        container::Pack::fromMemory(test::packOf({test::modelRecord(skeletonModel())}, "Bones"));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    Result<geometry::Model> result = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(result);
    REQUIRE(result->hasSkeleton());
    const geometry::Skeleton& skeleton = *result->skeleton;
    REQUIRE(skeleton.bones.size() == 4);

    const geometry::Bone& root = skeleton.bones[0];
    CHECK(root.name == "Root");
    CHECK(root.skinId == 0);
    CHECK(root.parent == -1);
    CHECK(root.nextSibling == -1);
    CHECK(root.firstChild == 1);
    CHECK(root.translation.y == Approx(0.5f));
    CHECK(root.rotation.w == Approx(1.0f));
    CHECK(root.localRest.at(3, 1) == Approx(0.5f)); // the matrix repeats the translation

    const geometry::Bone& spine = skeleton.bones[1];
    CHECK(spine.parent == 0);
    CHECK(spine.nextSibling == 2);
    CHECK(spine.firstChild == 3);
    CHECK(spine.translation.x == Approx(1.0f));

    CHECK(skeleton.bones[2].skinId == -1); // a helper bone owns no skin id
    CHECK(skeleton.bones[3].name == "Head");

    CHECK(skeleton.findBone("Head") == 3);
    CHECK(skeleton.findBone("Nose") == -1);
    CHECK(skeleton.findSkinId(2) == 3);
    CHECK(skeleton.findSkinId(5) == -1);

    Result<geometry::Skeleton> alone = loader.loadSkeleton("[TEST]OBJ\\0");
    REQUIRE(alone);
    CHECK(alone->bones.size() == 4);
    CHECK(alone->bones[3].name == "Head");
}

TEST_CASE("a bone with a scale baked into its matrix poses by the matrix, not the quaternion", "[geometry]")
{
    ModelOptions options = skeletonModel();
    options.bones[1].scale = 1.05f;
    Result<geometry::Model> result = load(options);
    REQUIRE(result);
    REQUIRE(result->hasSkeleton());
    const geometry::Skeleton& skeleton = *result->skeleton;
    REQUIRE(skeleton.bones.size() == 4);

    // the record is read as it is: the quaternion is not unit, the matrix
    // carries the scale
    const geometry::Bone& spine = skeleton.bones[1];
    CHECK(spine.rotation.w == Approx(1.05f));
    CHECK(spine.localRest.at(0, 0) == Approx(1.05f));
    CHECK(spine.localRest.at(1, 1) == Approx(1.05f));
    CHECK(spine.localRest.at(3, 0) == Approx(1.0f));

    // the rest pose takes the matrix whole, down the chain
    const std::vector<Mat4> rest = geometry::poseSkeleton(skeleton, geometry::Animation{}, {}, 0);
    REQUIRE(rest.size() == 4);
    CHECK(rest[1].at(0, 0) == Approx(1.05f));
    CHECK(rest[1].at(3, 1) == Approx(2.0f)); // 1.5 of the spine on 0.5 of the root
    CHECK(rest[3].at(0, 0) == Approx(1.05f));
    CHECK(rest[3].at(3, 2) == Approx(2.1f)); // the head translation scaled by the spine

    // a track that carries nothing leaves the matrix alone as well
    geometry::Animation clip;
    geometry::BoneTrack still;
    still.bone = "Spine";
    clip.tracks.push_back(still);
    const std::vector<Mat4> posed = geometry::poseSkeleton(skeleton, clip, geometry::bind(clip, skeleton), 0);
    CHECK(posed[1].at(0, 0) == Approx(1.05f));
}

TEST_CASE("GeometryLoader rejects broken skeletons without crashing", "[geometry]")
{
    SECTION("the bone blob is not a whole number of bones")
    {
        ModelOptions options = skeletonModel();
        options.bonePadding = 7;

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("whole number of bones") != std::string::npos);
    }

    SECTION("the counter disagrees with the blob")
    {
        ModelOptions options = skeletonModel();
        options.declaredBones = 3;

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("declares 3 bones") != std::string::npos);
    }

    SECTION("a parent does not precede its child")
    {
        ModelOptions options = skeletonModel();
        options.bones[1].parent = 1;

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("as its parent") != std::string::npos);
    }

    SECTION("a sibling link leaves the skeleton")
    {
        ModelOptions options = skeletonModel();
        options.bones[1].sibling = 9;

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("outside of the skeleton") != std::string::npos);
    }

    SECTION("the fifth value of a bone is not zero")
    {
        ModelOptions options = skeletonModel();
        options.bones[2].tail = 5;

        Result<geometry::Model> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("instead of 0") != std::string::npos);
    }
}

TEST_CASE("GeometryLoader reports a model without a skeleton", "[geometry]")
{
    ModelOptions options = skeletonModel();
    options.bones.clear();

    Result<container::Pack> pack = container::Pack::fromMemory(test::packOf({test::modelRecord(options)}, "Bones"));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    Result<geometry::Model> model = loader.loadModel("[TEST]OBJ\\0");
    REQUIRE(model);
    CHECK_FALSE(model->hasSkeleton());

    Result<geometry::Skeleton> skeleton = loader.loadSkeleton("[TEST]OBJ\\0");
    REQUIRE_FALSE(skeleton);
    CHECK(skeleton.error().message.find("no skeleton") != std::string::npos);
}

// ------------------------------------------------------------ the whole game

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Row-vector rotation matrix of a quaternion: the transpose of the usual
/// column-vector form, the convention the bone matrices use.
Mat4 composeRest(const Quat& q, const Vec3& t)
{
    Mat4 m;
    m.at(0, 0) = 1 - 2 * (q.y * q.y + q.z * q.z);
    m.at(0, 1) = 2 * (q.x * q.y + q.z * q.w);
    m.at(0, 2) = 2 * (q.x * q.z - q.y * q.w);
    m.at(1, 0) = 2 * (q.x * q.y - q.z * q.w);
    m.at(1, 1) = 1 - 2 * (q.x * q.x + q.z * q.z);
    m.at(1, 2) = 2 * (q.y * q.z + q.x * q.w);
    m.at(2, 0) = 2 * (q.x * q.z + q.y * q.w);
    m.at(2, 1) = 2 * (q.y * q.z - q.x * q.w);
    m.at(2, 2) = 1 - 2 * (q.x * q.x + q.y * q.y);
    m.at(3, 0) = t.x;
    m.at(3, 1) = t.y;
    m.at(3, 2) = t.z;
    return m;
}

f32 maxDifference(const Mat4& a, const Mat4& b)
{
    f32 out = 0;
    for (int i = 0; i < 16; ++i) {
        out = std::max(out, std::abs(a.m[i] - b.m[i]));
    }
    return out;
}

} // namespace

TEST_CASE("the fire basket bone with the baked scale poses by its matrix", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character WarMachine.prp");
    REQUIRE(pack);
    Result<geometry::Model> model = geometry::GeometryLoader(*pack).loadModel("[FIREOBJ]OBJ\\0");
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    const geometry::Skeleton& skeleton = *model->skeleton;
    REQUIRE(skeleton.bones.size() > 1);

    // bone 1 is one of the 14 bones of the game whose quaternion is not
    // unit: a uniform scale of 1.05 sits in the matrix
    const geometry::Bone& bone = skeleton.bones[1];
    CHECK(bone.name == "polySurface3");
    const f32 norm2 = bone.rotation.x * bone.rotation.x + bone.rotation.y * bone.rotation.y +
                      bone.rotation.z * bone.rotation.z + bone.rotation.w * bone.rotation.w;
    CHECK(norm2 == Approx(1.0375f).epsilon(1e-3));
    const f32 rowScale = std::sqrt(bone.localRest.at(0, 0) * bone.localRest.at(0, 0) +
                                   bone.localRest.at(0, 1) * bone.localRest.at(0, 1) +
                                   bone.localRest.at(0, 2) * bone.localRest.at(0, 2));
    CHECK(rowScale == Approx(1.05f).epsilon(1e-3));

    const std::vector<Mat4> rest = geometry::poseSkeleton(skeleton, geometry::Animation{}, {}, 0);
    REQUIRE(rest.size() == skeleton.bones.size());
    const f32 worldScale = std::sqrt(rest[1].at(0, 0) * rest[1].at(0, 0) + rest[1].at(0, 1) * rest[1].at(0, 1) +
                                     rest[1].at(0, 2) * rest[1].at(0, 2));
    CHECK(worldScale == Approx(1.05f).epsilon(1e-2));
}

TEST_CASE("every skeleton of the installation parses", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    size_t skeletons = 0;
    size_t bones = 0;
    size_t roots = 0;       // bones without a parent; a skeleton may hold several
    size_t badSkinIds = 0;  // skeletons whose skin ids are not compact 0..k-1
    size_t badQuats = 0;    // |quaternion| off by more than 1e-3
    size_t badMatrices = 0; // matrix does not equal compose(rotation, translation)
    size_t scaleBaked = 0;  // both at once: scale baked into the matrix
    size_t paletteIds = 0;  // skin ids named by the bone maps of the models
    size_t paletteMissing = 0;
    f32 worstGoodMatrix = 0; // the largest difference among the agreeing bones

    const ContentRoot content(root);
    REQUIRE(content.valid());
    for (const ContentFile& f : content.scan()) {
        if (f.kind != ContentKind::ResourcePack) {
            continue;
        }
        Result<container::Pack> pack = container::Pack::open(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(pack);

        const geometry::GeometryLoader loader(*pack);
        for (const container::AssetRecord* record : loader.models()) {
            INFO(record->chunk);
            Result<geometry::Model> result = loader.loadModel(record->chunk);
            REQUIRE(result);
            const geometry::Model& model = *result;

            std::unordered_set<i32> skinIds;
            if (model.skeleton) {
                ++skeletons;
                bones += model.skeleton->bones.size();

                std::vector<i32> ids;
                for (const geometry::Bone& bone : model.skeleton->bones) {
                    roots += bone.parent == -1 ? 1 : 0;
                    if (bone.skinId != -1) {
                        ids.push_back(bone.skinId);
                        skinIds.insert(bone.skinId);
                    }

                    const f32 norm = std::sqrt(bone.rotation.x * bone.rotation.x + bone.rotation.y * bone.rotation.y +
                                               bone.rotation.z * bone.rotation.z + bone.rotation.w * bone.rotation.w);
                    const bool quatOff = std::abs(norm - 1.0f) > 1e-3f;
                    badQuats += quatOff ? 1 : 0;

                    const f32 diff = maxDifference(bone.localRest, composeRest(bone.rotation, bone.translation));
                    if (diff > 1e-3f) {
                        ++badMatrices;
                        scaleBaked += quatOff ? 1 : 0;
                    } else {
                        worstGoodMatrix = std::max(worstGoodMatrix, diff);
                    }
                }

                // unique and compact: k distinct values covering exactly 0..k-1
                std::unordered_set<i32> unique(ids.begin(), ids.end());
                bool compact = unique.size() == ids.size();
                for (size_t i = 0; compact && i < ids.size(); ++i) {
                    compact = unique.count(static_cast<i32>(i)) != 0;
                }
                badSkinIds += compact ? 0 : 1;
            }

            // the load bearing link of skinning: every palette entry names a bone
            for (const geometry::ModelMesh& slot : model.meshes) {
                for (i32 id : slot.skinIds) {
                    ++paletteIds;
                    paletteMissing += skinIds.count(id) ? 0 : 1;
                }
            }
        }
    }

    CHECK(skeletons == 1043);
    CHECK(bones == 35132);
    CHECK(roots == 1469);
    CHECK(badSkinIds == 0);

    // the same 14 bones fail both ways: their quaternion is not unit and the
    // matrix carries the baked scale, so the matrix is the authoritative value
    CHECK(badQuats == 14);
    CHECK(badMatrices == 14);
    CHECK(scaleBaked == 14);
    CHECK(worstGoodMatrix < 1e-4f);

    CHECK(paletteIds == 36266);
    CHECK(paletteMissing == 0);
}
