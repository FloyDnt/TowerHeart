// The resolved timeline of a cutscene body: the rows the cutscene command
// prints and the Cutscenes panel shows. The synthetic case builds a map with
// one body of its own; the [game] ones read the timeline of the troll of the
// Slave Camp and the two kinds of reference the game leaves dangling.

#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/map/map.hpp>
#include <th/text/localisation.hpp>

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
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

/// The string tables of the installation, read once for the whole file.
const text::LocalizationIndex& tables()
{
    static const text::LocalizationIndex built = [] {
        Result<text::LocalizationIndex> result = text::LocalizationIndex::build(gameRoot());
        if (!result) {
            FAIL(result.error().message);
        }
        return std::move(*result);
    }();
    return built;
}

Bytes u32Bytes(u32 value)
{
    ByteWriter w;
    w.u32v(value);
    return w.take();
}

Bytes f32Bytes(f32 value)
{
    ByteWriter w;
    w.f32v(value);
    return w.take();
}

Bytes vec3Bytes(f32 x, f32 y, f32 z)
{
    ByteWriter w;
    w.f32v(x);
    w.f32v(y);
    w.f32v(z);
    return w.take();
}

Bytes record(const std::array<u8, 4>& flag, const ListBuilder& fields)
{
    ByteWriter w;
    for (const u8 b : flag) {
        w.u8v(b);
    }
    w.bytes(fields.build());
    return w.take();
}

Bytes event(u8 recordClass, const ListBuilder& fields)
{
    return record({recordClass, 6, 70, 0}, fields);
}

/// The `list { 1 -> list of records }` wrapper of a block of the main list.
Bytes wrapped(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (u32 i = 0; i < records.size(); ++i) {
        inner.add(i, records[i]);
    }
    return ListBuilder().add(1, inner.build()).build();
}

Bytes ref(u32 id)
{
    return ListBuilder().add(10, u32Bytes(id)).build();
}

Bytes pair(std::string_view chunk, std::string_view name)
{
    return ListBuilder().add(20, chunk).add(21, name).build();
}

/// The {21 source, 22 size, 23 byte code} block of a Lua chunk.
Bytes chunkBlock(std::string_view sourceLine)
{
    ByteWriter source;
    source.i32v(1);
    source.i32v(static_cast<i32>(sourceLine.size()));
    source.bytes(ByteSpan(reinterpret_cast<const u8*>(sourceLine.data()), sourceLine.size()));
    const Bytes code = {0x1b, 'L', 'u', 'a', 0x50};
    return ListBuilder()
        .add(21, source.buffer())
        .add(22, u32Bytes(static_cast<u32>(code.size())))
        .add(23, code)
        .build();
}

Bytes mapFileOf(const ListBuilder& main)
{
    ByteWriter w;
    w.bytes(ByteSpan(reinterpret_cast<const u8*>("OMP\0"), 4));
    w.i32v(0x24);
    w.i32v(0);
    w.i32v(20);
    w.u8v(3);
    w.u8v(0);
    w.u8v(70);
    w.u8v(0);
    while (w.buffer().size() < 0x2B) {
        w.u8v(0);
    }
    w.bytes(ListBuilder().add(20, u32Bytes(8)).add(21, u32Bytes(8)).add(30, std::string_view("Test Map")).build());
    w.bytes(main.build());
    return w.take();
}

Bytes terrainBlock()
{
    Bytes grid(8 * 8 * 4, 0);
    return ListBuilder().add(30, u32Bytes(8)).add(31, u32Bytes(8)).add(33, grid).build();
}

Bytes groupsBlock()
{
    ListBuilder fields;
    fields.add(31, std::string_view("BASE"));
    fields.add(32, wrapped({}));
    ListBuilder inner;
    inner.add(0, record({9, 0, 70, 0}, fields));
    return ListBuilder().add(20, ListBuilder().add(1, inner.build()).build()).build();
}

/// A head every event carries: its time, its label and its place.
ListBuilder head(f32 time, std::string_view label, u32 order)
{
    ListBuilder fields;
    fields.add(20, f32Bytes(time));
    fields.add(21, label);
    fields.add(22, u32Bytes(order));
    return fields;
}

/// A map with one camera, one script and one body whose track carries an
/// event of every class the view has something to say about.
Bytes testMap()
{
    ListBuilder camera;
    camera.add(10, u32Bytes(65639));
    camera.add(12, std::string_view("C_CAM_TROLL1"));
    camera.add(20, vec3Bytes(243.0f, 20.0f, 249.0f));
    camera.add(21, vec3Bytes(0.0f, 0.0f, 1.0f));
    camera.add(22, vec3Bytes(0.0f, 1.0f, 0.0f));

    ListBuilder script;
    script.add(10, u32Bytes(501));
    script.add(30, ListBuilder().add(21, chunkBlock("StopCutscene()")).build());

    ListBuilder init;
    init.add(21, std::string_view("Init"));
    init.add(30, chunkBlock("Enable(\"SUBGATE\")\nWait(1)"));
    ListBuilder shot = head(1.5f, "Cam_1", 2);
    shot.add(30, ref(65639));
    ListBuilder dangling = head(1.6f, "Camera Position", 4);
    dangling.add(30, u32Bytes(0));
    ListBuilder dialogue = head(2.0f, "Dialogue", 6);
    dialogue.add(40, ListBuilder().add(20, std::string_view("D1_MAIN@603@10")).build());
    dialogue.add(43, std::string_view("GNARL"));
    ListBuilder face = head(2.0f, "Face", 8);
    face.add(30, ListBuilder().add(31, std::string_view("tower_heart_cs@100@10")).build());
    face.add(32, std::string_view("MINION_MASTER"));
    ListBuilder animation = head(4.5f, "Animation", 10);
    animation.add(30, ListBuilder().add(20, pair("[MINION]ANIM\\11", "Idle_CheeringJump")).build());
    animation.add(33, std::string_view("C_TROLL"));
    ListBuilder sound = head(6.0f, "SFX", 12);
    sound.add(30, pair("[MINION]SFX\\192", "Jump01"));
    sound.add(32, std::string_view("B_CS_MINION1"));
    ListBuilder fadeOut = head(7.0f, "FadeOut", 14);
    fadeOut.add(30, u32Bytes(0xFFFFFFu));
    fadeOut.add(31, f32Bytes(0.5f));
    ListBuilder fadeIn = head(7.5f, "FadeIn", 16);
    fadeIn.add(31, f32Bytes(0.5f));
    ListBuilder shake = head(8.0f, "Shake", 18);
    shake.add(50, ListBuilder().add(27, f32Bytes(1.0f)).build());
    ListBuilder spawn = head(9.0f, "Spawn Minion", 20);
    spawn.add(30, std::string_view("CSM_4"));
    spawn.add(31, std::string_view("PLAYER1"));
    {
        ByteWriter w;
        w.u8v(8);
        spawn.add(33, w.buffer());
    }
    spawn.add(36, std::string_view("OL"));
    ListBuilder centre = head(9.5f, "Center", 22);
    centre.add(50, std::string_view("THRONE"));
    ListBuilder video = head(10.0f, "Video", 24);
    video.add(31, std::string_view("Ending_C40.bik"));
    ListBuilder endPoint = head(15.0f, "End Point", 0xFFFFFF);

    ListBuilder track;
    track.add(20, std::string_view("EVENT0"));
    track.add(21, std::string_view("The troll wakes up"));
    track.add(34, ListBuilder()
                      .add(30, wrapped({event(97, init), event(96, shot), event(96, dangling), event(99, dialogue),
                                        event(93, face), event(92, animation), event(100, sound), event(104, fadeOut),
                                        event(95, fadeIn), event(94, shake), event(110, spawn), event(113, centre),
                                        event(116, video), event(106, endPoint)}))
                      .build());

    ListBuilder body;
    body.add(10, u32Bytes(33555260));
    body.add(12, std::string_view("FATTY"));
    body.add(20, wrapped({record({84, 6, 70, 0}, track)}));
    body.add(47, ref(65639));
    body.add(48, std::string_view("THRONE"));

    ListBuilder main;
    main.add(20, terrainBlock());
    main.add(21, groupsBlock());
    main.add(22, ListBuilder().build());
    main.add(23, ListBuilder().build());
    main.add(24, ListBuilder().build());
    main.add(25, wrapped({record({149, 0, 0, 4}, script)}));
    main.add(102, wrapped({record({115, 0, 70, 0}, camera)}));
    main.add(120, wrapped({record({83, 6, 70, 0}, body)}));
    return mapFileOf(main);
}

/// The view of the event at that place of the first track.
exporter::CutsceneEventView viewOf(const exporter::CutsceneContext& context, const map::CutsceneBody& body, size_t at)
{
    return exporter::viewCutsceneEvent(context, body.tracks.at(0).events.at(at));
}

} // namespace

TEST_CASE("the timeline of a body names what every class of event points at", "[map][export]")
{
    const Result<map::Map> m = map::parseMap(testMap());
    REQUIRE(m);
    REQUIRE(m->cutsceneBodies.size() == 1);
    const map::CutsceneBody& body = m->cutsceneBodies[0];
    REQUIRE(body.tracks.size() == 1);
    REQUIRE(body.tracks[0].events.size() == 14);

    exporter::CutsceneContext context;
    context.map = &*m;

    const exporter::CutsceneBodyView head = exporter::viewCutsceneBody(context, body);
    CHECK(head.tracks == 1);
    CHECK(head.events == 14);
    CHECK(head.length == Approx(15.0f));
    CHECK(head.centre == "THRONE");
    REQUIRE(head.camera != nullptr);
    CHECK(head.camera->name == "C_CAM_TROLL1");
    CHECK(head.unresolved.empty());
    CHECK(exporter::cutsceneTrackLength(body.tracks[0]) == Approx(15.0f));
    CHECK(exporter::findCutsceneBody(*m, "fatty") == &body);
    CHECK(exporter::findCutsceneBody(*m, "CS1_START") == nullptr);

    // a script event: the first line of its Lua, and no time at all on the
    // event most scenes open with
    const exporter::CutsceneEventView script = viewOf(context, body, 0);
    CHECK(script.kind == "script");
    CHECK(exporter::cutsceneEventTime(*script.event) == "-");
    CHECK(script.detail == "Enable(\"SUBGATE\")");

    // a camera event: the record of item 102, with the place it stands
    const exporter::CutsceneEventView camera = viewOf(context, body, 1);
    CHECK(camera.kind == "camera");
    REQUIRE(camera.camera != nullptr);
    CHECK(camera.camera->id == 65639);
    CHECK(camera.detail == "C_CAM_TROLL1 at (243.0, 20.0, 249.0)");
    CHECK(camera.unresolved.empty());
    CHECK(exporter::cutsceneEventTime(*camera.event) == "1.50");

    // the camera events of the game that name none say so rather than
    // showing an empty column
    const exporter::CutsceneEventView empty = viewOf(context, body, 2);
    CHECK(empty.camera == nullptr);
    CHECK(empty.unresolved == "no camera");
    CHECK(empty.detail == "no camera");

    // a line without the tables: the key stands in for the text, and nothing
    // is called unresolved, because nothing was looked up
    const exporter::CutsceneEventView mute = viewOf(context, body, 3);
    CHECK(mute.kind == "dialogue");
    CHECK(mute.textKey == "D1_MAIN@603@10");
    CHECK(mute.text.empty());
    CHECK(mute.actor == "GNARL");
    CHECK(mute.unresolved.empty());
    CHECK(mute.detail == "D1_MAIN@603@10");

    const exporter::CutsceneEventView face = viewOf(context, body, 4);
    CHECK(face.kind == "face");
    CHECK(face.textKey == "tower_heart_cs@100@10");
    CHECK(face.detail == "MINION_MASTER plays clip tower_heart_cs@100@10");

    const exporter::CutsceneEventView animation = viewOf(context, body, 5);
    CHECK(animation.detail == "C_TROLL plays Idle_CheeringJump [MINION]ANIM\\11");
    const exporter::CutsceneEventView sound = viewOf(context, body, 6);
    CHECK(sound.detail == "Jump01 [MINION]SFX\\192 at B_CS_MINION1");
    const exporter::CutsceneEventView fadeOut = viewOf(context, body, 7);
    CHECK(fadeOut.kind == "fade out");
    CHECK(fadeOut.detail == "to white over 0.50 s");
    // a fade whose record leaves the colour out fades from black
    const exporter::CutsceneEventView fadeIn = viewOf(context, body, 8);
    CHECK(fadeIn.detail == "from black over 0.50 s");
    const exporter::CutsceneEventView shake = viewOf(context, body, 9);
    CHECK(shake.detail == "shakes for 1.00 s");
    // the count is the byte of field 33, which is a guess and says so
    const exporter::CutsceneEventView spawn = viewOf(context, body, 10);
    CHECK(spawn.event->count == 8);
    CHECK(spawn.detail == "spawns at CSM_4, 8 of them (a guess), to OL");
    CHECK(viewOf(context, body, 11).detail == "centres on THRONE");
    CHECK(viewOf(context, body, 12).detail == "plays Ending_C40.bik");
    CHECK(viewOf(context, body, 13).detail == "end of the track");
}

TEST_CASE("the timeline of the troll of the Slave Camp reads its camera and its line", "[export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<map::Map> m = map::loadMap(root / "Maps/domain_01/Sub 01 - Slave Camp/SlaveCamp.omp");
    REQUIRE(m);
    const map::CutsceneBody* body = exporter::findCutsceneBody(*m, "FATTY");
    REQUIRE(body != nullptr);

    exporter::CutsceneContext context;
    context.map = &*m;
    context.gameRoot = root;
    context.strings = &tables();

    const exporter::CutsceneBodyView head = exporter::viewCutsceneBody(context, *body);
    CHECK(head.tracks == 1);
    CHECK(head.events == 35);
    CHECK(head.length == Approx(15.0f));
    CHECK(head.camera == nullptr); // this body names none

    size_t cameras = 0;
    size_t resolved = 0;
    size_t lines = 0;
    size_t voices = 0;
    const exporter::CutsceneEventView* spoken = nullptr;
    std::vector<exporter::CutsceneEventView> views;
    views.reserve(body->eventCount());
    for (const map::CutsceneEvent& event : body->tracks[0].events) {
        views.push_back(exporter::viewCutsceneEvent(context, event));
    }
    for (const exporter::CutsceneEventView& view : views) {
        if (view.event->recordClass == map::cutsceneEvent::kCamera) {
            ++cameras;
            resolved += view.camera != nullptr ? 1 : 0;
        }
        if (view.event->recordClass == map::cutsceneEvent::kDialogue) {
            ++lines;
            voices += view.voice.empty() ? 0 : 1;
            spoken = &view;
        }
    }
    CHECK(cameras == 10);
    CHECK(resolved == 10);
    CHECK(lines == 1);
    CHECK(voices == 1);

    // the one line of the scene: a slave in a cage, spoken by the file named
    // after its key
    REQUIRE(spoken != nullptr);
    CHECK(spoken->textKey == "D1_SD1_WorkCamp@200@30");
    CHECK(spoken->actor == "CAGED_SLAVE_3");
    CHECK(spoken->text == "Get us out of here!");
    CHECK(spoken->voice == "Language/ENGLISH/D1_SD1_WorkCamp/D1_SD1_WorkCamp@200@30.mp3");
    CHECK(spoken->detail == "CAGED_SLAVE_3: \"Get us out of here!\"");
    CHECK(std::filesystem::exists(root / std::filesystem::path(spoken->voice)));

    // the cameras of the scene are the ones the file names, read back by name
    CHECK(views[1].camera != nullptr);
    CHECK(views[1].event->name == "Cam_1");
    CHECK(views[1].camera->name == "C_CAM_TROLL1");
    CHECK(views[8].event->name == "Cam_3");
    REQUIRE(views[8].camera != nullptr);
    CHECK(views[8].camera->name == "C_CAM_TROLL2");
}

TEST_CASE("a reference the game leaves dangling is named rather than dropped", "[export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    // one of the 33 camera events of the game that name no camera at all
    const Result<map::Map> halfling = map::loadMap(root / "Maps/domain_01/Main Domain/HalflingMain.omp");
    REQUIRE(halfling);
    const map::CutsceneBody* elf = exporter::findCutsceneBody(*halfling, "CS_ELF");
    REQUIRE(elf != nullptr);
    exporter::CutsceneContext context;
    context.map = &*halfling;
    size_t without = 0;
    for (const map::CutsceneEvent& event : elf->tracks.at(0).events) {
        const exporter::CutsceneEventView view = exporter::viewCutsceneEvent(context, event);
        if (view.event->recordClass == map::cutsceneEvent::kCamera && view.camera == nullptr) {
            ++without;
            CHECK(view.unresolved == "no camera");
            CHECK(view.detail == "no camera");
        }
    }
    CHECK(without == 1);

    // one of the four lines of the game whose dictionary no table carries
    const Result<map::Map> pit = map::loadMap(root / "Maps/Tower/Tower_Spawnpit.omp");
    REQUIRE(pit);
    const map::CutsceneBody* warning = exporter::findCutsceneBody(*pit, "WARNING_CS");
    REQUIRE(warning != nullptr);
    exporter::CutsceneContext spoken;
    spoken.map = &*pit;
    spoken.gameRoot = root;
    spoken.strings = &tables();
    const exporter::CutsceneEventView line = exporter::viewCutsceneEvent(spoken, warning->tracks.at(0).events.at(0));
    CHECK(line.kind == "dialogue");
    CHECK(line.textKey == "D0_TUT_MM@102@10");
    CHECK(line.text.empty());
    CHECK(line.voice.empty());
    CHECK(line.unresolved == "no table carries the key");
    CHECK(line.detail == "D0_TUT_MM@102@10 - no table carries the key");
}
