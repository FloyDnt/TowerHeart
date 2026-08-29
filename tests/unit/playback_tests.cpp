// Playback clock of the model viewer: time to frames, speed, looping and the
// bone palettes that come out. Synthetic data only, so these run anywhere -
// the controller touches neither the installation nor OpenGL.

#include <th/render/playback.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace th;

namespace {

constexpr f32 kFps = 15.0f;
constexpr u64 kDurationUs = 1000000; // 16 frames on the 15 fps grid

geometry::Skeleton twoBoneSkeleton()
{
    geometry::Skeleton skeleton;
    geometry::Bone root;
    root.name = "Root";
    root.skinId = 0;
    skeleton.bones.push_back(root);

    geometry::Bone arm;
    arm.name = "Arm";
    arm.skinId = 1;
    arm.parent = 0;
    arm.translation = Vec3{1.0f, 0.0f, 0.0f};
    arm.localRest.at(3, 0) = 1.0f;
    skeleton.bones.push_back(arm);
    return skeleton;
}

/// A clip that turns the second bone a step per frame and walks it along x, so
/// that two different times give two different poses.
std::shared_ptr<const geometry::Animation> spinClip(bool storeFps = true)
{
    auto clip = std::make_shared<geometry::Animation>();
    clip->chunk = "[TEST]ANIM\\1";
    clip->name = "Spin";
    clip->durationUs = kDurationUs;
    if (storeFps) {
        clip->fps = kFps;
    }

    geometry::BoneTrack arm;
    arm.bone = "Arm";
    arm.durationUs = kDurationUs;
    arm.framesPerUs = kFps / 1e6f;
    arm.positions.push_back(geometry::PositionKey{0, Vec3{1.0f, 0.0f, 0.0f}});
    arm.positions.push_back(geometry::PositionKey{static_cast<u32>(kDurationUs), Vec3{2.0f, 0.0f, 0.0f}});
    for (int i = 0; i < 16; ++i) {
        const f32 angle = static_cast<f32>(i) * 0.2f;
        arm.rotations.push_back(Quat{0.0f, std::sin(angle * 0.5f), 0.0f, std::cos(angle * 0.5f)});
    }
    clip->tracks.push_back(arm);

    // a name this skeleton does not own: shared clips drive more bones than a
    // model has, and those tracks are ignored
    geometry::BoneTrack ghost = arm;
    ghost.bone = "Tail";
    clip->tracks.push_back(ghost);
    return clip;
}

/// One skinned part over both bones and one part without a palette.
std::shared_ptr<render::ModelScene> sceneWithClip(std::shared_ptr<const geometry::Animation> clip)
{
    auto scene = std::make_shared<render::ModelScene>();
    scene->model.name = "Synthetic";
    scene->model.skeleton = twoBoneSkeleton();
    if (clip) {
        scene->animations.push_back(std::move(clip));
    }

    auto skinned = std::make_shared<geometry::Mesh>();
    skinned->skinIds = {0, 1};
    skinned->inverseBind = {Mat4{}, Mat4{}};
    render::ModelPart body;
    body.name = "body";
    body.mesh = skinned;
    body.skinned = true;
    body.drawable = true;
    scene->parts.push_back(std::move(body));

    auto rigid = std::make_shared<geometry::Mesh>();
    render::ModelPart prop;
    prop.name = "prop";
    prop.mesh = rigid;
    prop.drawable = true;
    scene->parts.push_back(std::move(prop));
    return scene;
}

/// Largest absolute difference between two palettes of the same size.
f32 paletteDelta(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b)
{
    REQUIRE(a.size() == b.size());
    f32 worst = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                worst = std::max(worst, std::abs(a[i][column][row] - b[i][column][row]));
            }
        }
    }
    return worst;
}

} // namespace

TEST_CASE("a clip reports the frames of its own rate", "[render][playback]")
{
    const std::shared_ptr<const geometry::Animation> clip = spinClip();
    CHECK(render::clipFps(*clip) == kFps);
    // round(duration * fps / 1e6) + 1
    CHECK(render::clipFrameCount(*clip) == 16);

    // the 96 records of the game without an fps field fall back to the scale
    // of the first timed track, the way poseSkeleton does
    const std::shared_ptr<const geometry::Animation> noFps = spinClip(false);
    CHECK(render::clipFps(*noFps) == kFps);
    CHECK(render::clipFrameCount(*noFps) == 16);

    const geometry::Animation empty;
    CHECK(render::clipFps(empty) == 0.0f);
    CHECK(render::clipFrameCount(empty) == 1);
}

TEST_CASE("a player without a clip holds the rest pose", "[render][playback]")
{
    render::AnimationPlayer player;
    CHECK(player.clipCount() == 0);
    CHECK(player.current() == nullptr);
    CHECK_FALSE(player.advance(1000));

    player.setModel(sceneWithClip(spinClip()));
    CHECK(player.clipCount() == 1);
    CHECK(player.selectedClip() == -1);
    CHECK(player.frameCount() == 1);
    CHECK(player.worlds().size() == 2);
    // the rest pose is already posed: a skinned part has its palette, the
    // other part has none
    CHECK(player.palette(0).size() == 2);
    CHECK(player.palette(1).empty());
    CHECK(player.palette(9).empty());
    // playing nothing costs nothing
    player.setPlaying(true);
    CHECK_FALSE(player.advance(16000));
}

TEST_CASE("selecting a clip binds its tracks by bone name", "[render][playback]")
{
    render::AnimationPlayer player;
    player.setModel(sceneWithClip(spinClip()));
    player.selectClip(0);

    CHECK(player.selectedClip() == 0);
    CHECK(player.current() != nullptr);
    CHECK(player.trackCount() == 2);
    CHECK(player.boundTracks() == 1); // the track of the bone this skeleton misses is ignored
    CHECK(player.frameCount() == 16);
    CHECK(player.durationUs() == kDurationUs);
    CHECK(player.timeUs() == 0);
    CHECK_FALSE(player.playing());

    CHECK(player.findClip("spin") == 0); // the name of a --play switch, in any case
    CHECK(player.findClip("Walk") == -1);

    player.selectClip(-1);
    CHECK(player.current() == nullptr);
    CHECK(player.frameCount() == 1);
}

TEST_CASE("the slider seeks a frame and the clock lands on it", "[render][playback]")
{
    render::AnimationPlayer player;
    player.setModel(sceneWithClip(spinClip()));
    player.selectClip(0);

    for (u32 frame = 0; frame < player.frameCount(); ++frame) {
        INFO("frame " << frame);
        player.seekFrame(frame);
        CHECK(player.timeUs() == static_cast<u64>(std::llround(frame * 1e6 / static_cast<f64>(kFps))));
        CHECK(player.frame() == frame);
    }
    // the golden frame of the reference: five frames at 15 fps
    player.seekFrame(5);
    CHECK(player.timeUs() == 333333);

    // a seek past the end clamps into the clip and a repeated seek is no move
    CHECK(player.seek(kDurationUs * 4));
    CHECK(player.timeUs() == kDurationUs);
    CHECK(player.frame() == player.frameCount() - 1);
    CHECK_FALSE(player.seek(kDurationUs));
}

TEST_CASE("the clock runs at the playback speed", "[render][playback]")
{
    render::AnimationPlayer player;
    player.setModel(sceneWithClip(spinClip()));
    player.selectClip(0);
    player.setPlaying(true);

    player.setSpeed(0.5f);
    CHECK(player.advance(200000));
    CHECK(player.timeUs() == 100000);

    player.setSpeed(2.0f);
    CHECK(player.advance(200000));
    CHECK(player.timeUs() == 500000);

    // a standing clock repaints nothing: no speed, no step, no move
    player.setSpeed(0.0f);
    CHECK_FALSE(player.advance(200000));
    CHECK(player.timeUs() == 500000);
    player.setSpeed(1.0f);
    CHECK_FALSE(player.advance(0));

    player.setPlaying(false);
    CHECK_FALSE(player.advance(200000));
    CHECK(player.timeUs() == 500000);
}

TEST_CASE("a looping clip wraps at its duration", "[render][playback]")
{
    render::AnimationPlayer player;
    player.setModel(sceneWithClip(spinClip()));
    player.selectClip(0);
    player.setLooping(true);
    player.setPlaying(true);

    player.seek(900000);
    CHECK(player.advance(200000));
    CHECK(player.timeUs() == 100000);
    CHECK(player.playing());

    // several turns in one step land on the same place as one turn
    player.seek(900000);
    CHECK(player.advance(200000 + 3 * kDurationUs));
    CHECK(player.timeUs() == 100000);
}

TEST_CASE("a clip that does not loop stops on its last frame", "[render][playback]")
{
    render::AnimationPlayer player;
    player.setModel(sceneWithClip(spinClip()));
    player.selectClip(0);
    player.setLooping(false);
    player.setPlaying(true);

    player.seek(900000);
    CHECK(player.advance(200000));
    CHECK(player.timeUs() == kDurationUs);
    CHECK(player.frame() == player.frameCount() - 1);
    CHECK_FALSE(player.playing());
    CHECK_FALSE(player.advance(200000));

    // playing again from the end starts the clip over
    player.setPlaying(true);
    CHECK(player.timeUs() == 0);
    CHECK(player.playing());
}

TEST_CASE("the palettes follow the clock", "[render][playback]")
{
    render::AnimationPlayer player;
    player.setModel(sceneWithClip(spinClip()));
    const std::vector<glm::mat4> rest = player.palette(0);

    player.selectClip(0);
    const std::vector<glm::mat4> first = player.palette(0);
    player.seekFrame(5);
    const std::vector<glm::mat4> fifth = player.palette(0);
    player.seekFrame(12);
    const std::vector<glm::mat4> twelfth = player.palette(0);

    CHECK(first.size() == 2);
    CHECK(paletteDelta(first, fifth) > 0.01f);
    CHECK(paletteDelta(fifth, twelfth) > 0.01f);
    // frame 0 of this clip turns nothing yet, so it stands on the rest pose
    CHECK(paletteDelta(rest, first) < 1e-6f);
    // the part without a palette stays without one whatever the clock does
    CHECK(player.palette(1).empty());

    // between two rotation frames the positions still interpolate, so the pose
    // keeps moving and the viewport keeps having something to repaint
    player.setPlaying(true);
    const u64 sixth = player.timeUs();
    CHECK(player.advance(4000));
    CHECK(player.timeUs() == sixth + 4000);
    CHECK(paletteDelta(twelfth, player.palette(0)) > 0.0f);
}
