// The clock of a cutscene track: the camera, the line, the fade and the shake
// on screen at a time, and the events that fire between two times. The
// synthetic case builds a track in memory; the [game] one plays the troll of
// the Slave Camp against its cameras and its spoken line.

#include <th/export/cutscene_clock.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/map/map.hpp>
#include <th/text/localisation.hpp>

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

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

map::CutsceneEvent timed(u8 recordClass, f32 time, std::string name)
{
    map::CutsceneEvent event;
    event.recordClass = recordClass;
    event.hasTime = true;
    event.time = time;
    event.name = std::move(name);
    return event;
}

map::CutsceneEvent camera(f32 time, u32 id, std::string name)
{
    map::CutsceneEvent event = timed(map::cutsceneEvent::kCamera, time, std::move(name));
    event.cameraId = id;
    return event;
}

map::CutsceneEvent line(f32 time, std::string key)
{
    map::CutsceneEvent event = timed(map::cutsceneEvent::kDialogue, time, "Dialogue");
    event.subject = std::move(key);
    return event;
}

map::CutsceneEvent fade(u8 recordClass, f32 time, f32 duration, u32 color)
{
    map::CutsceneEvent event = timed(recordClass, time, "Fade");
    event.duration = duration;
    event.color = color;
    return event;
}

/// A track that touches every rule of the clock: a camera without a time,
/// three cuts at one time (the last naming a camera the map does not carry),
/// a fade out into a fade in, a line with a voice length and one without, a
/// shake that leaves its duration out, and an end point at 8 s.
map::CutsceneTrack syntheticTrack()
{
    map::CutsceneTrack track;
    map::CutsceneEvent first;
    first.recordClass = map::cutsceneEvent::kCamera;
    first.cameraId = 1;
    first.name = "Cam_start";
    track.events.push_back(first);                                                   // 0
    track.events.push_back(timed(map::cutsceneEvent::kScript, 0.5f, "Script"));      // 1
    track.events.push_back(fade(map::cutsceneEvent::kFadeOut, 1.0f, 0.5f, 0));       // 2
    track.events.push_back(line(1.5f, "SCENE@10@10"));                               // 3
    track.events.push_back(fade(map::cutsceneEvent::kFadeIn, 1.5f, 0.5f, 0xFFFFFF)); // 4
    track.events.push_back(camera(1.5f, 2, "Cam_two"));                              // 5
    track.events.push_back(camera(1.5f, 3, "Cam_missing"));                          // 6
    track.events.push_back(timed(map::cutsceneEvent::kShake, 2.0f, "Shake"));        // 7
    track.events.push_back(line(4.0f, "SCENE@10@20"));                               // 8
    track.events.push_back(camera(4.0f, 1, "Cam_back"));                             // 9
    track.events.push_back(timed(map::cutsceneEvent::kEnd, 8.0f, "End Point"));      // 10
    return track;
}

map::Map twoCameras()
{
    map::Map m;
    for (const u32 id : {1u, 2u}) {
        map::MapCamera cam;
        cam.id = id;
        cam.name = "CAM" + std::to_string(id);
        // camera 1 at the origin looking along z, camera 2 ten units along x
        // looking along x
        cam.position = id == 1 ? Vec3{0.0f, 0.0f, 0.0f} : Vec3{10.0f, 0.0f, 0.0f};
        cam.forward = id == 1 ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
        cam.hasTransform = true;
        m.cameras.push_back(cam);
    }
    return m;
}

size_t indexOf(const exporter::CutsceneCue* cue)
{
    REQUIRE(cue != nullptr);
    return cue->index;
}

} // namespace

TEST_CASE("the clock of a track picks the camera, the line, the fade and the shake of a time", "[export]")
{
    const map::CutsceneTrack track = syntheticTrack();
    const map::Map m = twoCameras();
    const exporter::CutsceneClock clock(
        track, &m, [](const map::CutsceneEvent& event) { return event.subject == "SCENE@10@10" ? 2.0f : 0.0f; });
    REQUIRE(clock.cues().size() == 11);
    CHECK(clock.length() == Approx(8.0f));

    // an event without a time starts at zero
    const exporter::CutsceneMoment start = clock.at(0.0f);
    CHECK(indexOf(start.camera) == 0);
    CHECK(start.line == nullptr);
    CHECK(start.fade == nullptr);
    CHECK(start.cover == 0.0f);
    CHECK(indexOf(start.current) == 0);

    // halfway through the fade out
    const exporter::CutsceneMoment fading = clock.at(1.25f);
    CHECK(indexOf(fading.fade) == 2);
    CHECK(fading.cover == Approx(0.5f));
    CHECK(fading.coverColor == 0u);
    CHECK(indexOf(fading.current) == 2);

    // three cuts at 1.5 s: the last of them names a camera the map lacks, so
    // the one before it holds; the fade in starts covered, in its own colour
    const exporter::CutsceneMoment cut = clock.at(1.5f);
    CHECK(indexOf(cut.camera) == 5);
    CHECK(indexOf(cut.line) == 3);
    CHECK(indexOf(cut.fade) == 4);
    CHECK(cut.cover == Approx(1.0f));
    CHECK(cut.coverColor == 0xFFFFFFu);
    CHECK(indexOf(cut.current) == 6);
    CHECK(clock.at(1.75f).cover == Approx(0.5f));
    CHECK(clock.at(2.0f).cover == Approx(0.0f));

    // the shake leaves its duration out and runs the default half second
    const exporter::CutsceneMoment shaking = clock.at(2.25f);
    CHECK(indexOf(shaking.shake) == 7);
    CHECK(shaking.shakeStrength == Approx(0.5f));
    const Vec3 offset = exporter::cutsceneShakeOffset(shaking);
    CHECK((offset.x != 0.0f || offset.y != 0.0f || offset.z != 0.0f));
    CHECK(std::abs(offset.x) <= 0.05f);
    CHECK(clock.at(2.5f).shake == nullptr);
    CHECK(exporter::cutsceneShakeOffset(clock.at(2.5f)).x == 0.0f);

    // the first line runs its voice length, the second the 3 s default
    CHECK(indexOf(clock.at(3.49f).line) == 3);
    CHECK(clock.at(3.5f).line == nullptr);
    CHECK(clock.cues()[8].length == Approx(exporter::kCutsceneLineSeconds));
    CHECK(indexOf(clock.at(4.0f).line) == 8);
    CHECK(indexOf(clock.at(6.99f).line) == 8);
    CHECK(clock.at(7.0f).line == nullptr);
    CHECK(indexOf(clock.at(4.0f).camera) == 9);

    // a fade out that has run its length leaves the picture covered
    CHECK(clock.at(1.5f - 0.001f).cover == Approx(1.0f).margin(0.01));

    // between the cut at 1.5 s and the next at 4 s the eye glides from camera
    // 2 to camera 1, or holds camera 2 without the glide
    const exporter::CutsceneMoment between = clock.at(3.0f);
    CHECK(indexOf(between.camera) == 5);
    CHECK(indexOf(between.nextCamera) == 9);
    CHECK(between.glide == Approx(0.6f));
    const exporter::CutsceneEye glided = exporter::cutsceneEye(m, between, true);
    REQUIRE(glided.camera != nullptr);
    CHECK(glided.camera->id == 2);
    REQUIRE(glided.toward != nullptr);
    CHECK(glided.toward->id == 1);
    CHECK(glided.position.x == Approx(4.0f));
    CHECK(glided.forward.x == Approx(0.4f / std::sqrt(0.52f)));
    CHECK(glided.forward.z == Approx(0.6f / std::sqrt(0.52f)));
    const exporter::CutsceneEye held = exporter::cutsceneEye(m, between, false);
    CHECK(held.toward == nullptr);
    CHECK(held.position.x == Approx(10.0f));
    CHECK(held.forward.x == Approx(1.0f));
    // after the last cut there is nothing to glide to
    CHECK(clock.at(5.0f).nextCamera == nullptr);
    CHECK(exporter::cutsceneEye(m, clock.at(5.0f), true).position.x == Approx(0.0f));
    // a shake moves the eye off the camera
    CHECK(exporter::cutsceneEye(m, shaking, false).position.x != Approx(10.0f));

    // without the map every camera event counts
    const exporter::CutsceneClock blind(track);
    CHECK(indexOf(blind.at(1.5f).camera) == 6);
    CHECK(blind.cues()[3].length == Approx(exporter::kCutsceneLineSeconds));
}

TEST_CASE("the clock fires the events that start between two times, once each", "[export]")
{
    const map::CutsceneTrack track = syntheticTrack();
    const exporter::CutsceneClock clock(track);
    auto indices = [&](f32 from, f32 to) {
        std::vector<size_t> out;
        for (const exporter::CutsceneCue* cue : clock.firedBetween(from, to)) {
            out.push_back(cue->index);
        }
        return out;
    };
    CHECK(indices(0.0f, 1.5f) == std::vector<size_t>{0, 1, 2});
    CHECK(indices(1.5f, 1.6f) == std::vector<size_t>{3, 4, 5, 6});
    CHECK(indices(1.6f, 2.0f).empty());
    // the end point fires once the clock is carried past the end
    CHECK(indices(4.5f, 8.0f).empty());
    CHECK(indices(4.5f, 8.01f) == std::vector<size_t>{10});
}

TEST_CASE("a track without an end point runs to the end of its last active event", "[export]")
{
    map::CutsceneTrack track = syntheticTrack();
    track.events.back().time = 90000.0f;
    CHECK(exporter::CutsceneClock(track).length() == Approx(7.0f));
    track.events.pop_back();
    CHECK(exporter::CutsceneClock(track).length() == Approx(7.0f));
    CHECK(exporter::CutsceneClock(map::CutsceneTrack{}).length() == 0.0f);
    CHECK(exporter::CutsceneClock().at(1.0f).camera == nullptr);
}

TEST_CASE("the troll of the Slave Camp plays its cuts and its line by time", "[export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> m = map::loadMap(root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp");
    REQUIRE(m);
    const map::CutsceneBody* body = exporter::findCutsceneBody(*m, "FATTY");
    REQUIRE(body != nullptr);
    REQUIRE(body->tracks.size() == 1);

    f32 voiceSeconds = 0.0f;
    const exporter::CutsceneClock clock(body->tracks.front(), &*m, [&](const map::CutsceneEvent& event) {
        const Result<audio::AudioClip> voice = exporter::cutsceneVoice(root, event.subject);
        if (!voice) {
            return 0.0f;
        }
        voiceSeconds = static_cast<f32>(voice->durationSeconds());
        return voiceSeconds;
    });
    CHECK(clock.length() == Approx(15.0f));
    CHECK(clock.cues().size() == 35);
    // the voice of "Get us out of here!" is shorter than the 3 s default
    CHECK(voiceSeconds > 0.5f);
    CHECK(voiceSeconds < exporter::kCutsceneLineSeconds);

    // 1.5 s: the line is up, the fade in starts from black, and the camera is
    // still the first one: the cut to the second troll camera is written a
    // millisecond later, at 1.501 s
    const exporter::CutsceneMoment early = clock.at(1.5f);
    REQUIRE(early.camera != nullptr);
    CHECK(early.camera->event->name == "Cam_1");
    const map::MapCamera* shot = exporter::findMapCamera(*m, early.camera->event->cameraId);
    REQUIRE(shot != nullptr);
    CHECK(shot->name == "C_CAM_TROLL1");
    const exporter::CutsceneMoment cut = clock.at(1.502f);
    REQUIRE(cut.camera != nullptr);
    CHECK(cut.camera->event->name == "Cam_3");
    shot = exporter::findMapCamera(*m, cut.camera->event->cameraId);
    REQUIRE(shot != nullptr);
    CHECK(shot->name == "C_CAM_TROLL2");
    REQUIRE(early.line != nullptr);
    CHECK(early.line->event->subject == "D1_SD1_WorkCamp@200@30");
    CHECK(early.line->length == Approx(voiceSeconds));
    CHECK(early.cover == Approx(1.0f));
    CHECK(clock.at(2.0f).cover == Approx(0.0f));
    CHECK(clock.at(1.5f + voiceSeconds).line == nullptr);

    // 4.0 s: the cut to the fifth troll camera
    const exporter::CutsceneMoment later = clock.at(4.0f);
    REQUIRE(later.camera != nullptr);
    CHECK(later.camera->event->name == "Cam_6");
    shot = exporter::findMapCamera(*m, later.camera->event->cameraId);
    REQUIRE(shot != nullptr);
    CHECK(shot->name == "C_CAM_TROLL5");
    CHECK(later.line == nullptr);

    // between 1.501 s and 4 s the eye glides from the second troll camera to
    // the fifth; from 4 s to 8 s the next event names the fifth again: a hold
    const exporter::CutsceneEye midway = exporter::cutsceneEye(*m, clock.at(2.75f), true);
    REQUIRE(midway.camera != nullptr);
    REQUIRE(midway.toward != nullptr);
    CHECK(midway.camera->name == "C_CAM_TROLL2");
    CHECK(midway.toward->name == "C_CAM_TROLL5");
    CHECK(midway.position.x > midway.camera->position.x);
    CHECK(midway.position.x < midway.toward->position.x);
    const exporter::CutsceneEye hold = exporter::cutsceneEye(*m, clock.at(6.0f), true);
    REQUIRE(hold.camera != nullptr);
    CHECK(hold.camera == hold.toward);
    CHECK(hold.position.x == Approx(hold.camera->position.x));

    // the four shakes leave their duration out and run the default
    size_t shakes = 0;
    for (const exporter::CutsceneCue& cue : clock.cues()) {
        if (cue.event->recordClass == map::cutsceneEvent::kShake) {
            ++shakes;
            CHECK(cue.length == Approx(exporter::kCutsceneShakeSeconds));
        }
    }
    CHECK(shakes == 4);
    CHECK(clock.at(1.7f).shake != nullptr);

    // the text of the line, through the same resolver the panel shows
    Result<text::LocalizationIndex> tables = text::LocalizationIndex::build(root);
    REQUIRE(tables);
    exporter::CutsceneContext context;
    context.map = &*m;
    context.strings = &*tables;
    context.gameRoot = root;
    const exporter::CutsceneEventView view = exporter::viewCutsceneEvent(context, *early.line->event);
    CHECK(view.text == "Get us out of here!");
    CHECK(view.actor == "CAGED_SLAVE_3");
}
