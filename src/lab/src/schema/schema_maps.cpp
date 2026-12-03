#include "tables.hpp"

// Maps: the two lists of an .omp file and the records nested in them, plus the
// two records a map points at inside a pack - the terrain texture set and the
// environment preset.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kMapHeader[] = {
    {"20", "width", FieldType::Int32, "Width of the map in cells.", Confidence::Fact, true},
    {"21", "height", FieldType::Int32, "Height of the map in cells.", Confidence::Fact, true},
    {"30", "displayName", FieldType::String, "Display name of the map; absent on a sub map.", Confidence::Fact},
};

constexpr FieldEntry kMap[] = {
    {"20", "terrain", FieldType::List, "The terrain: its grid, its texture set names and its water.", Confidence::Fact,
     true},
    {"20/30", "terrainWidth", FieldType::Int32, "Width of the cell grid.", Confidence::Fact, true},
    {"20/31", "terrainHeight", FieldType::Int32, "Height of the cell grid.", Confidence::Fact, true},
    {"20/33", "cells", FieldType::Bytes,
     "Four bytes per cell: twelve bits of height, the palette index, the flags and the side weights.", Confidence::Fact,
     true},
    {"20/34", "indoorSet", FieldType::String, "Name of the indoor texture set.", Confidence::Fact},
    {"20/35", "outdoorSet", FieldType::String, "Name of the outdoor texture set.", Confidence::Fact},
    {"20/36", "waterLevel", FieldType::Float32,
     "Height of the water plane; 17 of the 37 maps leave it out, and no other file of the installation names their "
     "level.",
     Confidence::Fact},
    {"20/37", "coverMask", FieldType::Bytes, "One bit per quarter cell, a grid of twice the width and height.",
     Confidence::Fact},
    {"20/38", "terrainFlag38", FieldType::Byte, "One byte, 01 on all 37 maps.", Confidence::Hypothesis},
    {"20/39", "sectors", FieldType::Bytes,
     "One byte per 32 x 32 cells, a 16 x 16 grid on 36 maps (the player map carries none): 1 over the played area, "
     "0 over the unused border sectors, 2 and 3 on 66 sectors of six maps. Reads as nested lists to a structure "
     "walk because its bytes are mostly 01.",
     Confidence::Hypothesis},
    {"20/40", "terrainFlag40", FieldType::Byte, "One byte, 01 on 36 maps, absent on one.", Confidence::Hypothesis},
    {"21", "objectGroups", FieldType::List, "The object groups of the map, one per layer.", Confidence::Fact, true},
    {"22", "cameraPosition", FieldType::Vec3, "Position of the start camera.", Confidence::Fact},
    {"23", "cameraForward", FieldType::Vec3, "Direction the start camera looks along.", Confidence::Fact},
    {"24", "cameraUp", FieldType::Vec3, "Up direction of the start camera.", Confidence::Fact},
    {"25", "scripts", FieldType::Records, "The Lua chunks of the map.", Confidence::Fact},
    {"26", "terrainTextureSet", FieldType::Ref,
     "Reference to the terrain texture set: the global id is the truth, the name a stale cache.", Confidence::Fact},
    {"27", "editorEnvironment", FieldType::Ref,
     "Reference to the environment preset that was picked in the editor when the map was saved.", Confidence::Fact},
    {"28", "environment", FieldType::Ref, "Reference to the environment preset the map is lit by.", Confidence::Fact},
    {"30", "timers", FieldType::List, "Timers of the map.", Confidence::Fact},
    {"32", "resources", FieldType::Records, "The packs the map loads, one record each.", Confidence::Fact},
    {"33", "scripts33", FieldType::List,
     "A script of the map itself, the block {21 source, 22 size, 23 byte code} with no name, on 29 maps (a zero "
     "byte on 8): the pre load script by the words of its own source.",
     Confidence::Fact},
    {"34", "mapId", FieldType::String, "Id string of the map, D1_SUB1_MAP1.", Confidence::Fact},
    {"35", "states", FieldType::Records, "The map states: which groups a state switches on.", Confidence::Fact},
    {"36", "scripts36", FieldType::List,
     "A script of the map itself in the shape of item 33, on 36 maps: the post load script by the words of its "
     "source.",
     Confidence::Fact},
    {"45", "scripts45", FieldType::List,
     "A script of the map itself in the shape of item 33, on six maps (a zero byte on 30): the resource pack load "
     "script by the words of its source, which loads packs by LoadResourcePack.",
     Confidence::Fact},
    {"46", "levelXml", FieldType::Strings,
     "An int32 count and that many names of the level xml files the editor wrote, D1_MAIN.xml.", Confidence::Fact},
    {"100", "spawnGroups", FieldType::Records, "The spawn groups of the map.", Confidence::Fact},
    {"102", "cutsceneCameras", FieldType::Records, "The cameras the cutscenes and the rails use.", Confidence::Fact},
    {"103", "cutscenes", FieldType::Records, "Cutscenes and camera rails.", Confidence::Fact},
    {"120", "cutsceneBodies", FieldType::Records,
     "Bodies of the cutscenes: the timeline of camera cuts, dialogue, animations, scripts and fades.",
     Confidence::Fact},
    {"122", "scripts122", FieldType::List,
     "A script of the map itself in the shape of item 33, on two maps: the tower starts its title camera sequence "
     "from it.",
     Confidence::Fact},
    {"123", "scripts123", FieldType::List,
     "A script of the map itself in the shape of item 33, on three maps: run when the title camera sequence is "
     "left, by the words of the source of the tower.",
     Confidence::Fact},
    {"127", "scripts127", FieldType::List,
     "A script of the map itself in the shape of item 33, on 20 maps (a zero byte on 16): the start simulation "
     "script by the words of its source.",
     Confidence::Fact},
};

constexpr FieldEntry kObjectGroup[] = {
    {"31", "name", FieldType::String, "Name of the group; BASE holds the static part of the level.", Confidence::Fact,
     true},
    {"32", "entities", FieldType::Records, "The entities the group places.", Confidence::Fact, true},
};

// The fields of an entity, one constant each so that the point light class
// below lists the ones its records carry.
constexpr FieldEntry fEntityId{"10", "id", FieldType::Id, "Id of the entity inside its map.", Confidence::Fact, true};
constexpr FieldEntry fEntityTemplateId{
    "11", "templateId", FieldType::Id,
    "Global id of the template it draws, 0xFFFFFFFF when it has none; one entity of a map in three leaves the "
    "field out altogether.",
    Confidence::Fact};
constexpr FieldEntry fEntityScriptName{"12", "scriptName", FieldType::String,
                                       "Name the scripts of the map address the entity by.", Confidence::Fact};
constexpr FieldEntry fEntityPosition{"20", "position", FieldType::Vec3,
                                     "Where the entity stands; a logical entity has no position at all.",
                                     Confidence::Fact};
constexpr FieldEntry fEntityRotation{"21", "rotation", FieldType::Quaternion,
                                     "Turn of the entity; a multiple of 90 degrees on a structure.", Confidence::Fact};
constexpr FieldEntry fEntityNavCellX{
    "22", "navCellX", FieldType::Int32,
    "Navigation cell: twice the x of the position, rounded down; 55 009 of the 55 146 placed entities that carry "
    "the pair agree, the rest were moved after the pair was written.",
    Confidence::Fact};
constexpr FieldEntry fEntityNavCellZ{"23", "navCellZ", FieldType::Int32,
                                     "Navigation cell: twice the z of the position, rounded down.", Confidence::Fact};
constexpr FieldEntry fEntityCullGroup{"24", "cullGroup", FieldType::Int32,
                                      "Priority and culling group; 127 almost everywhere.", Confidence::Fact};
constexpr FieldEntry fEntitySeed{"41", "seed", FieldType::Byte,
                                 "Random seed of the entity; the scale of its template is picked from it.",
                                 Confidence::Hypothesis};
constexpr FieldEntry fEntityTargetId{
    "42", "targetId", FieldType::Id,
    "On a spawner, the id of another entity of the map; on everything else a single byte that is always 1.",
    Confidence::Fact};
constexpr FieldEntry fEntityDisplayName{"60", "displayName", FieldType::String,
                                        "Display name of a logical entity, or a vector.", Confidence::Fact};
constexpr FieldEntry fEntityReference{
    "70", "reference", FieldType::List,
    "A block {10 -> id}: the spawn group of a character spawner (class 60), the next point of the path on a "
    "waypoint marker (class 56, 1 309 chains), an id no record of the map carries on an item spawner (class 134).",
    Confidence::Fact};

constexpr FieldEntry kEntity[] = {fEntityId,       fEntityTemplateId, fEntityScriptName,  fEntityPosition,
                                  fEntityRotation, fEntityNavCellX,   fEntityNavCellZ,    fEntityCullGroup,
                                  fEntitySeed,     fEntityTargetId,   fEntityDisplayName, fEntityReference};

// A structure piece (13.6, owner's check of 2026-10-29): the entities of kind
// 80, 29 814 on the 37 maps. The game turns a piece by its quarter turns in
// field 61; field 21 is carried by 14 211 of them and is not needed for it.
constexpr FieldEntry kStructurePiece[] = {
    fEntityId,
    fEntityTemplateId,
    fEntityScriptName,
    fEntityPosition,
    {"21", "rotation", FieldType::Quaternion,
     "Turn of the piece about y by a multiple of 90 degrees, on 14 211 of the 29 814 pieces; the game turns a piece "
     "by field 61, so a piece without this field stands turned as 61 says.",
     Confidence::Fact},
    {"60", "structureCell", FieldType::Ints,
     "The cell of the position as three int32: x / 4, z / 4 and y / 3, rounded down; 29 814 of the 29 814 pieces.",
     Confidence::Fact, true},
    {"61", "quarterTurns", FieldType::Int32,
     "The quarter turns about y the game turns the piece by, 0 to 3, about its position (the corner of its block); "
     "the yaw of field 21 over 90 on 14 201 of the 14 211 pieces that carry it, 0 on all 15 603 that do not.",
     Confidence::Fact, true},
    {"62", "hookSlots", FieldType::List,
     "An empty list on 22 588 of the 29 814 pieces, a list of script hook slots on the rest.", Confidence::Fact, true},
};

// The point lights of a map (11.9): the entities of class (4,33,70,0), 3 704
// on the 37 maps, every one with the light block of field 3080. The game
// lights its terrain with the five nearest in a pass of its own and the PL4
// materials with up to four; no baked light is stored anywhere. A light
// carries no display name and no reference field.
constexpr FieldEntry kPointLight[] = {fEntityId,
                                      fEntityTemplateId,
                                      fEntityScriptName,
                                      fEntityPosition,
                                      fEntityRotation,
                                      fEntityNavCellX,
                                      fEntityNavCellZ,
                                      fEntityCullGroup,
                                      fEntitySeed,
                                      fEntityTargetId,
                                      TH_POINT_LIGHT_BLOCK("3080")};

constexpr FieldEntry kSpawnGroup[] = {
    {"10", "id", FieldType::Id, "Id of the group; its own id space, not the one of the entities.", Confidence::Fact,
     true},
    {"11", "templateId", FieldType::Id, "Always 0xFFFFFFFF: a spawn group has no template.", Confidence::Fact, true},
    {"12", "name", FieldType::String, "Name of the group, HALFLING_THROWER.", Confidence::Fact},
    {"21", "units", FieldType::Records, "The units the group spawns.", Confidence::Fact},
};

constexpr FieldEntry kSpawnUnit[] = {
    {"20", "name", FieldType::String, "Name of the unit, Halfling Sword.", Confidence::Fact, true},
    {"21", "count", FieldType::Int32, "1 to 24 on 201 of the 1 081 units; how many copies the unit stands for.",
     Confidence::Hypothesis},
    {"22", "templateId", FieldType::Id,
     "Global id of the character template of the unit; 1 078 of 1 081 carry it and all of them resolve.",
     Confidence::Fact},
    {"23", "level23", FieldType::List, "A block {20 -> int32}, 0 to 9, or an empty byte; a rank or level of the unit.",
     Confidence::Hypothesis},
    {"24", "level24", FieldType::List, "A block {20 -> int32}, 2 to 8, or an empty byte.", Confidence::Hypothesis},
    {"25", "level25", FieldType::List, "A block {20 -> int32}, 0 to 9, or an empty byte.", Confidence::Hypothesis},
    {"26", "scriptHooks", FieldType::List,
     "Five slots 30 to 34 of script hooks, each {10 -> {1 -> records (156,0,0,4)}}; 170 hooks over the game, all "
     "of them scripts of item 25. The property table of the executable lists OnSpawned and OnKilled beside the "
     "spawner properties.",
     Confidence::Fact},
    {"27", "scriptHooks27", FieldType::List, "One more slot, 30, of the same shape; filled on two units of the game.",
     Confidence::Fact},
};

constexpr FieldEntry kCutsceneCamera[] = {
    {"10", "id", FieldType::Id, "Id of the camera inside its map.", Confidence::Fact, true},
    {"11", "templateId", FieldType::Id, "Always 0xFFFFFFFF: a camera has no template.", Confidence::Fact, true},
    {"12", "name", FieldType::String, "Name of the camera, C_CAM_TROLL2.", Confidence::Fact},
    {"20", "position", FieldType::Vec3, "Where the camera stands.", Confidence::Fact},
    {"21", "forward", FieldType::Vec3, "Direction the camera looks along.", Confidence::Fact},
    {"22", "up", FieldType::Vec3, "Up direction of the camera.", Confidence::Fact},
};

constexpr FieldEntry kCutscene[] = {
    {"10", "id", FieldType::Id, "Id of the cutscene inside its map.", Confidence::Fact, true},
    {"11", "templateId", FieldType::Id, "Always 0xFFFFFFFF: a cutscene has no template.", Confidence::Fact, true},
    {"12", "name", FieldType::String, "Name of the cutscene.", Confidence::Fact},
    {"20", "steps", FieldType::Records, "The steps of the cutscene, one camera move each.", Confidence::Fact},
    {"21", "camera", FieldType::List,
     "A byte on 137 of the 146 cutscenes; on the other nine a block {10 -> id} of a camera of item 102, on five of "
     "them the camera the last step ends on.",
     Confidence::Hypothesis},
    {"31", "scriptHooks", FieldType::List,
     "Two slots, 30 and 31, of script hooks, each {10 -> {1 -> records (156,0,0,4)}}; 34 hooks over the game, all "
     "of them scripts of item 25.",
     Confidence::Fact},
};

constexpr FieldEntry kCutsceneStep[] = {
    {"50", "from", FieldType::List, "A block {10 -> id}: the camera the step starts at.", Confidence::Fact},
    {"51", "to", FieldType::List, "A block {10 -> id}: the camera the step ends at.", Confidence::Fact},
    {"52", "duration", FieldType::Float32, "Length of the step in seconds.", Confidence::Fact},
    {"53", "blendIn", FieldType::Float32, "0.1 on 380 of the 419 steps that carry it, up to 1.0; a blend time.",
     Confidence::Hypothesis},
    {"54", "blendOut", FieldType::Float32, "0.1 on 369 of the 419 steps that carry it, up to 2.0; a blend time.",
     Confidence::Hypothesis},
    {"55", "flag55", FieldType::Bool8, "A byte, 1 on the 53 steps that carry it.", Confidence::Hypothesis},
    {"56", "flag56", FieldType::Bool8, "A byte, 1 on the 62 steps that carry it.", Confidence::Hypothesis},
};

constexpr FieldEntry kCameraRail[] = {
    {"10", "id", FieldType::Id, "Id of the rail inside its map.", Confidence::Fact, true},
    {"11", "templateId", FieldType::Id, "Always 0xFFFFFFFF: a rail has no template.", Confidence::Fact, true},
    {"12", "name", FieldType::String, "Name of the rail, C_RAILCAM1.", Confidence::Fact},
    {"20", "points", FieldType::Records, "The points of the rail, one camera each.", Confidence::Fact},
    {"50", "duration", FieldType::Float32, "Length of the whole rail in seconds.", Confidence::Fact},
};

constexpr FieldEntry kCameraRailPoint[] = {
    {"50", "camera", FieldType::List, "A block {10 -> id}: the camera the point stands at.", Confidence::Fact, true},
};

constexpr FieldEntry kCutsceneBody[] = {
    {"10", "id", FieldType::Id, "Id of the body; an id space of its own, shared with nothing else in the map.",
     Confidence::Fact, true},
    {"11", "templateId", FieldType::Id, "Always 0xFFFFFFFF: a cutscene body has no template.", Confidence::Fact, true},
    {"12", "name", FieldType::String, "Name of the body, CS1_START.", Confidence::Fact, true},
    {"20", "tracks", FieldType::Records,
     "The tracks of the scene, (84,6,70,0) records: one on 225 bodies, up to 91 on the biggest body of the tower, "
     "none on two; 386 over the game, one end point each.",
     Confidence::Fact, true},
    {"40", "scriptHooks", FieldType::List,
     "Eighteen slots 30 to 47 of script hooks, each {10 -> {1 -> records (156,0,0,4)}}; the game fills 30 to 33 "
     "only (203, 15, 83 and 350 hooks) and every hook names a script of item 25. The names of the scripts sort "
     "the slots: 30 is skip or button A, 31 stop, 32 and 33 the end of the scene.",
     Confidence::Fact, true},
    {"47", "camera", FieldType::List,
     "A byte on 201 bodies; on 47 a block {10 -> id} of a camera of item 102, 46 of which the map carries.",
     Confidence::Hypothesis},
    {"48", "centerEntity", FieldType::String,
     "Script name of an entity of the map, SPAWNING_CENTER or THRONE, on 33 bodies; the scene is centred on it the "
     "way a Center event names one.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kCutsceneTrack[] = {
    {"20", "title", FieldType::String,
     "A title of the track on 228 of the 386 tracks of the game: EVENT0, EVENT1 on the bodies of several tracks, "
     "BINK_04 on the tracks that play a video.",
     Confidence::Fact},
    {"21", "description", FieldType::String, "A sentence about the track, on 15 tracks.", Confidence::Fact},
    {"31", "scriptHooks", FieldType::List,
     "The same eighteen slots of script hooks as field 40 of the body; 34 hooks over the game in the slots 30 to "
     "32, all of them scripts of item 25.",
     Confidence::Fact, true},
    {"32", "script32", FieldType::List,
     "A script block kept as source alone, {21 lines}, on one track of the game (_00_INTRO of the Mellow Hills: "
     "PlaySequence); a zero byte on the other 385. Nothing compiled stands beside it.",
     Confidence::Hypothesis},
    {"33", "script33", FieldType::List, "The same on the same track (StopCutScene); a zero byte on the other 385.",
     Confidence::Hypothesis},
    {"34", "events", FieldType::List,
     "A block {30 -> {1 -> event records}}: the events of the track in the order of the editor, the last of them "
     "the end point.",
     Confidence::Fact, true},
    {"34/30", "eventList", FieldType::Records, "The wrapped list of event records.", Confidence::Fact, true},
};

constexpr FieldEntry kScriptHook[] = {
    {"10", "scriptId", FieldType::Id, "Field 10 of a script record of item 25 of the same map.", Confidence::Fact,
     true},
};

// Common head of the events of a track: 20 time in seconds (the opening
// event of most scenes carries none), 21 name, 22 order, 24 a byte; the
// fields of the class follow it in the tables below.
#define TH_CUTSCENE_EVENT_HEAD                                                                                         \
    {"20", "time", FieldType::Float32,                                                                                 \
     "Seconds from the start of the scene; the first event of a scene usually "                                        \
     "carries none.",                                                                                                  \
     Confidence::Fact},                                                                                                \
        {"21", "name", FieldType::String, "Label the editor shows for the event.", Confidence::Fact, true},            \
        {"22", "order", FieldType::Int32,                                                                              \
         "Twice the place of the event among its siblings in the order the editor listed them; 0xFFFFFF on the "       \
         "end "                                                                                                        \
         "point.",                                                                                                     \
         Confidence::Fact},                                                                                            \
    {                                                                                                                  \
        "24", "condition", FieldType::List,                                                                            \
            "A zero byte on 5 800 of the 5 802 events that carry it; on two dialogue events of the tower labelled "    \
            "Conditional a block {21 lines} of Lua kept as source alone that returns true or false.",                  \
            Confidence::Hypothesis                                                                                     \
    }

constexpr FieldEntry kCutsceneAnimation[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"30", "animation", FieldType::List, "The animation record and how it is played.", Confidence::Fact, true},
    {"30/20", "animationRef", FieldType::Ref, "Chunk and name of the animation record, [MINION]ANIM\\11 Idle_Cheer.",
     Confidence::Fact},
    {"30/21", "speed", FieldType::Float32, "0.1 to 2.0 on twelve events; a playback speed.", Confidence::Hypothesis},
    {"30/22", "blendIn", FieldType::Float32, "0 to 1.0 on 73 events; a blend time.", Confidence::Hypothesis},
    {"30/23", "blendOut", FieldType::Float32, "0 to 2.0 on 46 events; a blend time.", Confidence::Hypothesis},
    {"33", "actor", FieldType::String, "Script name of the entity that plays the animation, C_TROLL.",
     Confidence::Fact},
    {"34", "target", FieldType::String, "Script name of a marker entity, ANIMPOINT, on 23 events.",
     Confidence::Hypothesis},
    {"35", "mode", FieldType::Int32, "0, 1 or 2 on every event; how the animation loops or blends.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kCutsceneFace[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"30", "expression", FieldType::List, "The face and the clip it plays.", Confidence::Fact, true},
    {"30/30", "face", FieldType::Ref, "A block {19 global id, 20 name} of the face, minionmaster or wizard.",
     Confidence::Fact},
    {"30/31", "textKey", FieldType::String,
     "Key of the string tables the FaceFX clip is named after, tower_heart_cs@100@10.", Confidence::Fact},
    {"32", "actor", FieldType::String, "Script name of the entity whose face it is, MINION_MASTER.", Confidence::Fact},
    {"33", "blendIn", FieldType::Float32, "0, 0.1 or 0.2 on 32 events.", Confidence::Hypothesis},
    {"34", "blendOut", FieldType::Float32, "0, 0.1 or 0.2 on eight events.", Confidence::Hypothesis},
};

constexpr FieldEntry kCutsceneShake[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"50", "shake", FieldType::List, "The numbers of the shake.", Confidence::Fact, true},
    {"50/20", "iterations", FieldType::Int32,
     "Iterations (1-5) of the camera shake properties of the executable: 1 to 5, 2 on 65 of 81.", Confidence::Fact},
    {"50/21", "minFrequency", FieldType::Float32, "Min Frequency: 40 on 69 of 81, 10 to 160.", Confidence::Fact},
    {"50/22", "maxFrequency", FieldType::Float32, "Max Frequency: 60 on 69 of 81, 20 to 240.", Confidence::Fact},
    {"50/23", "minAmplitude", FieldType::Float32, "Min Amplitude: 0.15 on 62 of 81, 0.01 to 0.25.", Confidence::Fact},
    {"50/24", "maxAmplitude", FieldType::Float32, "Max Amplitude: 0.3 on 62 of 81, 0.05 to 0.45.", Confidence::Fact},
    {"50/25", "relaxation", FieldType::Float32, "Relaxation (0.1-10.0): 0.5 on 75 of 81.", Confidence::Fact},
    {"50/27", "duration", FieldType::Float32, "Duration (sec): 0.5 to 5 seconds on 37 of 81 events.", Confidence::Fact},
};

constexpr FieldEntry kCutsceneFade[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"30", "color", FieldType::Color,
     "The colour faded from or to, on 29 fade ins and 28 fade outs: 0xFFFFFF or -1 for white, a few tints; absent "
     "means black.",
     Confidence::Hypothesis},
    {"31", "duration", FieldType::Float32, "0.1 to 1.5 seconds, 0.5 on most.", Confidence::Fact},
};

constexpr FieldEntry kCutsceneCameraEvent[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"30", "camera", FieldType::List,
     "A block {10 -> id} of a camera of item 102, 1 883 of 1 916 events; the other 33 carry an empty byte.",
     Confidence::Fact, true},
    {"31", "camera31", FieldType::Float32, "-0.1 to 0.3 on 59 events.", Confidence::Hypothesis},
    {"32", "camera32", FieldType::Float32,
     "1000 or 10000 on 552 of the 568 events that carry it, 1 to 100 on the rest; a speed of the move or a far "
     "plane.",
     Confidence::Hypothesis},
    {"33", "fieldOfView", FieldType::Float32,
     "15 to 80 on 218 events, 20 on 105 of them; Field of View (degr) in the camera table of the executable.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kCutsceneScript[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"30", "chunk", FieldType::List,
     "The Lua chunk of the event, the same {21 source, 22 size, 23 byte code} block a script record of item 25 "
     "stores; an empty byte on 56 of 1 266 events.",
     Confidence::Fact, true},
    {"30/21", "source", FieldType::Strings, "The Lua source, a line count and one length prefixed line each.",
     Confidence::Fact},
    {"30/22", "size", FieldType::Int32, "Size of the byte code that follows.", Confidence::Fact},
    {"30/23", "bytecode", FieldType::Bytes, "Compiled Lua 5.0 byte code.", Confidence::Fact},
    {"32", "scriptHooks", FieldType::List, "One slot, 30, of script hooks; empty on every event of the game.",
     Confidence::Hypothesis, true},
};

constexpr FieldEntry kCutsceneDialogue[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"40", "line", FieldType::List, "The spoken line.", Confidence::Fact, true},
    {"40/20", "textKey", FieldType::String,
     "Key of the string tables, D1_MAIN@603@10; 451 of the 455 keys of the game resolve and name a dialogue file, "
     "the other four name dictionaries no table carries.",
     Confidence::Fact},
    {"43", "actor", FieldType::String, "Script name of the speaking entity, GNARL, on 52 events.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kCutsceneSound[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"30", "sound", FieldType::Ref, "Chunk and name of the sound record, [MINION]SFX\\192 Jump01.", Confidence::Fact,
     true},
    {"32", "actor", FieldType::String, "Script name of the entity the sound plays at, on 116 events.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kCutsceneEnd[] = {
    TH_CUTSCENE_EVENT_HEAD,
};

constexpr FieldEntry kCutsceneSpawnMinion[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"30", "spawnPoint", FieldType::String, "Script name of the entity the minions appear at, CSM_4.",
     Confidence::Fact},
    {"31", "side", FieldType::String, "PLAYER1 on every event: the side the minions join.", Confidence::Fact, true},
    {"33", "count", FieldType::Byte, "1 to 128 on 109 events; how many minions.", Confidence::Hypothesis},
    {"34", "minionTypes", FieldType::List,
     "A block of bytes 20 to 24 set to 1, or an int32 packing the same; which colours of minion spawn.",
     Confidence::Hypothesis, true},
    {"35", "mode", FieldType::Int32, "0 on 135 events, 1 on 15.", Confidence::Hypothesis, true},
    {"36", "target", FieldType::String, "Script name of an entity the minions go to, MINIOSPAWN1 or OL.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kCutsceneCenter[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"50", "entity", FieldType::String, "Script name of the entity the scene centres on, CSGATE2.", Confidence::Fact,
     true},
};

constexpr FieldEntry kCutsceneVideo[] = {
    TH_CUTSCENE_EVENT_HEAD,
    {"31", "file", FieldType::String, "Name of the video file, Ending_C40.bik.", Confidence::Fact, true},
};

#undef TH_CUTSCENE_EVENT_HEAD

// A line a spawner can say (quests-1 round two): an entry of field 49 of the
// spawner, 994 on 17 maps.
constexpr FieldEntry kSpawnerLine[] = {
    {"20", "line", FieldType::List, "The line: its key (33), its condition (25), its hook slots (24) and more.",
     Confidence::Fact, true},
    {"20/25", "condition", FieldType::List,
     "The Lua the line waits for: a block {21 lines} kept as source alone, no size and no byte code beside it, on "
     "390 lines; a zero byte on 604.",
     Confidence::Fact, true},
    {"20/25/21", "conditionSource", FieldType::Strings,
     "The Lua source, a line count and one length prefixed line each.", Confidence::Fact},
    {"21", "number", FieldType::Int32, "The number of the line, 0 to 459.", Confidence::Fact, true},
};

constexpr FieldEntry kMapState[] = {
    {"20", "name", FieldType::String, "Name of the state, Default or SubConquered.", Confidence::Fact, true},
    {"21", "layers", FieldType::List, "The groups the state switches and the order it switches them in.",
     Confidence::Fact, true},
    {"21/20", "groupNames", FieldType::Strings, "An int32 count and that many qualified group names, MAPID@GROUP.",
     Confidence::Fact},
    {"21/22", "groupStates", FieldType::List,
     "{22 int32 count, 23 count x int32}: the state number of every named layer. -1 on 10 006 of the 11 219 rows "
     "of the game (the layer is left as it is), 1 on 734 and 0 on 400 (on and off), 2 to 4 on 79; no script names "
     "a map state.",
     Confidence::Hypothesis},
    {"21/22/22", "groupStateCount", FieldType::Int32, "Count of the numbers, equal to the count of the names.",
     Confidence::Fact},
    {"21/22/23", "groupStateValues", FieldType::Ints, "The state numbers.", Confidence::Fact},
    {"21/23", "groupOrder", FieldType::List, "{22 int32 count, 23 count x int32}: 0 to N-1, the order of the layers.",
     Confidence::Fact},
    {"21/23/22", "groupOrderCount", FieldType::Int32, "Count of the numbers.", Confidence::Fact},
    {"21/23/23", "groupOrderValues", FieldType::Ints, "0 to N-1 in order.", Confidence::Fact},
    {"21/24", "flag", FieldType::Byte, "One byte, 0 on all 143 states of the game.", Confidence::Fact},
};

constexpr FieldEntry kMapScript[] = {
    {"10", "id", FieldType::Int32, "Id of the script inside its map.", Confidence::Fact, true},
    {"30", "chunk", FieldType::List, "The compiled chunk and what it was called.", Confidence::Fact, true},
    {"30/20", "name", FieldType::String, "Name of the chunk.", Confidence::Fact},
    {"30/21", "source", FieldType::Strings, "The Lua source, a line count and one length prefixed line each.",
     Confidence::Fact},
    {"30/22", "size", FieldType::Int32, "Size of the byte code that follows.", Confidence::Fact},
    {"30/23", "bytecode", FieldType::Bytes, "Compiled Lua 5.0 byte code.", Confidence::Fact},
};

constexpr FieldEntry kMapResource[] = {
    {"30", "packId", FieldType::Int32, "Id of the pack the map loads.", Confidence::Fact, true},
    {"31", "name", FieldType::String, "Title of the pack.", Confidence::Fact, true},
    {"32", "file", FieldType::String, "File name of the pack, Character Peasant.rpk.", Confidence::Fact, true},
};

constexpr FieldEntry kTerrainTextureSet[] = {
    {"1", "payload", FieldType::List, "Payload of the record.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]TS\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the set.", Confidence::Fact, true},
    {"22", "globalId", FieldType::Id, "Global id of the record; the reference of a map names it.", Confidence::Fact,
     true},
    {"40", "atlasColor", FieldType::Ref,
     "Colour atlas of the terrain: a sheet of four by four tiles, the palette index of a cell picks the tile.",
     Confidence::Fact, true},
    {"41", "atlasNormal", FieldType::Ref, "Normal map of the same atlas.", Confidence::Fact, true},
    {"42", "side1Color", FieldType::Ref, "Colour of the first cliff side, the default of a slope.", Confidence::Fact,
     true},
    {"43", "side1Normal", FieldType::Ref, "Normal map of the first cliff side.", Confidence::Fact, true},
    {"44", "side1Specular", FieldType::Ref, "Specular map of the first cliff side.", Confidence::Fact, true},
    {"45", "side2Color", FieldType::Ref, "Colour of the second cliff side.", Confidence::Fact, true},
    {"46", "side2Normal", FieldType::Ref, "Normal map of the second cliff side.", Confidence::Fact, true},
    {"47", "side2Specular", FieldType::Ref, "Specular map of the second cliff side.", Confidence::Fact, true},
    {"48", "side3Color", FieldType::Ref,
     "Colour of the third cliff side, a name without a chunk: the record is looked up by name in the same pack.",
     Confidence::Fact, true},
    {"49", "side3Normal", FieldType::Ref, "Normal map of the third cliff side, by name.", Confidence::Fact, true},
    {"50", "side3Specular", FieldType::Ref, "Specular map of the third cliff side, by name.", Confidence::Fact, true},
    {"51", "side4Color", FieldType::Ref, "Colour of the fourth cliff side; an empty byte in part of the sets.",
     Confidence::Fact, true},
    {"52", "side4Normal", FieldType::Ref, "Normal map of the fourth cliff side.", Confidence::Fact, true},
    {"53", "side4Specular", FieldType::Ref, "Specular map of the fourth cliff side.", Confidence::Fact, true},
    {"54", "palette", FieldType::Records, "The palette table: 64 rows naming the tiles and their ground cover.",
     Confidence::Fact, true},
    {"56", "skyTexture56", FieldType::Ref,
     "One of the sky pictures; items 56 to 60 and 63 hold the glare noise, the horizon, the two hemispheres and the "
     "sun.",
     Confidence::Fact, true},
    {"57", "skyTexture57", FieldType::Ref, "One of the sky pictures of items 56 to 60 and 63.", Confidence::Fact, true},
    {"58", "skyTexture58", FieldType::Ref, "One of the sky pictures of items 56 to 60 and 63.", Confidence::Fact, true},
    {"59", "skyTexture59", FieldType::Ref, "One of the sky pictures of items 56 to 60 and 63.", Confidence::Fact, true},
    {"60", "skyTexture60", FieldType::Ref, "One of the sky pictures of items 56 to 60 and 63.", Confidence::Fact, true},
    {"61", "coverSprites", FieldType::Ref, "Sheet of the ground cover sprites: grass tufts and flowers.",
     Confidence::Fact, true},
    {"62", "minimapImage", FieldType::String, "Name of the minimap picture; no record of a pack carries it.",
     Confidence::Fact},
    {"63", "skyTexture63", FieldType::Ref, "One of the sky pictures of items 56 to 60 and 63.", Confidence::Fact, true},
    {"64", "waterWaves", FieldType::Ref, "First wave texture of the water.", Confidence::Fact, true},
    {"65", "waterWavesB", FieldType::Ref, "Second wave texture of the water.", Confidence::Fact, true},
    {"66", "waterRipple", FieldType::Ref, "Ripple texture of the water.", Confidence::Fact, true},
    {"67", "horizonMesh", FieldType::Ref, "Mesh of the horizon: a ring of 40 segments.", Confidence::Fact, true},
    {"68", "hemisphereMeshA", FieldType::Ref, "Mesh of the first sky hemisphere.", Confidence::Hypothesis, true},
    {"69", "hemisphereMeshB", FieldType::Ref, "Mesh of the second sky hemisphere.", Confidence::Hypothesis, true},
    {"70", "footstepType", FieldType::Float32,
     "Footstep Type from the property table of the executable, 0.0; only four sets store it.", Confidence::Hypothesis},
    {"71", "terrainTextureScale", FieldType::Float32,
     "Terrain Texture Scale from the property table of the executable, 4.0; the sets without it live on the same "
     "default.",
     Confidence::Fact},
};

constexpr FieldEntry kPaletteEntry[] = {
    {"20", "name", FieldType::String,
     "Name of the row: a tile of the atlas, or a tile with its ground cover; 1 420 of the 1 728 rows carry one.",
     Confidence::Fact},
    {"21", "cover", FieldType::Records, "Ground cover of the row; an empty wrapper when the row defines none.",
     Confidence::Fact, true},
    {"22", "coverPerSquareMeter", FieldType::Byte,
     "On the rows of the cover blocks: 7, 13 or 4 in the first block, 2 or 3 in the second; SoilCover per Square "
     "Meter (0-255) in the property table of the executable.",
     Confidence::Hypothesis},
    {"23", "coverProbability", FieldType::Byte,
     "On the rows of the cover blocks: 50, 60 or 70; SoilCover Probability (%) in the property table.",
     Confidence::Hypothesis},
    {"24", "coverCopy", FieldType::Records, "A second copy of item 21, the same bytes.", Confidence::Fact, true},
    {"25", "tileIndex", FieldType::Int32, "Index of the atlas tile the row paints; absent means zero.",
     Confidence::Fact},
    {"26", "footstepType", FieldType::Int32,
     "On the tile rows: 1 to 10, grass 1, paths 2, steps 3, forest 4, river bank 7, slime 10; Surface type used for "
     "footsteps in the property table.",
     Confidence::Hypothesis},
};

constexpr FieldEntry kSoilCover[] = {
    {"30", "mesh", FieldType::Ref,
     "Chunk and name of a mesh record, [TERRAINTEXTURES_HALFLING_MAIN]MESH\\4 grass_small_Soilcover; the namespace "
     "lives in an environment pack of the same family, not always in the pack of the set.",
     Confidence::Fact, true},
    {"31", "label", FieldType::String, "Name of the piece in the editor, grass_small or Flower Purple.",
     Confidence::Fact, true},
    {"32", "weight", FieldType::Float32, "0.04 to 1.5; Weight (>=0.0) in the soil cover table of the executable.",
     Confidence::Hypothesis, true},
    {"33", "fadeStart", FieldType::Float32, "12 on all 329 records; Fade Start (0.0-24.0) in the table.",
     Confidence::Hypothesis, true},
    {"35", "colorVariation", FieldType::Color, "A packed colour, or -1 on 89 records; Color Variation in the table.",
     Confidence::Hypothesis, true},
    {"36", "fadeEnd", FieldType::Float32, "24 on all 329 records; Fade End (0.0-24.0) in the table.",
     Confidence::Hypothesis, true},
    {"37", "sizeMin", FieldType::Float32, "0.3 to 1.2, never above field 38; Size Min (0.0-10.0) in the table.",
     Confidence::Hypothesis, true},
    {"38", "sizeMax", FieldType::Float32, "0.6 to 1.6; Size Max (0.0-10.0) in the table.", Confidence::Hypothesis,
     true},
};

constexpr FieldEntry kEnvironmentPreset[] = {
    {"1", "payload", FieldType::List, "Payload of the record.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the preset, Halfling Harvest Gold.", Confidence::Fact, true},
    {"22", "globalId", FieldType::Id, "Global id of the record; the reference of a map names it.", Confidence::Fact,
     true},
    {"3020", "rangeStart", FieldType::Float32,
     "Range Start, 10 to 120: the inner radius of the zone of an Environment Influencer entity that stores no "
     "fields 63 and 64 of its own (35 of the 128 zones of the game).",
     Confidence::Fact},
    {"3021", "rangeEnd", FieldType::Float32, "Range End, 15 to 200: the outer radius of such a zone.",
     Confidence::Fact},
    {"3022", "fogColor", FieldType::Color, "Fog Color.", Confidence::Fact},
    {"3023", "fogStart", FieldType::Float32, "Fog Start: where the linear fog begins, measured from the eye.",
     Confidence::Fact},
    {"3024", "fogEnd", FieldType::Float32, "Fog End: where the linear fog reaches full strength.", Confidence::Fact},
    {"3025", "lightAmbient", FieldType::Color, "Light Ambient: almost black in every preset.", Confidence::Fact},
    {"3026", "light0Color", FieldType::Color, "Light 0 Color: the main directional light.", Confidence::Fact},
    {"3027", "light0DirX", FieldType::Float32, "Light 0 DX.", Confidence::Fact},
    {"3028", "light0DirY", FieldType::Float32, "Light 0 DY; the main light points down in every record.",
     Confidence::Fact},
    {"3029", "light0DirZ", FieldType::Float32, "Light 0 DZ.", Confidence::Fact},
    {"3030", "light1Color", FieldType::Color, "Light 1 Color: the fill light.", Confidence::Fact},
    {"3031", "light1DirX", FieldType::Float32, "Light 1 DX.", Confidence::Fact},
    {"3032", "light1DirY", FieldType::Float32, "Light 1 DY.", Confidence::Fact},
    {"3033", "light1DirZ", FieldType::Float32, "Light 1 DZ.", Confidence::Fact},
    {"3038", "sunAdditiveColor", FieldType::Color,
     "Sun Additive Color, the SunColor of the Sun program: the disc of the sun; stored by 105 of the 210 records.",
     Confidence::Fact},
    {"3039", "glareAdditive", FieldType::Float32,
     "Glare Additive from the property table of the executable, 0.1 to 20; the table lists Red, Green and Blue "
     "(0-20) but the ids 3040 and 3041 are in none of the 210 records.",
     Confidence::Hypothesis},
    {"3042", "avatarLightColor", FieldType::Color,
     "Avatar Light Color: the one colour among the avatar light properties of the executable and the one colour "
     "of the run 3042 to 3049; grey by day, warm brown at night, on 207 of 210 records.",
     Confidence::Fact},
    {"3050", "skyColors", FieldType::Colors,
     "160 bytes, 40 packed colours: the sky grid, five bands from the horizon to the zenith by eight sectors of 45 "
     "degrees of azimuth, row by row. The Skydome program reads it as a table of 5 x 9 (the first column again "
     "for the wrap); row 0 equals the fog colour on 96 of 173 presets, the brightest column lies at the azimuth of "
     "light 0 on 34 of 36.",
     Confidence::Fact},
    {"3057", "waterColor", FieldType::Color, "Water Color, the GlobalColor of the Water program.", Confidence::Fact},
    {"3058", "waterAlpha", FieldType::Float32, "Water Alpha, 0.0 to 1.0.", Confidence::Fact},
    {"3059", "waveScaleA", FieldType::Float32,
     "1 to 5, on every record: read as Wave A Scale of the water property cluster, one of the two uv scales "
     "(WaveScales xy) of the WaterNormalMap program.",
     Confidence::Hypothesis},
    {"3067", "waveScaleB", FieldType::Float32,
     "Stored only when 3059 is not 1 and then always equal to it (89 of 89): read as Wave B Scale.",
     Confidence::Hypothesis},
    {"3070", "waterSpecularColor", FieldType::Color,
     "The SpecColor of the Water program, the colour of the highlight raised to 3071: golden on the sunset "
     "presets, pale blue grey at night and in the caves; the only other unnamed colour of the record, 3065, is "
     "black or white on 98 of 173.",
     Confidence::Fact},
    {"3071", "specularPower", FieldType::Float32,
     "Specular Power (1.0-64.0), the exponent of the highlight of the Water program; 2 to 64 over the game.",
     Confidence::Fact},
    {"4301", "avatarLightRadius", FieldType::Float32,
     "Avatar Light Radius, 1 to 30 and 10 on 173 of 192: the only radius-like number of the avatar run.",
     Confidence::Hypothesis},
};

// An environment zone (11.7): an entity of class (0,33,70,0) placed with an
// Environment Influencer template, 128 on the 37 maps; the scripts switch
// them with Enable / Disable by their script name.
constexpr FieldEntry kEnvironmentZone[] = {
    fEntityId,
    fEntityTemplateId,
    fEntityScriptName,
    fEntityPosition,
    fEntityRotation,
    fEntityNavCellX,
    fEntityNavCellZ,
    fEntityCullGroup,
    fEntitySeed,
    fEntityTargetId,
    {"63", "rangeStart", FieldType::Float32,
     "Inner radius of the zone in world units, 0 to 1000, stored by 93 of the 128 zones with field 64; a zone "
     "without the pair takes Range Start / Range End of its preset (the executable lists Use Resource Defaults "
     "beside the influencer).",
     Confidence::Hypothesis},
    {"64", "rangeEnd", FieldType::Float32, "Outer radius of the zone, 2 to 2500; equal to 63 on the tower.",
     Confidence::Hypothesis},
};

// The record of item 31 (11.7): the state the map starts in.
constexpr FieldEntry kMapStartState[] = {
    {"31", "name", FieldType::String, "DEFAULT on every map of the game.", Confidence::Fact, true},
    {"32", "flag32", FieldType::Byte, "0 on every map.", Confidence::Fact, true},
    {"33", "flag33", FieldType::Byte, "0 on every map.", Confidence::Fact, true},
    {"34", "flag34", FieldType::Byte, "0 on every map.", Confidence::Fact, true},
    {"35", "hooks", FieldType::List,
     "Two script slots, 30 and 31, {10 -> 257} and empty on every map but the arcanium mine, whose slot 30 hooks "
     "one script of item 25; the executable lists OnEnable and OnDisable beside the map state class.",
     Confidence::Hypothesis, true},
    {"50", "music", FieldType::String, "File name of a music track on twelve maps, Halfling_Tunnel_Dimly_lit.mp3.",
     Confidence::Hypothesis},
    {"51", "flag51", FieldType::Byte, "1 on every map.", Confidence::Fact, true},
};

constexpr ClassSchema kClasses[] = {
    {"mapHeader", ClassFlag(), false, Scope::Map, "The list at offset 0x2B of a map file.", kMapHeader},
    {"map", ClassFlag(), false, Scope::Map, "The main list of a map file.", kMap},
    {"objectGroup", ClassFlag(9, 0, 70, 0), true, Scope::Map,
     "One layer of a map: BASE holds the static level, the rest are switched by the map states.", kObjectGroup, "map",
     "21/20/1/*"},
    {"entity", ClassFlag(ClassFlag::kAny, ClassFlag::kAny, 70, 0), true, Scope::Map,
     "One placed object of a map; the second flag byte is the kind it shares with its template.", kEntity,
     "objectGroup", "32/1/*"},
    {"pointLight", ClassFlag(4, 33, 70, 0), true, Scope::Map,
     "A point light of a map: an entity of the lights family carrying the light block in field 3080, the fields "
     "its template keeps in field 70 with values of its own; 3 704 on the 37 maps, 327 of them with the block of "
     "their template byte for byte, 62 on SlaveCamp.",
     kPointLight, "objectGroup", "32/1/*"},
    {"structurePiece", ClassFlag(ClassFlag::kAny, 80, 70, 0), true, Scope::Map,
     "A structure piece of a map: an entity of kind 80, which keeps the cell of its position in field 60 and the "
     "quarter turns about y the game turns it by in field 61; 29 814 on the 37 maps.",
     kStructurePiece, "objectGroup", "32/1/*"},
    {"environmentZone", ClassFlag(0, 33, 70, 0), true, Scope::Map,
     "An environment zone: an entity placed with an Environment Influencer template (3,33,70,0), whose field 50 "
     "names the preset the zone switches the map to; 128 on the 37 maps, 16 on the Mellow Hills. The radii are "
     "fields 63 and 64 of the entity, or Range Start / Range End of the preset when the entity stores none.",
     kEnvironmentZone, "objectGroup", "32/1/*"},
    {"spawnerLine", ClassFlag(8, 17, 70, 0), true, Scope::Map,
     "A line a spawner can say, an entry of its field 49: the key of the text and the condition the line waits "
     "for.",
     kSpawnerLine, "entity", "49/1/*"},
    {"mapStartState", ClassFlag(84, 0, 70, 0), true, Scope::Map,
     "The record of item 31: the state the map starts in, DEFAULT on every map, with two empty script slots and "
     "on eleven maps the file name of a music track.",
     kMapStartState, "map", "31/32/1/*"},
    {"spawnGroup", ClassFlag(100, 0, 70, 0), true, Scope::Map, "A group of units a spawn point of the map brings in.",
     kSpawnGroup, "map", "100/1/*"},
    {"spawnUnit", ClassFlag(98, 0, 70, 0), true, Scope::Map, "One unit of a spawn group.", kSpawnUnit, "spawnGroup",
     "21/1/*"},
    {"cutsceneCamera", ClassFlag(115, 0, 70, 0), true, Scope::Map, "A camera a cutscene or a rail moves through.",
     kCutsceneCamera, "map", "102/1/*"},
    {"cutscene", ClassFlag(49, 7, 70, 0), true, Scope::Map, "A cutscene: a chain of camera moves.", kCutscene, "map",
     "103/1/*"},
    {"cutsceneStep", ClassFlag(53, 7, 70, 0), true, Scope::Map, "One move of a cutscene, camera to camera.",
     kCutsceneStep, "cutscene", "20/1/*"},
    {"cameraRail", ClassFlag(59, 7, 70, 0), true, Scope::Map, "A rail the camera slides along.", kCameraRail, "map",
     "103/1/*"},
    {"cameraRailPoint", ClassFlag(60, 7, 70, 0), true, Scope::Map, "One point of a camera rail.", kCameraRailPoint,
     "cameraRail", "20/1/*"},
    {"cutsceneBody", ClassFlag(83, 6, 70, 0), true, Scope::Map,
     "The body of a cutscene: its script hooks and the tracks of its events.", kCutsceneBody, "map", "120/1/*"},
    {"cutsceneTrack", ClassFlag(84, 6, 70, 0), true, Scope::Map,
     "One track of a cutscene: camera cuts, dialogue, animations, scripts and fades in order, closed by an end "
     "point.",
     kCutsceneTrack, "cutsceneBody", "20/1/*"},
    {"scriptHook", ClassFlag(156, 0, 0, 4), true, Scope::Map,
     "One script of the map hooked to a slot of a cutscene body, a cutscene or a spawn unit.", kScriptHook,
     "cutsceneBody", "40/*/10/1/*"},
    {"cutsceneAnimation", ClassFlag(92, 6, 70, 0), true, Scope::Map, "An actor plays an animation record.",
     kCutsceneAnimation, "cutsceneTrack", "34/30/1/*"},
    {"cutsceneFace", ClassFlag(93, 6, 70, 0), true, Scope::Map, "A face plays a FaceFX clip named by a text key.",
     kCutsceneFace, "cutsceneTrack", "34/30/1/*"},
    {"cutsceneShake", ClassFlag(94, 6, 70, 0), true, Scope::Map, "The camera shakes.", kCutsceneShake, "cutsceneTrack",
     "34/30/1/*"},
    {"cutsceneFadeIn", ClassFlag(95, 6, 70, 0), true, Scope::Map, "The picture fades in from a colour.", kCutsceneFade,
     "cutsceneTrack", "34/30/1/*"},
    {"cutsceneCameraCut", ClassFlag(96, 6, 70, 0), true, Scope::Map,
     "The camera cuts or moves to a camera of item 102.", kCutsceneCameraEvent, "cutsceneTrack", "34/30/1/*"},
    {"cutsceneScript", ClassFlag(97, 6, 70, 0), true, Scope::Map, "A Lua chunk of its own runs.", kCutsceneScript,
     "cutsceneTrack", "34/30/1/*"},
    {"cutsceneDialogue", ClassFlag(99, 6, 70, 0), true, Scope::Map, "A line of the string tables is spoken.",
     kCutsceneDialogue, "cutsceneTrack", "34/30/1/*"},
    {"cutsceneSound", ClassFlag(100, 6, 70, 0), true, Scope::Map, "A sound record plays.", kCutsceneSound,
     "cutsceneTrack", "34/30/1/*"},
    {"cutsceneFadeOut", ClassFlag(104, 6, 70, 0), true, Scope::Map, "The picture fades out to a colour.", kCutsceneFade,
     "cutsceneTrack", "34/30/1/*"},
    {"cutsceneEnd", ClassFlag(106, 6, 70, 0), true, Scope::Map,
     "The end point of the scene: one per timeline, its time is the length of the scene.", kCutsceneEnd,
     "cutsceneTrack", "34/30/1/*"},
    {"cutsceneSpawnMinion", ClassFlag(110, 6, 70, 0), true, Scope::Map, "Minions appear at a named entity.",
     kCutsceneSpawnMinion, "cutsceneTrack", "34/30/1/*"},
    {"cutsceneCenter", ClassFlag(113, 6, 70, 0), true, Scope::Map, "The scene centres on a named entity.",
     kCutsceneCenter, "cutsceneTrack", "34/30/1/*"},
    {"cutsceneVideo", ClassFlag(116, 6, 70, 0), true, Scope::Map, "A video file plays.", kCutsceneVideo,
     "cutsceneTrack", "34/30/1/*"},
    {"mapState", ClassFlag(186, 0, 0, 4), true, Scope::Map, "One state of a map: which layers it switches on.",
     kMapState, "map", "35/1/*"},
    {"mapScript", ClassFlag(149, 0, 0, 4), true, Scope::Map, "One compiled Lua chunk of a map.", kMapScript, "map",
     "25/1/*"},
    {"mapResource", ClassFlag(30, 0, 0, 4), true, Scope::Map, "One pack a map loads.", kMapResource, "map", "32/1/*"},
    {"terrainTextureSet", ClassFlag(126, 0, 0, 4), true, Scope::Pack,
     "Every picture the terrain of a map is painted with, and the palette that picks them.", kTerrainTextureSet},
    {"paletteEntry", ClassFlag(128, 0, 0, 4), true, Scope::Pack,
     "One row of the terrain palette: a tile of the atlas, with or without ground cover.", kPaletteEntry,
     "terrainTextureSet", "54/1/*"},
    {"soilCover", ClassFlag(121, 0, 0, 4), true, Scope::Pack,
     "One piece of ground cover a palette row scatters over its tile: a small mesh and how it is placed. The "
     "names of the numbers are the labels of the soil cover table of the executable, matched by their ranges.",
     kSoilCover, "paletteEntry", "21/1/*"},
    {"environmentPreset", ClassFlag(131, 0, 0, 4), true, Scope::Pack,
     "Fog, lights, sky, sun, water and the avatar light of a map; a field that is not stored keeps its default. "
     "The names come from the property tables of the executable and the constants of the Water, Skydome and "
     "Sun programs; 3034 to 3037, 3040, 3041, 3072 and 3082 are stored by no record.",
     kEnvironmentPreset},
};

} // namespace

std::span<const ClassSchema> maps()
{
    return kClasses;
}

} // namespace th::lab::tables
