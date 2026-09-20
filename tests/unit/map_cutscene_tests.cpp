// The bodies of the cutscenes, main list item 120: the script hooks of a
// body, its timeline and the events on it. The synthetic case builds a map by
// hand; the [game] one pins the census of the installation.

#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/map/map.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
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

Bytes byteOf(u8 value)
{
    ByteWriter w;
    w.u8v(value);
    return w.take();
}

/// A record: four class bytes and a list.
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

/// The `list { 1 -> list of records }` wrapper every block of the main list
/// puts around its records.
Bytes wrapped(const std::vector<Bytes>& records)
{
    ListBuilder inner;
    for (u32 i = 0; i < records.size(); ++i) {
        inner.add(i, records[i]);
    }
    return ListBuilder().add(1, inner.build()).build();
}

/// A reference field: `list { 10 -> id }`.
Bytes ref(u32 id)
{
    return ListBuilder().add(10, u32Bytes(id)).build();
}

/// One script hook: a (156,0,0,4) record naming a script of item 25.
Bytes hook(u32 scriptId)
{
    return record({156, 0, 0, 4}, ListBuilder().add(10, u32Bytes(scriptId)));
}

/// A slot list of hooks: `list { slot -> list { 10 -> wrapped hooks } }`; an
/// empty slot wraps nothing.
Bytes slots(const std::map<u32, std::vector<u32>>& hooks)
{
    ListBuilder list;
    for (const auto& [slot, ids] : hooks) {
        std::vector<Bytes> records;
        for (const u32 id : ids) {
            records.push_back(hook(id));
        }
        list.add(slot, ListBuilder().add(10, wrapped(records)).build());
    }
    return list.build();
}

/// A {20 chunk, 21 name} pair the way a record reference is stored.
Bytes pair(std::string_view chunk, std::string_view name)
{
    return ListBuilder().add(20, chunk).add(21, name).build();
}

/// The {21 source, 22 size, 23 byte code} fields of a Lua chunk with one line
/// of source and a stand-in for the byte code; a script record of item 25
/// adds its name as field 20 to the same list.
ListBuilder chunkFields(std::string_view sourceLine)
{
    ByteWriter source;
    source.i32v(1);
    source.i32v(static_cast<i32>(sourceLine.size()));
    source.bytes(ByteSpan(reinterpret_cast<const u8*>(sourceLine.data()), sourceLine.size()));
    const Bytes code = {0x1b, 'L', 'u', 'a', 0x50};
    ListBuilder fields;
    fields.add(21, source.buffer()).add(22, u32Bytes(static_cast<u32>(code.size()))).add(23, code);
    return fields;
}

Bytes chunkBlock(std::string_view sourceLine)
{
    return chunkFields(sourceLine).build();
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

void addStartCamera(ListBuilder& main)
{
    main.add(22, ListBuilder().build());
    main.add(23, ListBuilder().build());
    main.add(24, ListBuilder().build());
}

const map::CutsceneEvent* eventOfClass(const map::CutsceneTrack& track, u8 recordClass)
{
    for (const map::CutsceneEvent& ev : track.events) {
        if (ev.recordClass == recordClass) {
            return &ev;
        }
    }
    return nullptr;
}

/// Every event of every track of a body, in file order.
std::vector<map::CutsceneEvent> eventsOf(const map::CutsceneBody& body)
{
    std::vector<map::CutsceneEvent> out;
    for (const map::CutsceneTrack& track : body.tracks) {
        out.insert(out.end(), track.events.begin(), track.events.end());
    }
    return out;
}

} // namespace

TEST_CASE("a cutscene body reads its hooks, its tracks and the events on them", "[map]")
{
    // a script of item 25 the hooks can name
    ListBuilder script;
    script.add(10, u32Bytes(501));
    script.add(30, chunkFields("StopCutscene()").add(20, std::string_view("CS_Skip")).build());

    ListBuilder scriptEvent;
    scriptEvent.add(21, std::string_view("Init"));
    scriptEvent.add(24, byteOf(0));
    scriptEvent.add(30, chunkBlock("Enable(\"SUBGATE\")"));
    ListBuilder cameraEvent;
    cameraEvent.add(20, f32Bytes(1.5f));
    cameraEvent.add(21, std::string_view("Cam_1"));
    cameraEvent.add(22, u32Bytes(2));
    cameraEvent.add(30, ref(65639));
    cameraEvent.add(33, f32Bytes(25.0f));
    ListBuilder dialogue;
    dialogue.add(20, f32Bytes(2.0f));
    dialogue.add(21, std::string_view("Dialogue"));
    dialogue.add(22, u32Bytes(4));
    dialogue.add(40, ListBuilder().add(20, std::string_view("D1_MAIN@603@10")).build());
    dialogue.add(43, std::string_view("GNARL"));
    ListBuilder animation;
    animation.add(20, f32Bytes(4.5f));
    animation.add(21, std::string_view("Animation"));
    animation.add(22, u32Bytes(6));
    animation.add(30, ListBuilder().add(20, pair("[MINION]ANIM\\11", "Idle_CheeringJump")).build());
    animation.add(33, std::string_view("C_TROLL"));
    animation.add(35, u32Bytes(1));
    ListBuilder fadeIn;
    fadeIn.add(20, f32Bytes(3.0f));
    fadeIn.add(21, std::string_view("FadeIn"));
    fadeIn.add(22, u32Bytes(8));
    fadeIn.add(30, u32Bytes(0xFFFFFFu));
    fadeIn.add(31, f32Bytes(0.5f));
    ListBuilder sound;
    sound.add(20, f32Bytes(6.0f));
    sound.add(21, std::string_view("SFX"));
    sound.add(22, u32Bytes(10));
    sound.add(30, pair("[MINION]SFX\\192", "Jump01"));
    sound.add(32, std::string_view("B_CS_MINION1"));
    ListBuilder endPoint;
    endPoint.add(20, f32Bytes(15.0f));
    endPoint.add(21, std::string_view("End Point"));
    endPoint.add(22, u32Bytes(0xFFFFFF));

    ListBuilder timeline;
    timeline.add(20, std::string_view("EVENT0"));
    timeline.add(21, std::string_view("The troll wakes up"));
    timeline.add(31, slots({{30, {}}, {31, {}}}));
    timeline.add(32, byteOf(0));
    timeline.add(33, byteOf(0));
    timeline.add(
        34, ListBuilder()
                .add(30, wrapped({event(97, scriptEvent), event(96, cameraEvent), event(99, dialogue),
                                  event(92, animation), event(95, fadeIn), event(100, sound), event(106, endPoint)}))
                .build());

    // a second track, the way the multi track bodies of the game title theirs
    ListBuilder second;
    second.add(20, std::string_view("EVENT1"));
    second.add(34, ListBuilder().add(30, wrapped({event(106, endPoint)})).build());

    ListBuilder body;
    body.add(10, u32Bytes(33555260));
    body.add(11, u32Bytes(0xFFFFFFFFu));
    body.add(12, std::string_view("FATTY"));
    body.add(20, wrapped({record({84, 6, 70, 0}, timeline), record({84, 6, 70, 0}, second)}));
    body.add(40, slots({{30, {501}}, {31, {}}, {33, {501, 502}}}));
    body.add(41, u32Bytes(29));
    body.add(47, ref(65639));
    body.add(48, std::string_view("THRONE"));
    // a body whose field 20 wraps nothing, the way two bodies of the game do
    ListBuilder empty;
    empty.add(10, u32Bytes(33555261));
    empty.add(12, std::string_view("PEASANTSREJOICE"));
    empty.add(20, wrapped({}));
    empty.add(40, slots({}));
    empty.add(47, byteOf(0));

    // a cutscene of item 103 with the camera and the hooks of its tail fields
    ListBuilder scene;
    scene.add(10, u32Bytes(33554803));
    scene.add(12, std::string_view("STARTING"));
    scene.add(20, wrapped({record({53, 7, 70, 0}, ListBuilder().add(50, ref(65639)).add(52, f32Bytes(6.0f)))}));
    scene.add(21, ref(65639));
    scene.add(31, slots({{30, {501}}, {31, {}}}));

    ListBuilder main;
    main.add(20, terrainBlock());
    main.add(21, groupsBlock());
    addStartCamera(main);
    main.add(25, wrapped({record({149, 0, 0, 4}, script)}));
    main.add(103, wrapped({record({49, 7, 70, 0}, scene)}));
    main.add(120, wrapped({record({83, 6, 70, 0}, body), record({83, 6, 70, 0}, empty)}));

    const Result<map::Map> m = map::parseMap(mapFileOf(main));
    REQUIRE(m);
    REQUIRE(m->scripts.size() == 1);
    CHECK(m->scripts[0].id == 501);
    CHECK(m->scripts[0].name == "CS_Skip");
    CHECK(m->scripts[0].source == "StopCutscene()");
    CHECK(m->scriptById(501) == &m->scripts[0]);
    CHECK(m->scriptById(502) == nullptr);
    CHECK(m->scriptById(0) == nullptr);

    REQUIRE(m->cutscenes.size() == 1);
    CHECK(m->cutscenes[0].cameraId == 65639);
    REQUIRE(m->cutscenes[0].hooks.size() == 1);
    CHECK(m->cutscenes[0].hooks[0].slot == 30);
    CHECK(m->cutscenes[0].hooks[0].scriptId == 501);

    REQUIRE(m->cutsceneBodies.size() == 2);
    const map::CutsceneBody& fatty = m->cutsceneBodies[0];
    CHECK(fatty.id == 33555260);
    CHECK(fatty.name == "FATTY");
    REQUIRE(fatty.tracks.size() == 2);
    const map::CutsceneTrack& first = fatty.tracks[0];
    CHECK(first.title == "EVENT0");
    CHECK(first.description == "The troll wakes up");
    CHECK(fatty.tracks[1].title == "EVENT1");
    CHECK(fatty.tracks[1].events.size() == 1);
    CHECK(fatty.eventCount() == 8);
    CHECK(fatty.cameraId == 65639);
    CHECK(fatty.centerEntity == "THRONE");
    // the hooks come out slot by slot, an empty slot adding nothing
    REQUIRE(fatty.hooks.size() == 3);
    CHECK(fatty.hooks[0].slot == 30);
    CHECK(fatty.hooks[0].scriptId == 501);
    CHECK(fatty.hooks[1].slot == 33);
    CHECK(fatty.hooks[2].slot == 33);
    CHECK(fatty.hooks[2].scriptId == 502);
    CHECK(first.hooks.empty());

    REQUIRE(first.events.size() == 7);
    const map::CutsceneEvent& init = first.events[0];
    CHECK(init.recordClass == map::cutsceneEvent::kScript);
    CHECK_FALSE(init.hasTime);
    CHECK(init.order == -1);
    CHECK(init.name == "Init");
    CHECK(init.script.name == "Init");
    CHECK(init.script.source == "Enable(\"SUBGATE\")");
    CHECK(init.script.bytecode.size() == 5);

    const map::CutsceneEvent* camera = eventOfClass(first, map::cutsceneEvent::kCamera);
    REQUIRE(camera != nullptr);
    CHECK(camera->hasTime);
    CHECK(camera->time == Approx(1.5f));
    CHECK(camera->order == 2);
    CHECK(camera->cameraId == 65639);

    const map::CutsceneEvent* line = eventOfClass(first, map::cutsceneEvent::kDialogue);
    REQUIRE(line != nullptr);
    CHECK(line->subject == "D1_MAIN@603@10");
    CHECK(line->actor == "GNARL");

    const map::CutsceneEvent* anim = eventOfClass(first, map::cutsceneEvent::kAnimation);
    REQUIRE(anim != nullptr);
    CHECK(anim->chunk == "[MINION]ANIM\\11");
    CHECK(anim->subject == "Idle_CheeringJump");
    CHECK(anim->actor == "C_TROLL");

    const map::CutsceneEvent* fade = eventOfClass(first, map::cutsceneEvent::kFadeIn);
    REQUIRE(fade != nullptr);
    CHECK(fade->color == 0xFFFFFFu);
    CHECK(fade->duration == Approx(0.5f));

    const map::CutsceneEvent* sfx = eventOfClass(first, map::cutsceneEvent::kSound);
    REQUIRE(sfx != nullptr);
    CHECK(sfx->chunk == "[MINION]SFX\\192");
    CHECK(sfx->subject == "Jump01");
    CHECK(sfx->actor == "B_CS_MINION1");

    const map::CutsceneEvent& end = first.events.back();
    CHECK(end.recordClass == map::cutsceneEvent::kEnd);
    CHECK(end.time == Approx(15.0f));
    CHECK(end.order == 0xFFFFFF);

    // the second body wraps no track: a name and no events, not an error
    const map::CutsceneBody& peasants = m->cutsceneBodies[1];
    CHECK(peasants.name == "PEASANTSREJOICE");
    CHECK(peasants.tracks.empty());
    CHECK(peasants.eventCount() == 0);
    CHECK(peasants.hooks.empty());
    CHECK(peasants.cameraId == 0);
}

TEST_CASE("the cutscene bodies of the installation add up", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t maps = 0;
    size_t mapsWithBodies = 0;
    size_t bodies = 0;
    size_t bodiesWithEvents = 0;
    size_t tracks = 0;
    size_t mostTracks = 0;
    size_t tracksWithOneEnd = 0;
    size_t titled = 0;
    size_t described = 0;
    size_t events = 0;
    std::map<u8, size_t> perClass;
    size_t hooks = 0;
    size_t hooksResolved = 0;
    size_t trackHooks = 0;
    std::map<u32, size_t> hookSlots;
    size_t bodyCameras = 0;
    size_t bodyCamerasResolved = 0;
    size_t centred = 0;
    size_t cameraEvents = 0;
    size_t cameraEventsResolved = 0;
    size_t cameraEventsWithout = 0;
    size_t dialogueKeys = 0;
    size_t scriptsWithSource = 0;
    size_t endPointsTimed = 0;
    size_t animationsWithRecord = 0;
    size_t soundsWithRecord = 0;
    size_t videos = 0;
    size_t sceneHooks = 0;
    size_t sceneHooksResolved = 0;
    size_t sceneCameras = 0;
    size_t sceneCamerasResolved = 0;
    size_t units = 0;
    size_t unitsWithTemplate = 0;
    size_t unitHooks = 0;
    size_t unitHooksResolved = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind != ContentKind::Map) {
            continue;
        }
        const Result<map::Map> m = map::loadMap(f.path);
        INFO(f.relative.generic_string());
        REQUIRE(m);
        ++maps;
        std::unordered_set<u32> cameraIds;
        for (const map::MapCamera& camera : m->cameras) {
            cameraIds.insert(camera.id);
        }
        mapsWithBodies += m->cutsceneBodies.empty() ? 0 : 1;
        for (const map::CutsceneBody& body : m->cutsceneBodies) {
            ++bodies;
            bodiesWithEvents += body.eventCount() == 0 ? 0 : 1;
            mostTracks = std::max(mostTracks, body.tracks.size());
            centred += body.centerEntity.empty() ? 0 : 1;
            if (body.cameraId != 0) {
                ++bodyCameras;
                bodyCamerasResolved += cameraIds.count(body.cameraId);
            }
            for (const map::ScriptHook& hook : body.hooks) {
                ++hooks;
                ++hookSlots[hook.slot];
                hooksResolved += m->scriptById(hook.scriptId) != nullptr ? 1 : 0;
            }
            for (const map::CutsceneTrack& track : body.tracks) {
                ++tracks;
                titled += track.title.empty() ? 0 : 1;
                described += track.description.empty() ? 0 : 1;
                size_t endPoints = 0;
                for (const map::CutsceneEvent& ev : track.events) {
                    endPoints += ev.recordClass == map::cutsceneEvent::kEnd ? 1 : 0;
                }
                tracksWithOneEnd += endPoints == 1 ? 1 : 0;
                for (const map::ScriptHook& hook : track.hooks) {
                    ++trackHooks;
                    hooksResolved += m->scriptById(hook.scriptId) != nullptr ? 1 : 0;
                }
            }
            for (const map::CutsceneEvent& ev : eventsOf(body)) {
                ++events;
                ++perClass[ev.recordClass];
                switch (ev.recordClass) {
                case map::cutsceneEvent::kCamera:
                    ++cameraEvents;
                    if (ev.cameraId == 0) {
                        ++cameraEventsWithout;
                    } else {
                        cameraEventsResolved += cameraIds.count(ev.cameraId);
                    }
                    break;
                case map::cutsceneEvent::kDialogue: dialogueKeys += ev.subject.empty() ? 0 : 1; break;
                case map::cutsceneEvent::kScript: scriptsWithSource += ev.script.source.empty() ? 0 : 1; break;
                case map::cutsceneEvent::kEnd: endPointsTimed += ev.hasTime ? 1 : 0; break;
                case map::cutsceneEvent::kAnimation: animationsWithRecord += ev.chunk.empty() ? 0 : 1; break;
                case map::cutsceneEvent::kSound: soundsWithRecord += ev.chunk.empty() ? 0 : 1; break;
                case map::cutsceneEvent::kVideo: videos += ev.subject.empty() ? 0 : 1; break;
                default: break;
                }
            }
        }
        for (const map::Cutscene& scene : m->cutscenes) {
            for (const map::ScriptHook& hook : scene.hooks) {
                ++sceneHooks;
                sceneHooksResolved += m->scriptById(hook.scriptId) != nullptr ? 1 : 0;
            }
            if (scene.cameraId != 0) {
                ++sceneCameras;
                sceneCamerasResolved += cameraIds.count(scene.cameraId);
            }
        }
        for (const map::SpawnGroup& group : m->spawnGroups) {
            for (const map::SpawnUnit& unit : group.units) {
                ++units;
                unitsWithTemplate += unit.templateId != 0xFFFFFFFFu ? 1 : 0;
                for (const map::ScriptHook& hook : unit.hooks) {
                    ++unitHooks;
                    unitHooksResolved += m->scriptById(hook.scriptId) != nullptr ? 1 : 0;
                }
            }
        }
    }
    CHECK(maps == 37);

    // 248 bodies on 29 maps; two of them wrap no track at all, most wrap
    // one, and the buyables scene of the tower wraps 91. Every track closes
    // on exactly one end point.
    CHECK(mapsWithBodies == 29);
    CHECK(bodies == 248);
    CHECK(bodiesWithEvents == 246);
    CHECK(tracks == 386);
    CHECK(mostTracks == 91);
    CHECK(tracksWithOneEnd == 386);
    CHECK(titled == 228);
    CHECK(described == 15);
    CHECK(centred == 33);
    CHECK(bodyCameras == 47);
    CHECK(bodyCamerasResolved == 46);

    // the script hooks: only the slots 30 to 33 of the eighteen are ever
    // filled, and every hook of every map names a script of its item 25
    CHECK(hooks == 651);
    CHECK(trackHooks == 34);
    CHECK(hooksResolved == 651 + 34);
    CHECK(hookSlots.size() == 4);
    CHECK(hookSlots[30] == 203);
    CHECK(hookSlots[31] == 15);
    CHECK(hookSlots[32] == 83);
    CHECK(hookSlots[33] == 350);

    // the timeline: 5 919 events of thirteen classes
    CHECK(events == 5919);
    CHECK(perClass.size() == 13);
    CHECK(perClass[map::cutsceneEvent::kAnimation] == 627);
    CHECK(perClass[map::cutsceneEvent::kFace] == 226);
    CHECK(perClass[map::cutsceneEvent::kShake] == 81);
    CHECK(perClass[map::cutsceneEvent::kFadeIn] == 215);
    CHECK(perClass[map::cutsceneEvent::kCamera] == 1916);
    CHECK(perClass[map::cutsceneEvent::kScript] == 1266);
    CHECK(perClass[map::cutsceneEvent::kDialogue] == 456);
    CHECK(perClass[map::cutsceneEvent::kSound] == 326);
    CHECK(perClass[map::cutsceneEvent::kFadeOut] == 241);
    CHECK(perClass[map::cutsceneEvent::kEnd] == 386);
    CHECK(perClass[map::cutsceneEvent::kSpawnMinion] == 150);
    CHECK(perClass[map::cutsceneEvent::kCenter] == 4);
    CHECK(perClass[map::cutsceneEvent::kVideo] == 25);

    // a camera event names a camera of item 102 of its own map, or nothing
    CHECK(cameraEvents == 1916);
    CHECK(cameraEventsWithout == 33);
    CHECK(cameraEventsResolved == 1883);
    CHECK(dialogueKeys == 455);
    CHECK(scriptsWithSource == 1210);
    CHECK(endPointsTimed == 382);
    CHECK(animationsWithRecord == 621);
    CHECK(soundsWithRecord == 324);
    CHECK(videos == 25);

    // the tails of item 103 and of the spawn units hook scripts the same way
    CHECK(sceneHooks == 38);
    CHECK(sceneHooksResolved == 38);
    CHECK(sceneCameras == 9);
    CHECK(sceneCamerasResolved == 9);
    CHECK(units == 1081);
    CHECK(unitsWithTemplate == 1078);
    CHECK(unitHooks == 172);
    CHECK(unitHooksResolved == 172);
}
