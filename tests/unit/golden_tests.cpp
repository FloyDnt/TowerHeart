#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/geometry/loader.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace th;

namespace {

// Reference skinning on hand sized data first: a two bone chain, a clip that
// bends it and a few vertices whose deformed positions are computed by hand.
// Every number is exactly representable, so the checks compare with ==.

geometry::Bone makeBone(std::string name, i32 skinId, i32 parent, f32 x, f32 y, f32 z)
{
    geometry::Bone bone;
    bone.name = std::move(name);
    bone.skinId = skinId;
    bone.parent = parent;
    bone.translation = {x, y, z};
    bone.localRest.at(3, 0) = x;
    bone.localRest.at(3, 1) = y;
    bone.localRest.at(3, 2) = z;
    return bone;
}

geometry::Skeleton twoBoneSkeleton()
{
    geometry::Skeleton skeleton;
    skeleton.bones.push_back(makeBone("A", 0, -1, 1, 2, 3));
    skeleton.bones.push_back(makeBone("B", 1, 0, 10, 0, 0));
    skeleton.bones[0].firstChild = 1;
    return skeleton;
}

// 120 degrees around (1, 1, 1): every component 0.5, the row-vector matrix is
// the exact permutation (x, y, z) -> (z, x, y). A transposed (column form)
// composition would permute the other way round, so these checks pin the
// convention, not only the values.
constexpr Quat kTurn{0.5f, 0.5f, 0.5f, 0.5f};
constexpr Quat kHalfZ{0, 0, 1, 0}; // 180 degrees around Z: diag(-1, -1, 1)
constexpr Quat kIdentity{0, 0, 0, 1};

/// One track bending bone A, one keeping bone B still without position keys,
/// one naming a bone the skeleton does not hold. 10 fps, three frames.
geometry::Animation bendClip()
{
    geometry::BoneTrack a;
    a.bone = "A";
    a.durationUs = 1000000;
    a.framesPerUs = 1e-5f;
    a.positions = {{0, {0, 0, 4}}, {200000, {2, 0, 4}}};
    a.rotations = {kIdentity, kTurn, kHalfZ};

    geometry::BoneTrack b;
    b.bone = "B";
    b.durationUs = 1000000;
    b.framesPerUs = 1e-5f;
    b.rotations = {kIdentity, kIdentity, kIdentity};

    geometry::BoneTrack loose;
    loose.bone = "C"; // bind() maps it to -1 and poseSkeleton ignores it
    loose.durationUs = 1000000;
    loose.framesPerUs = 1e-5f;
    loose.rotations = {kHalfZ, kHalfZ, kHalfZ};

    geometry::Animation clip;
    clip.name = "Bend";
    clip.durationUs = 1000000;
    clip.fps = 10.0f;
    clip.tracks = {a, b, loose};
    return clip;
}

void checkExact(const Mat4& matrix, const std::array<f32, 16>& want)
{
    for (size_t i = 0; i < want.size(); ++i) {
        CAPTURE(i);
        CHECK(matrix.m[i] == want[i]);
    }
}

geometry::Vertex makeVertex(f32 x, f32 y, f32 z, u8 bone0, u8 bone1, f32 weight0, f32 weight1)
{
    geometry::Vertex v;
    v.position = {x, y, z};
    v.boneIndex[0] = bone0;
    v.boneIndex[1] = bone1;
    v.boneWeight[0] = weight0;
    v.boneWeight[1] = weight1;
    return v;
}

} // namespace

TEST_CASE("poseSkeleton composes the rest pose of a chain", "[geometry]")
{
    const geometry::Skeleton skeleton = twoBoneSkeleton();
    const std::vector<Mat4> rest = geometry::poseSkeleton(skeleton, geometry::Animation{}, {}, 0);
    REQUIRE(rest.size() == 2);

    checkExact(rest[0], {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
    checkExact(rest[1], {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 11, 2, 3, 1});
}

TEST_CASE("poseSkeleton samples rotations by frame and interpolates positions", "[geometry]")
{
    const geometry::Skeleton skeleton = twoBoneSkeleton();
    const geometry::Animation clip = bendClip();
    const std::vector<int> bones = geometry::bind(clip, skeleton);
    REQUIRE(bones == std::vector<int>{0, 1, -1});

    // 100 000 us at 10 fps is frame 1; the position keys straddle it halfway
    const std::vector<Mat4> worlds = geometry::poseSkeleton(skeleton, clip, bones, 100000);
    REQUIRE(worlds.size() == 2);
    checkExact(worlds[0], {0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 4, 1});
    // bone B: identity frames, rest translation, riding the turned parent
    checkExact(worlds[1], {0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 10, 4, 1});

    // past the end of the clip both the frame index and the keys clamp
    const std::vector<Mat4> late = geometry::poseSkeleton(skeleton, clip, bones, 900000);
    checkExact(late[0], {-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 2, 0, 4, 1});
}

TEST_CASE("poseSkeleton steps rotation frames on the record fps", "[geometry]")
{
    const geometry::Skeleton skeleton = twoBoneSkeleton();
    geometry::Animation clip = bendClip();
    // a track scale of 20 fps against the record's 10, the shape of the 2 886
    // tracks whose scale disagrees; the frame index follows the fps
    clip.tracks[0].framesPerUs = 2e-5f;
    const std::vector<int> bones = geometry::bind(clip, skeleton);

    const std::vector<Mat4> byFps = geometry::poseSkeleton(skeleton, clip, bones, 100000);
    checkExact(byFps[0], {0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 4, 1});

    // without an fps field the track scale is all there is: frame 2 now
    clip.fps.reset();
    const std::vector<Mat4> byScale = geometry::poseSkeleton(skeleton, clip, bones, 100000);
    checkExact(byScale[0], {-1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 1, 0, 4, 1});
}

TEST_CASE("skinVertices matches hand computed answers", "[geometry]")
{
    const geometry::Skeleton skeleton = twoBoneSkeleton();
    const geometry::Animation clip = bendClip();
    const std::vector<Mat4> worlds = geometry::poseSkeleton(skeleton, clip, geometry::bind(clip, skeleton), 100000);

    geometry::Mesh mesh;
    mesh.skinned = true;
    mesh.skinIds = {0, 1};
    Mat4 shifted; // inverse bind of entry 0 moves by (-1, 0, -4)
    shifted.at(3, 0) = -1;
    shifted.at(3, 2) = -4;
    mesh.inverseBind = {shifted, Mat4{}};
    mesh.vertices = {
        makeVertex(1, 0, 0, 0, 1, 1.0f, 0),    // the full weight 255 on one bone
        makeVertex(0, 0, 1, 1, 1, 0.5f, 0.5f), // the same bone twice: weights add
        makeVertex(0, 0, 0, 0, 1, 0.5f, 0.5f), // an even blend of both bones
    };

    const std::vector<Vec3> skinned = geometry::skinVertices(mesh, skeleton, worlds);
    REQUIRE(skinned.size() == 3);
    CHECK(skinned[0].x == -3.0f);
    CHECK(skinned[0].y == 0.0f);
    CHECK(skinned[0].z == 4.0f);
    CHECK(skinned[1].x == 2.0f);
    CHECK(skinned[1].y == 10.0f);
    CHECK(skinned[1].z == 4.0f);
    CHECK(skinned[2].x == -1.0f);
    CHECK(skinned[2].y == 4.5f);
    CHECK(skinned[2].z == 4.0f);

    // a rigid mesh: palette of one, no matrices, no weights stored; every
    // vertex rides the world matrix of bone B whole
    geometry::Mesh rigid;
    rigid.skinIds = {1};
    rigid.vertices = {makeVertex(0, 0, 1, 0, 0, 0, 0), makeVertex(1, 0, 0, 0, 0, 0, 0)};

    const std::vector<Vec3> moved = geometry::skinVertices(rigid, skeleton, worlds);
    REQUIRE(moved.size() == 2);
    CHECK(moved[0].x == 2.0f);
    CHECK(moved[0].y == 10.0f);
    CHECK(moved[0].z == 4.0f);
    CHECK(moved[1].x == 1.0f);
    CHECK(moved[1].y == 11.0f);
    CHECK(moved[1].z == 4.0f);
}

// ------------------------------------------------------------ the whole game

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Largest difference between the stored world matrices and the computed
/// ones, bones matched by name.
f64 maxBoneDifference(const json::Value& golden, const geometry::Skeleton& skeleton, const std::vector<Mat4>& worlds)
{
    REQUIRE(golden.size() == skeleton.bones.size());
    f64 out = 0;
    for (const json::Value& entry : golden.asArray()) {
        const std::string& name = entry.get("name").asString();
        CAPTURE(name);
        const int bone = skeleton.findBone(name);
        REQUIRE(bone >= 0);
        const json::Value::Array& want = entry.get("world").asArray();
        REQUIRE(want.size() == 16);
        for (size_t k = 0; k < want.size(); ++k) {
            out =
                std::max(out, std::abs(static_cast<f64>(worlds[static_cast<size_t>(bone)].m[k]) - want[k].asNumber()));
        }
    }
    return out;
}

} // namespace

TEST_CASE("the Beetle Run frame 5 matches the golden numbers", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    const Result<Bytes> text = file::readAll(std::filesystem::path(TH_TEST_DATA_DIR) / "beetle_run_frame5.json");
    REQUIRE(text);
    const Result<json::Value> doc =
        json::parse(std::string_view(reinterpret_cast<const char*>(text->data()), text->size()));
    REQUIRE(doc);

    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Beetle.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    Result<geometry::Model> model = loader.loadModel(doc->get("model").asString());
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    const geometry::Skeleton& skeleton = *model->skeleton;

    // the rest pose is the composition of the raw bone matrices alone
    const std::vector<Mat4> rest = geometry::poseSkeleton(skeleton, geometry::Animation{}, {}, 0);
    const f64 restDifference = maxBoneDifference(doc->get("restBones"), skeleton, rest);
    CHECK(restDifference <= 1e-5);

    std::optional<geometry::Animation> run;
    for (const std::string& chunk : model->animations) {
        Result<geometry::Animation> clip = loader.loadAnimation(chunk);
        REQUIRE(clip);
        if (clip->name == doc->get("animation").asString()) {
            run = std::move(*clip);
            break;
        }
    }
    REQUIRE(run.has_value());
    REQUIRE(run->fps.has_value());

    const f64 frame = doc->get("gameFrame").asNumber();
    const u64 timeUs = static_cast<u64>(std::llround(frame * 1e6 / static_cast<f64>(*run->fps)));

    const std::vector<Mat4> worlds = geometry::poseSkeleton(skeleton, *run, geometry::bind(*run, skeleton), timeUs);
    const f64 frameDifference = maxBoneDifference(doc->get("frameBones"), skeleton, worlds);
    CHECK(frameDifference <= 1e-5);

    // deformed vertices of both slots: the skinned body and the rigid prop
    REQUIRE(doc->get("meshes").size() == 2);
    for (const json::Value& golden : doc->get("meshes").asArray()) {
        const std::string& chunk = golden.get("chunk").asString();
        CAPTURE(chunk);
        const geometry::ModelMesh* slot = nullptr;
        for (const geometry::ModelMesh& candidate : model->meshes) {
            if (candidate.chunk == chunk) {
                slot = &candidate;
            }
        }
        REQUIRE(slot != nullptr);
        REQUIRE(slot->mesh.has_value());

        const std::vector<Vec3> positions = geometry::skinVertices(*slot->mesh, skeleton, worlds);
        REQUIRE(positions.size() == static_cast<size_t>(golden.get("vertexCount").asInt()));
        const json::Value::Array& want = golden.get("positions").asArray();
        REQUIRE(want.size() == positions.size() * 3);

        f64 vertexDifference = 0;
        for (size_t i = 0; i < positions.size(); ++i) {
            vertexDifference = std::max(vertexDifference, std::abs(positions[i].x - want[i * 3].asNumber()));
            vertexDifference = std::max(vertexDifference, std::abs(positions[i].y - want[i * 3 + 1].asNumber()));
            vertexDifference = std::max(vertexDifference, std::abs(positions[i].z - want[i * 3 + 2].asNumber()));
        }
        CHECK(vertexDifference <= 1e-5);
    }
}
