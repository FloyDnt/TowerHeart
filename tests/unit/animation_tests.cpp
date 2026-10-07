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
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

using test::AnimationOptions;
using test::ModelOptions;
using test::TrackOptions;

/// One track with three sparse position keys and nine rotation frames, so the
/// sign bits span two bytes; one track with no keys at all, the shape a few
/// thousand tracks of the game have.
AnimationOptions clipOptions()
{
    TrackOptions jaw;
    jaw.bone = "Jaw";
    jaw.durationUs = 799992;
    jaw.framesPerUs = 1.5e-5f;
    jaw.positions = {{0, 1.0f, 2.0f, 3.0f}, {400000, -1.5f, 0.25f, 8.0f}, {799992, 4.0f, 5.0f, 6.0f}};
    jaw.rotations = {
        {0, 0, 0, false},     // identity
        {32767, 0, 0, false}, // a half turn around x, w exactly zero
        {16384, 0, 0, true},  // negative w through the sign bit
        {0, -16384, 0, false}, {0, 0, 0, false},
        {0, 0, 0, false},      {0, 0, 0, false},
        {0, 0, 0, false},      {11585, 11585, 11585, true}, // the sign of frame 8 sits in the second byte
    };

    TrackOptions still;
    still.bone = "Extra";
    still.durationUs = 799992;
    still.framesPerUs = 1.5e-5f;

    AnimationOptions clip;
    clip.durationUs = 799992;
    clip.tracks = {jaw, still};
    return clip;
}

Result<geometry::Animation> load(const AnimationOptions& options)
{
    Result<container::Pack> pack = container::Pack::fromMemory(test::packOf({test::animationRecord(options)}, "Anims"));
    REQUIRE(pack);
    return geometry::GeometryLoader(*pack).loadAnimation(options.chunk);
}

f64 norm(const Quat& q)
{
    const f64 x = q.x;
    const f64 y = q.y;
    const f64 z = q.z;
    const f64 w = q.w;
    return std::sqrt(x * x + y * y + z * z + w * w);
}

f64 dot(const Quat& a, const Quat& b)
{
    return static_cast<f64>(a.x) * b.x + static_cast<f64>(a.y) * b.y + static_cast<f64>(a.z) * b.z +
           static_cast<f64>(a.w) * b.w;
}

} // namespace

TEST_CASE("GeometryLoader decodes a synthetic animation", "[geometry]")
{
    Result<geometry::Animation> result = load(clipOptions());
    REQUIRE(result);
    const geometry::Animation& animation = *result;
    CHECK(animation.chunk == "[TEST]ANIM\\1");
    CHECK(animation.name == "Synthetic Clip");
    CHECK(animation.durationUs == 799992);
    REQUIRE(animation.fps.has_value());
    CHECK(*animation.fps == Approx(15.0f));
    REQUIRE(animation.tracks.size() == 2);

    const geometry::BoneTrack& jaw = animation.tracks[0];
    CHECK(jaw.bone == "Jaw");
    CHECK(jaw.durationUs == 799992);
    CHECK(jaw.framesPerUs == Approx(1.5e-5f));

    REQUIRE(jaw.positions.size() == 3);
    CHECK(jaw.positions[0].timeUs == 0);
    CHECK(jaw.positions[0].value.x == Approx(1.0f));
    CHECK(jaw.positions[0].value.z == Approx(3.0f));
    CHECK(jaw.positions[1].timeUs == 400000);
    CHECK(jaw.positions[1].value.x == Approx(-1.5f));
    CHECK(jaw.positions[1].value.y == Approx(0.25f));
    CHECK(jaw.positions[2].timeUs == 799992);
    CHECK(jaw.positions[2].value.z == Approx(6.0f));

    REQUIRE(jaw.rotations.size() == 9);
    CHECK(jaw.rotations[0].x == 0.0f);
    CHECK(jaw.rotations[0].w == 1.0f);
    CHECK(jaw.rotations[1].x == 1.0f);
    CHECK(jaw.rotations[1].w == 0.0f);

    // frame 2 reads its sign from bit 2 of the first byte, LSB first; an
    // MSB-first reading would leave both restored w components positive
    const f32 half = 16384.0f / 32767.0f;
    CHECK(jaw.rotations[2].x == Approx(half));
    CHECK(jaw.rotations[2].w == Approx(-std::sqrt(1.0f - half * half)));
    CHECK(jaw.rotations[3].y == Approx(-half));
    CHECK(jaw.rotations[3].w == Approx(std::sqrt(1.0f - half * half)));

    const f64 third = 11585.0 / 32767.0;
    CHECK(jaw.rotations[8].x == Approx(third));
    CHECK(jaw.rotations[8].z == Approx(third));
    CHECK(jaw.rotations[8].w == Approx(-std::sqrt(1.0 - 3.0 * third * third)));

    for (const Quat& q : jaw.rotations) {
        CHECK(norm(q) == Approx(1.0).margin(1e-6));
    }

    const geometry::BoneTrack& still = animation.tracks[1];
    CHECK(still.bone == "Extra");
    CHECK(still.positions.empty());
    CHECK(still.rotations.empty());
}

TEST_CASE("GeometryLoader reads an animation without the fps field", "[geometry]")
{
    AnimationOptions options = clipOptions();
    options.hasFps = false;

    Result<geometry::Animation> result = load(options);
    REQUIRE(result);
    CHECK_FALSE(result->fps.has_value());
    CHECK(result->tracks.size() == 2);
    CHECK(result->tracks[0].framesPerUs == Approx(1.5e-5f));
}

TEST_CASE("GeometryLoader rejects broken animation tracks", "[geometry]")
{
    AnimationOptions options = clipOptions();

    SECTION("the rotation blob is off the six byte grid")
    {
        options.tracks[0].rotationPadding = 3;

        Result<geometry::Animation> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("rotation buffer holds") != std::string::npos);
    }

    SECTION("the rotation counter disagrees with the blob")
    {
        options.tracks[0].declaredRotations = 8;

        Result<geometry::Animation> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("rotation buffer holds") != std::string::npos);
    }

    SECTION("the sign bit array is short")
    {
        options.tracks[0].signBytes = 1; // nine frames need two bytes

        Result<geometry::Animation> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("sign bit array holds") != std::string::npos);
    }

    SECTION("the position counter disagrees with the blob")
    {
        options.tracks[0].declaredPositions = 2;

        Result<geometry::Animation> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("position buffer holds") != std::string::npos);
    }

    SECTION("a position key goes back in time")
    {
        options.tracks[0].positions[1].timeUs = 900000;

        Result<geometry::Animation> result = load(options);
        REQUIRE_FALSE(result);
        CHECK(result.error().message.find("goes back in time") != std::string::npos);
    }
}

TEST_CASE("GeometryLoader reads a track without the frame scale", "[geometry]")
{
    // a handful of tracks of the game are static: duration zero, one frame,
    // empty scale blocks in 22 and 23 and no scale in 24 or 25 either
    AnimationOptions options = clipOptions();
    options.tracks[0].dropScale = true;
    options.tracks[0].durationUs = 0;
    options.tracks[0].positions = {{0, 1.0f, 2.0f, 3.0f}};
    options.tracks[0].rotations = {{16384, 0, 0, true}};

    Result<geometry::Animation> result = load(options);
    REQUIRE(result);
    const geometry::BoneTrack& track = result->tracks[0];
    CHECK(track.durationUs == 0);
    CHECK(track.framesPerUs == 0.0f);
    REQUIRE(track.positions.size() == 1);
    REQUIRE(track.rotations.size() == 1);
    CHECK(track.rotations[0].w < 0.0f); // the sign bit still applies
}

TEST_CASE("bind matches tracks to bones by name", "[geometry]")
{
    ModelOptions model;
    model.bones = test::boneChain(3); // Bone0, Bone1, Bone2
    model.animationChunks = {"[]ANIM\\1"};

    AnimationOptions clip = clipOptions();
    clip.tracks[0].bone = "Bone1";
    clip.tracks[1].bone = "Nose"; // no such bone: ignored, not an error
    TrackOptions root = clip.tracks[1];
    root.bone = "Bone0";
    clip.tracks.push_back(root);

    Result<container::Pack> pack =
        container::Pack::fromMemory(test::packOf({test::modelRecord(model), test::animationRecord(clip)}, "Anims"));
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    Result<geometry::Model> loaded = loader.loadModel(model.chunk);
    REQUIRE(loaded);
    REQUIRE(loaded->hasSkeleton());
    REQUIRE(loaded->animations.size() == 1);
    CHECK(loaded->animations[0] == "[TEST]ANIM\\1"); // "[]" took the namespace of the model

    Result<geometry::Animation> animation = loader.loadAnimation(loaded->animations[0]);
    REQUIRE(animation);
    const std::vector<int> bones = geometry::bind(*animation, *loaded->skeleton);
    REQUIRE(bones.size() == 3);
    CHECK(bones[0] == 1);
    CHECK(bones[1] == -1);
    CHECK(bones[2] == 0);
}

// ------------------------------------------------------------ the whole game

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

} // namespace

TEST_CASE("every animation of the installation parses", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    size_t animations = 0;
    size_t noFps = 0; // records without field 30
    size_t tracks = 0;
    size_t positionKeys = 0;
    size_t rotationFrames = 0;
    size_t tracksWithRotations = 0;
    size_t tracksNoPositions = 0; // tracks without a single position key
    size_t tracksNoScale = 0;     // no scale stored anywhere in the track
    size_t staticNoScale = 0;     // of those: duration zero and at most one frame
    size_t badNorm = 0;           // |quaternion| off unit by more than 1e-5
    size_t jumps = 0;             // consecutive frames more than 90 degrees apart
    size_t antipodal = 0;         // consecutive frames storing q and -q
    size_t scaleOffFps = 0;       // track scale differs from the record fps by over 1%
    size_t formulaMatch = 0;      // frames == round(track duration * scale) + 1
    size_t formulaShort = 0;      // fewer frames than the scale formula says
    size_t formulaLong = 0;       // more frames than the scale formula says
    size_t formulaShortFps = 0;   // of the short ones: the same formula with the record fps hits

    size_t animationRefs = 0; // field 36 references over all models
    size_t refsResolved = 0;  // those naming a record of their own pack
    size_t trackMatched = 0;  // track name found among the bones of the model
    size_t trackNoBonePlain = 0;
    size_t trackNoBoneIkFk = 0;

    const geometry::Skeleton kNoSkeleton;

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
        for (const container::AssetRecord* record : loader.animations()) {
            INFO(record->chunk);
            Result<geometry::Animation> result = loader.loadAnimation(record->chunk);
            INFO((result ? std::string() : result.error().message));
            REQUIRE(result);
            const geometry::Animation& animation = *result;

            ++animations;
            noFps += animation.fps.has_value() ? 0 : 1;
            tracks += animation.tracks.size();
            for (const geometry::BoneTrack& track : animation.tracks) {
                positionKeys += track.positions.size();
                rotationFrames += track.rotations.size();

                if (track.framesPerUs == 0.0f) {
                    ++tracksNoScale;
                    staticNoScale += track.durationUs == 0 && track.rotations.size() <= 1 ? 1 : 0;
                } else if (animation.fps) {
                    const f32 fps = *animation.fps;
                    scaleOffFps += std::abs(track.framesPerUs * 1e6f - fps) > 0.01f * fps ? 1 : 0;
                }
                tracksNoPositions += track.positions.empty() ? 1 : 0;
                if (track.rotations.empty()) {
                    continue;
                }
                ++tracksWithRotations;
                if (track.framesPerUs > 0.0f) {
                    const i64 expected = std::llround(static_cast<f64>(track.durationUs) * track.framesPerUs) + 1;
                    const i64 stored = static_cast<i64>(track.rotations.size());
                    formulaMatch += stored == expected ? 1 : 0;
                    formulaShort += stored < expected ? 1 : 0;
                    formulaLong += stored > expected ? 1 : 0;
                    if (stored < expected && animation.fps) {
                        const i64 fpsExpected =
                            std::llround(static_cast<f64>(track.durationUs) * *animation.fps / 1e6) + 1;
                        formulaShortFps += stored == fpsExpected ? 1 : 0;
                    }
                }

                for (size_t i = 0; i < track.rotations.size(); ++i) {
                    badNorm += std::abs(norm(track.rotations[i]) - 1.0) > 1e-5 ? 1 : 0;
                    if (i > 0) {
                        const f64 d = dot(track.rotations[i - 1], track.rotations[i]);
                        jumps += std::abs(d) < 0.7071 ? 1 : 0;
                        antipodal += d < -0.999 ? 1 : 0;
                    }
                }
            }
        }

        // tracks resolve to bones by name through the models naming the clip
        for (const container::AssetRecord* record : loader.models()) {
            INFO(record->chunk);
            Result<geometry::Model> model = loader.loadModel(record->chunk);
            REQUIRE(model);
            animationRefs += model->animations.size();
            for (const std::string& chunk : model->animations) {
                if (!pack->findRecord(chunk)) {
                    continue; // the record lives in another pack
                }
                ++refsResolved;
                Result<geometry::Animation> animation = loader.loadAnimation(chunk);
                REQUIRE(animation);
                const geometry::Skeleton& skeleton = model->skeleton ? *model->skeleton : kNoSkeleton;
                const std::vector<int> bones = geometry::bind(*animation, skeleton);
                for (size_t i = 0; i < bones.size(); ++i) {
                    if (bones[i] >= 0) {
                        ++trackMatched;
                    } else {
                        const std::string& name = animation->tracks[i].bone;
                        const bool ikfk = name.size() > 3 && (name.compare(name.size() - 3, 3, "_IK") == 0 ||
                                                              name.compare(name.size() - 3, 3, "_FK") == 0);
                        trackNoBoneIkFk += ikfk ? 1 : 0;
                        trackNoBonePlain += ikfk ? 0 : 1;
                    }
                }
            }
        }
    }

    CHECK(animations == 2848);
    CHECK(noFps == 96);
    CHECK(tracks == 148006);
    CHECK(positionKeys == 784400);
    CHECK(rotationFrames == 5947981);
    CHECK(tracksWithRotations == 148006); // every track carries rotation frames
    CHECK(tracksNoPositions == 3994);
    CHECK(tracksNoScale == 18236);
    CHECK(staticNoScale == 18236); // every scaleless track is a static one frame pose
    CHECK(badNorm == 0);

    // the jump count confirms the LSB-first sign bits: any other reading of
    // the array multiplies it twentyfold
    CHECK(jumps == 3198);
    CHECK(antipodal == 8730);

    // scale copy 22 against the record fps; 8 more tracks of the game differ
    // only in the second copy pair (fields 23 and 25)
    CHECK(scaleOffFps == 2886);
    // the stored frame count is authoritative: it never exceeds the scale
    // formula, and where the scale disagrees with the record fps the count
    // follows the fps, not the scale
    CHECK(formulaMatch == 118268);
    CHECK(formulaShort == 11502);
    CHECK(formulaLong == 0);
    CHECK(formulaShortFps == 2880);

    CHECK(animationRefs == 542);
    CHECK(refsResolved == 427);
    CHECK(trackMatched == 16844);
    CHECK(trackNoBonePlain == 4130);
    CHECK(trackNoBoneIkFk == 30);
}

TEST_CASE("a clip whose track scale disagrees with its fps counts frames by the fps", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Dwarf MP.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    Result<geometry::Animation> clip = loader.loadAnimation("[DWARF]ANIM\\0");
    REQUIRE(clip);
    CHECK(clip->name == "DwarfRun");
    CHECK(clip->durationUs == 733326);
    REQUIRE(clip->fps.has_value());
    CHECK(*clip->fps == Approx(15.0f).epsilon(1e-3));

    // every track stores a scale of 30 frames a second, twice the fps, and
    // 12 frames: the count the fps formula gives, not the 23 of the scale
    size_t off = 0;
    for (const geometry::BoneTrack& track : clip->tracks) {
        if (track.framesPerUs == 0.0f) {
            continue;
        }
        INFO(track.bone);
        CHECK(track.framesPerUs * 1e6f == Approx(30.0f).epsilon(1e-3));
        const i64 byFps = std::llround(static_cast<f64>(track.durationUs) * *clip->fps / 1e6) + 1;
        const i64 byScale = std::llround(static_cast<f64>(track.durationUs) * track.framesPerUs) + 1;
        CHECK(static_cast<i64>(track.rotations.size()) == byFps);
        CHECK(byScale > byFps);
        ++off;
    }
    CHECK(off == 52);

    // posing halfway through the clip picks a frame of its own; on the scale
    // the index would already be past the last frame and clamp onto it
    Result<geometry::Model> model = loader.loadModel("[DWARF]OBJ\\0");
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    const std::vector<int> bones = geometry::bind(*clip, *model->skeleton);
    const std::vector<Mat4> half = geometry::poseSkeleton(*model->skeleton, *clip, bones, 366663);
    const std::vector<Mat4> last = geometry::poseSkeleton(*model->skeleton, *clip, bones, 733326);
    f32 difference = 0.0f;
    for (size_t b = 0; b < half.size(); ++b) {
        for (int i = 0; i < 16; ++i) {
            difference = std::max(difference, std::abs(half[b].m[i] - last[b].m[i]));
        }
    }
    CHECK(difference > 1e-3f);
}

TEST_CASE("a clip without the fps field is read on the scale of its tracks", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Bobo Bird.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);
    Result<geometry::Animation> clip = loader.loadAnimation("[BOBOBIRD]ANIM\\5");
    REQUIRE(clip);
    CHECK(clip->name == "HITpose");
    CHECK_FALSE(clip->fps.has_value());
    CHECK(clip->durationUs == 33333);
    REQUIRE(clip->tracks.size() == 37);
    // a single pose: one frame on every track, although the scale formula
    // would allow two over the 33 333 us; the stored count is what counts
    for (const geometry::BoneTrack& track : clip->tracks) {
        INFO(track.bone);
        CHECK(track.framesPerUs * 1e6f == Approx(30.0f).epsilon(1e-3));
        CHECK(track.rotations.size() == 1);
    }
    Result<geometry::Model> model = loader.loadModel("[BOBOBIRD]OBJ\\0");
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    const std::vector<Mat4> posed =
        geometry::poseSkeleton(*model->skeleton, *clip, geometry::bind(*clip, *model->skeleton), 33333);
    CHECK(posed.size() == model->skeleton->bones.size());
}

TEST_CASE("the Run animation of the Beetle binds to its skeleton", "[geometry][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }

    Result<container::Pack> pack = container::Pack::open(root / "Resources" / "Character Beetle.prp");
    REQUIRE(pack);
    const geometry::GeometryLoader loader(*pack);

    Result<geometry::Model> model = loader.loadModel("[FIRE_BEETLE]OBJ\\10");
    REQUIRE(model);
    REQUIRE(model->hasSkeleton());
    CHECK(std::find(model->animations.begin(), model->animations.end(), "[FIRE_BEETLE]ANIM\\1") !=
          model->animations.end());

    Result<geometry::Animation> animation = loader.loadAnimation("[FIRE_BEETLE]ANIM\\1");
    REQUIRE(animation);
    CHECK(animation->name == "Run");
    CHECK(animation->durationUs == 799992);
    REQUIRE(animation->fps.has_value());
    CHECK(*animation->fps == Approx(15.0f).epsilon(1e-3));
    REQUIRE(animation->tracks.size() == 39);

    // every track of the Run drives a bone of the Beetle
    const std::vector<int> bones = geometry::bind(*animation, *model->skeleton);
    for (size_t i = 0; i < bones.size(); ++i) {
        INFO(animation->tracks[i].bone);
        CHECK(bones[i] >= 0);
    }

    const geometry::BoneTrack& jaw = animation->tracks[0];
    CHECK(jaw.bone == "L_jaw");
    CHECK(jaw.durationUs == 799992);
    CHECK(jaw.framesPerUs == Approx(1.5e-5f).epsilon(1e-3));
    REQUIRE(jaw.positions.size() == 1);
    CHECK(jaw.positions[0].timeUs == 799992);
    CHECK(jaw.positions[0].value.x == Approx(0.10189f).epsilon(1e-3));
    CHECK(jaw.rotations.size() == 13);
}
