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
    {"33", "scripts33", FieldType::List, "Further script chunks of the map, in the same shape as items 36 and 127.",
     Confidence::Fact},
    {"34", "mapId", FieldType::String, "Id string of the map, D1_SUB1_MAP1.", Confidence::Fact},
    {"35", "states", FieldType::Records, "The map states: which groups a state switches on.", Confidence::Fact},
    {"36", "scripts36", FieldType::List, "Further script chunks of the map, in the same shape as items 33 and 127.",
     Confidence::Fact},
    {"46", "levelXml", FieldType::String, "Name of the level xml the editor wrote.", Confidence::Fact},
    {"100", "spawnGroups", FieldType::Records, "The spawn groups of the map.", Confidence::Fact},
    {"102", "cutsceneCameras", FieldType::Records, "The cameras the cutscenes and the rails use.", Confidence::Fact},
    {"103", "cutscenes", FieldType::Records, "Cutscenes and camera rails.", Confidence::Fact},
    {"120", "cutsceneBodies", FieldType::Records, "Bodies of the cutscenes: dialogue and actor tracks.",
     Confidence::Hypothesis},
    {"127", "scripts127", FieldType::List, "Further script chunks of the map, in the same shape as items 33 and 36.",
     Confidence::Fact},
};

constexpr FieldEntry kObjectGroup[] = {
    {"31", "name", FieldType::String, "Name of the group; BASE holds the static part of the level.", Confidence::Fact,
     true},
    {"32", "entities", FieldType::Records, "The entities the group places.", Confidence::Fact, true},
};

constexpr FieldEntry kEntity[] = {
    {"10", "id", FieldType::Id, "Id of the entity inside its map.", Confidence::Fact, true},
    {"11", "templateId", FieldType::Id,
     "Global id of the template it draws, 0xFFFFFFFF when it has none; one entity of a map in three leaves the "
     "field out altogether.",
     Confidence::Fact},
    {"12", "scriptName", FieldType::String, "Name the scripts of the map address the entity by.", Confidence::Fact},
    {"20", "position", FieldType::Vec3, "Where the entity stands; a logical entity has no position at all.",
     Confidence::Fact},
    {"21", "rotation", FieldType::Quaternion, "Turn of the entity; a multiple of 90 degrees on a structure.",
     Confidence::Fact},
    {"22", "navCellX", FieldType::Int32,
     "Navigation cell, the position doubled and rounded; which of the pair is x and which z is not settled.",
     Confidence::Hypothesis},
    {"23", "navCellZ", FieldType::Int32, "The other half of the navigation cell, the position doubled and rounded.",
     Confidence::Hypothesis},
    {"24", "cullGroup", FieldType::Int32, "Priority and culling group; 127 almost everywhere.", Confidence::Fact},
    {"41", "seed", FieldType::Byte, "Random seed of the entity; the scale of its template is picked from it.",
     Confidence::Hypothesis},
    {"42", "targetId", FieldType::Id,
     "On a spawner, the id of another entity of the map; on everything else a single byte that is always 1.",
     Confidence::Fact},
    {"60", "displayName", FieldType::String, "Display name of a logical entity, or a vector.", Confidence::Fact},
    {"70", "reference", FieldType::List,
     "A block {10 -> id}: the spawn group of a class 60 entity, another entity for the classes 56 and 134.",
     Confidence::Fact},
};

constexpr FieldEntry kSpawnGroup[] = {
    {"10", "id", FieldType::Id, "Id of the group; its own id space, not the one of the entities.", Confidence::Fact,
     true},
    {"11", "templateId", FieldType::Id, "Always 0xFFFFFFFF: a spawn group has no template.", Confidence::Fact, true},
    {"12", "name", FieldType::String, "Name of the group, HALFLING_THROWER.", Confidence::Fact},
    {"21", "units", FieldType::Records, "The units the group spawns.", Confidence::Fact},
};

constexpr FieldEntry kSpawnUnit[] = {
    {"20", "name", FieldType::String, "Name of the unit, Halfling Sword.", Confidence::Fact, true},
    {"22", "templateId", FieldType::Int32, "Template id of the unit.", Confidence::Hypothesis},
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
};

constexpr FieldEntry kCutsceneStep[] = {
    {"50", "from", FieldType::List, "A block {10 -> id}: the camera the step starts at.", Confidence::Fact},
    {"51", "to", FieldType::List, "A block {10 -> id}: the camera the step ends at.", Confidence::Fact},
    {"52", "duration", FieldType::Float32, "Length of the step in seconds.", Confidence::Fact},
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
    {"10", "id", FieldType::Id, "Id of the body inside its map.", Confidence::Fact, true},
    {"11", "templateId", FieldType::Id, "Always 0xFFFFFFFF: a cutscene body has no template.", Confidence::Fact, true},
    {"12", "name", FieldType::String, "Name of the body, CS1_START.", Confidence::Fact},
    {"20", "tracks", FieldType::Record, "The tracks themselves; their layout is not read.", Confidence::Hypothesis},
};

constexpr FieldEntry kMapState[] = {
    {"20", "name", FieldType::String, "Name of the state, Default or SubConquered.", Confidence::Fact, true},
    {"21", "layers", FieldType::List, "The groups the state switches and the order it switches them in.",
     Confidence::Fact, true},
    {"21/20", "groupNames", FieldType::Strings, "An int32 count and that many qualified group names, MAPID@GROUP.",
     Confidence::Fact},
    {"21/22", "groupStates", FieldType::Ints, "One int32 per name, 0, 1 or -1: whether the layer is switched on.",
     Confidence::Hypothesis},
    {"21/23", "groupOrder", FieldType::Ints, "One int32 per name, 0 to N-1: the order of the layers.",
     Confidence::Fact},
};

constexpr FieldEntry kMapScript[] = {
    {"10", "id", FieldType::Int32, "Id of the script inside its map.", Confidence::Fact, true},
    {"30", "chunk", FieldType::List, "The compiled chunk and what it was called.", Confidence::Fact, true},
    {"30/20", "name", FieldType::String, "Name of the chunk.", Confidence::Fact},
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
    {"24", "coverCopy", FieldType::Records, "A second copy of item 21, the same bytes.", Confidence::Fact, true},
    {"25", "tileIndex", FieldType::Int32, "Index of the atlas tile the row paints; absent means zero.",
     Confidence::Fact},
};

constexpr FieldEntry kCoverSprite[] = {
    {"30", "sprite", FieldType::Ref, "Chunk and file of the ground cover sprite.", Confidence::Fact, true},
};

constexpr FieldEntry kEnvironmentPreset[] = {
    {"1", "payload", FieldType::List, "Payload of the record.", Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the preset, Halfling Harvest Gold.", Confidence::Fact, true},
    {"22", "globalId", FieldType::Id, "Global id of the record; the reference of a map names it.", Confidence::Fact,
     true},
    {"3020", "rangeStart", FieldType::Float32, "Range Start: the near distance of the preset, 10 to 120.",
     Confidence::Fact},
    {"3021", "rangeEnd", FieldType::Float32, "Range End: the far distance of the preset, 15 to 200.", Confidence::Fact},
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
    {"3038", "sunAdditiveColor", FieldType::Color, "Sun Additive Color: the disc of the sun.", Confidence::Fact},
    {"3039", "glareAdditive", FieldType::Float32,
     "Glare Additive from the property table of the executable, 0.1 to 20; the ids 3040 and 3041 that would carry "
     "its green and blue are in none of the 210 records.",
     Confidence::Hypothesis},
    {"3042", "avatarLightColor", FieldType::Color, "Avatar Light Color: warm at night.", Confidence::Hypothesis},
    {"3050", "horizonColors", FieldType::Colors,
     "160 bytes, 40 packed colours: the ring of the horizon painted by azimuth.", Confidence::Hypothesis},
    {"3057", "waterColor", FieldType::Color, "Water Color.", Confidence::Fact},
    {"3058", "waterAlpha", FieldType::Float32, "Water Alpha, 0.0 to 1.0.", Confidence::Fact},
    {"3070", "waterGlint", FieldType::Color,
     "A colour, golden on Harvest Gold and pale blue at night; guessed to be the sun's glint on water.",
     Confidence::Hypothesis},
    {"3071", "specularPower", FieldType::Float32, "Specular Power, 1.0 to 64.0.", Confidence::Fact},
    {"4301", "avatarLightRadius", FieldType::Float32, "Avatar Light Radius, 1 to 30 and usually 10.",
     Confidence::Hypothesis},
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
     "The body of a cutscene: dialogue and actor tracks, not read.", kCutsceneBody, "map", "120/1/*"},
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
    {"coverSprite", ClassFlag(121, 0, 0, 4), true, Scope::Pack, "The sprite a palette row scatters over its tile.",
     kCoverSprite, "paletteEntry", "21/1/*"},
    {"environmentPreset", ClassFlag(131, 0, 0, 4), true, Scope::Pack,
     "Fog, lights, sun and water of a map; a field that is not stored is the default zero. The names come from the "
     "property table of the executable.",
     kEnvironmentPreset},
};

} // namespace

std::span<const ClassSchema> maps()
{
    return kClasses;
}

} // namespace th::lab::tables
