#include "tables.hpp"

// Object templates: the records of the namespace items of a pack. The second
// flag byte is the kind, and the kind decides which id carries the model, so
// all four model slots are named separately.

namespace th::lab::tables {
namespace {

// The fields of a template, one constant each so that the point light
// template below lists the ones its records carry.
constexpr FieldEntry fTemplatePayload{"1",
                                      "payload",
                                      FieldType::List,
                                      "Payload of the record; empty on 8 194 of the namespace records.",
                                      Confidence::Fact,
                                      true};
constexpr FieldEntry fTemplateEndMarker{"19",
                                        "endMarker",
                                        FieldType::Int32,
                                        "Always -1; the marker every record of the game carries.",
                                        Confidence::Hypothesis,
                                        true};
constexpr FieldEntry fTemplateChunk{
    "20",
    "chunk",
    FieldType::String,
    "Chunk of the record, [namespace]<editor group id>\\index; the middle part is the folder of branch 30.",
    Confidence::Fact,
    true};
constexpr FieldEntry fTemplateName{"21", "name", FieldType::String, "Display name of the template.", Confidence::Fact,
                                   true};
constexpr FieldEntry fTemplateGlobalId{
    "22",
    "globalId",
    FieldType::Id,
    "Global id, the pack id that created the template shifted left by 22 plus its index; a map entity names it.",
    Confidence::Fact,
    true};
constexpr FieldEntry fTemplateItemModel{"30", "itemModel", FieldType::Ref, "Model of an item template, kind 32.",
                                        Confidence::Fact};
constexpr FieldEntry fTemplateModel{"31", "model", FieldType::Ref,
                                    "Model of a light or zone, destructible prop or object template, kinds 33, 48 "
                                    "and 70.",
                                    Confidence::Fact};
constexpr FieldEntry fTemplateViewDistance{
    "33", "viewDistance", FieldType::Float32,
    "Distance the object stays visible over, 20 to 1000; a number only on the kinds 70 and 48.", Confidence::Fact};
constexpr FieldEntry fTemplateFadeDistance{
    "34", "fadeDistance", FieldType::Float32,
    "Distance the object fades over, 5 to 60, on the kinds 70 and 48; a walkable mesh chunk on a structure.",
    Confidence::Fact};
constexpr FieldEntry fTemplateMinScale{"36", "minScale", FieldType::Float32,
                                       "Lower end of the random scale, on the kinds 70 and 48.", Confidence::Fact};
constexpr FieldEntry fTemplateMaxScale{"37", "maxScale", FieldType::Float32,
                                       "Upper end of the random scale, on the kinds 70 and 48.", Confidence::Fact};
constexpr FieldEntry fTemplateStructureModel{"50", "structureModel", FieldType::Ref,
                                             "Model of a structure template, kind 80.", Confidence::Fact};
constexpr FieldEntry fTemplateSpawnerModel{
    "67", "spawnerModel", FieldType::Ref,
    "Model of a spawner or character template, kind 64; an animation chunk on five objects.", Confidence::Fact};

constexpr FieldEntry kTemplate[] = {
    fTemplatePayload,   fTemplateEndMarker,      fTemplateChunk,        fTemplateName,         fTemplateGlobalId,
    fTemplateItemModel, fTemplateModel,          fTemplateViewDistance, fTemplateFadeDistance, fTemplateMinScale,
    fTemplateMaxScale,  fTemplateStructureModel, fTemplateSpawnerModel};

// The templates of the point lights (11.9): class (7,33,70,0), 51 in 17
// packs, the light block in field 70 and the model in field 31. The Global
// Light templates of the same family are environment influencers of class
// (3,33,70,0), not lights.
constexpr FieldEntry kPointLightTemplate[] = {
    fTemplatePayload, fTemplateEndMarker,        fTemplateChunk, fTemplateName, fTemplateGlobalId,
    fTemplateModel,   TH_POINT_LIGHT_BLOCK("70")};

// The particle effects of the namespace items (11.6). An effect holds particle
// types, the editor's "particles"; every type holds the events that spawn other
// types of the effect or play a sound. The names of the numbers come from the
// property table of the editor inside the executable (TFXParticleSettings) laid
// against the values of the 14 799 records; a match that rests on the values
// alone is a hypothesis.
constexpr FieldEntry kEffect[] = {
    {"1", "payload", FieldType::List, "The list {30} that wraps the particle types.", Confidence::Fact, true},
    {"1/30", "emitters", FieldType::List, "List {10 next id, 1 -> the particle type records}.", Confidence::Fact, true},
    {"1/30/10", "nextEmitterId", FieldType::Int32,
     "Above every particle type id of the effect; equal to the largest plus one on 2 076 of 2 394.", Confidence::Fact,
     true},
    {"1/30/1", "emitterList", FieldType::Records,
     "The particle type records (4,0,115,0), 1 to 37 of them; one zero byte on the 182 empty effects.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]<editor group id>\\index.", Confidence::Fact,
     true},
    {"21", "name", FieldType::String, "Display name of the effect, Burn_Tree_1 or Weapon Pickup.", Confidence::Fact,
     true},
    {"22", "globalId", FieldType::Id, "Global id, the one every namespace record carries; a template names it.",
     Confidence::Fact, true},
    {"23", "flag", FieldType::Byte, "One byte, 1 on every record of the game; what it switches is not settled.",
     Confidence::Hypothesis, true},
};

constexpr FieldEntry kEffectEmitter[] = {
    {"1", "id", FieldType::Int32, "Id of the particle type, unique inside its effect; the events name it.",
     Confidence::Fact},
    {"2", "name", FieldType::String, "Name of the particle type, Starter, Fire Loop or Sparks Bit.", Confidence::Fact,
     true},
    {"20", "nameAgain", FieldType::String, "The name once more, on 5 243 records; equal to field 2 on every one.",
     Confidence::Fact},
    {"21", "position", FieldType::Vec3, "Offset of the spawn point (the X, Y, Z of the editor).",
     Confidence::Hypothesis, true},
    {"23", "lifetime", FieldType::Float32, "Time (s) of the editor: 1 on 3 378, -1 on 2 291; range -3 to 111.",
     Confidence::Hypothesis},
    {"24", "positionSpread", FieldType::Vec3, "The +- of the spawn point.", Confidence::Hypothesis, true},
    {"25", "velocity", FieldType::Vec3, "vX, vY, vZ of the editor.", Confidence::Hypothesis, true},
    {"26", "velocitySpread", FieldType::Vec3, "The +- of the velocity; the vec3 most often non-zero.",
     Confidence::Hypothesis, true},
    {"27", "acceleration", FieldType::Vec3, "aX, aY, aZ of the editor.", Confidence::Hypothesis, true},
    {"28", "accelerationSpread", FieldType::Vec3, "The +- of the acceleration.", Confidence::Hypothesis, true},
    {"29", "sizeMin", FieldType::Float32, "Size Min of the editor: 0.5 on 4 234, range 0.005 to 100.",
     Confidence::Hypothesis},
    {"30", "sizeMax", FieldType::Float32, "Size Max of the editor; equal to sizeMin on 5 318 of 13 200.",
     Confidence::Hypothesis},
    {"32", "moveMode", FieldType::Int32,
     "Move Mode of the editor, 0 to 9: 0 on 8 758, 5 on 3 980, 6 on 1 329; the angle fields 36 to 39 come with 5 "
     "and 6.",
     Confidence::Hypothesis, true},
    {"34", "lifetimeSpread", FieldType::Float32, "Time (+-) of the editor, 0.1 on 12 282 of 14 436.",
     Confidence::Hypothesis},
    {"42", "angle", FieldType::Vec3, "AngleX, AngleY, AngleZ of the editor, radians.", Confidence::Hypothesis, true},
    {"43", "angleSpread", FieldType::Vec3, "The +- of the angles, 3.14 on the first component of many.",
     Confidence::Hypothesis, true},
    {"44", "angularVelocity", FieldType::Vec3, "vAngleX, vAngleY, vAngleZ of the editor.", Confidence::Hypothesis,
     true},
    {"45", "angularVelocitySpread", FieldType::Vec3, "The +- of the angular velocity.", Confidence::Hypothesis, true},
    {"46", "angularAcceleration", FieldType::Vec3, "aAngleX, aAngleY, aAngleZ of the editor.", Confidence::Hypothesis,
     true},
    {"47", "angularAccelerationSpread", FieldType::Vec3, "The +- of the angular acceleration.", Confidence::Hypothesis,
     true},
    {"50", "events", FieldType::List, "List {10 next id, 1 -> the event records}; the empty form on 3 465.",
     Confidence::Fact, true},
    {"50/10", "nextEventId", FieldType::Int32, "Above every event id of the particle type.", Confidence::Fact},
    {"50/1", "eventList", FieldType::Records,
     "The event records (8,0,115,0), 1 to 26 of them on 11 334 particle types; the empty form of field 50 holds "
     "no entry the walk sees.",
     Confidence::Fact},
    {"52", "imageMin", FieldType::Int32,
     "Image Min of the editor: a cell of the particle map (the CPT_ table of System.psp item 86 over "
     "[PARTICLES]TX\\0), 0 to 94, -1 for none.",
     Confidence::Fact},
    {"55", "particleType", FieldType::Int32,
     "Particle Type of the editor, 12 to 17: 12 on the starters and the distortion types without a sprite, 13 "
     "on the lights and the fires, 14 and 15 on the sprites.",
     Confidence::Hypothesis, true},
    {"56", "fadeMin", FieldType::Float32, "Fade Min (0-1) of the editor, 1 on 4 245 of 4 946.", Confidence::Hypothesis},
    {"57", "fadeMax", FieldType::Float32, "Fade Max (0-1) of the editor, 1 on 9 935 of 13 868.",
     Confidence::Hypothesis},
    {"58", "colorMin", FieldType::Color,
     "Color Min of the editor, red in the low byte; white on 4 835, orange on the fires, light blue on the water.",
     Confidence::Hypothesis},
    {"59", "imageMax", FieldType::Int32,
     "Image Max of the editor, a cell of the particle map like imageMin; equal to it on 7 943 of 12 353, 100 "
     "and 1000 on six records.",
     Confidence::Fact},
    {"64", "farCullDistance", FieldType::Float32, "Far Cull Distance of the editor, 40 on 12 637 of 14 189.",
     Confidence::Hypothesis},
    {"69", "colorMax", FieldType::Color, "Color Max of the editor; equal to colorMin on 7 558 of 13 704.",
     Confidence::Hypothesis},
    {"70", "maxCullDistance", FieldType::Float32, "Max Cull Distance of the editor, 100 on 13 595 of 14 799.",
     Confidence::Hypothesis, true},
};

constexpr FieldEntry kEffectEvent[] = {
    {"1", "id", FieldType::Int32, "Id of the event inside its particle type.", Confidence::Fact},
    {"2", "name", FieldType::String, "Name of the event, Event1, Spawn Ground or Spawn Smoke.", Confidence::Fact, true},
    {"20", "nameAgain", FieldType::String, "The name once more, on 3 641 records; equal to field 2 on every one.",
     Confidence::Fact},
    {"23", "start", FieldType::Float32, "Start (s) of the editor: -1 on 4 733, 1 on 3 261, 0.1 on 1 545.",
     Confidence::Hypothesis},
    {"50", "targetEmitter", FieldType::Int32,
     "Effect of the editor: the id of the particle type the event spawns, -1 for none; 11 023 of the 11 737 ids "
     "name a type of the same effect, the rest are types the editor deleted.",
     Confidence::Fact},
    {"54", "particles", FieldType::Int32, "Particles of the editor, how many to spawn: 1 on 6 425, up to 100.",
     Confidence::Hypothesis},
    {"61", "soundFrequency", FieldType::Int32,
     "SFX Frequency of the editor in Hz: -1 on 9 756 effect events and 44100 on 28; on the events of the sound "
     "actions 45000 on 1 434 and 24000 to 47000 on the rest, -1 on 4 484.",
     Confidence::Hypothesis},
    {"62", "soundFrequencySpread", FieldType::Int32,
     "SFX Frequency (+-) of the editor: 500 to 8000 on 3 667 events of the sound actions, 3000 on 1 623.",
     Confidence::Hypothesis},
    {"63", "soundVolume", FieldType::Float32,
     "SFX Volume (0-1) of the editor, 1 on 9 742 of 9 832 effect events; 0.2 to 1.3 on the sound actions, 0.9 on 1 "
     "550.",
     Confidence::Hypothesis},
    {"64", "soundVolumeSpread", FieldType::Float32,
     "SFX Volume (+-) of the editor: 0.01 to 0.5 on 8 003 events of the sound actions, 0.1 on 2 733.",
     Confidence::Hypothesis},
    {"65", "soundMinDistance", FieldType::Float32,
     "SFX Min Distance of the editor, 5 on 9 630 of 9 828 effect events; 1 to 50 on the sound actions, 3 on 2 054.",
     Confidence::Hypothesis},
    {"66", "soundMaxDistance", FieldType::Float32,
     "SFX Max Distance of the editor, 80 on 9 622 of 9 828 effect events; 15 to 800 on the sound actions, 80 on 3 550.",
     Confidence::Hypothesis},
    {"69", "soundPriority", FieldType::Int32,
     "SFX Priority of the editor by the order of its property table: -30000 to 30000 in steps of 10000 on 4 615 "
     "events of the sound actions, -10000 on 2 194.",
     Confidence::Hypothesis},
    {"70", "soundLink", FieldType::List,
     "The sound the event plays: {20 chunk of a sound record, 21 its name} on every event of a sound action; one "
     "zero byte on all but four effect events.",
     Confidence::Fact, true},
    {"70/20", "soundChunk", FieldType::String,
     "Chunk of the sound record, [OVERLORD]SFX\\304; the record lies in the main list of a pack.", Confidence::Fact},
    {"70/21", "soundName", FieldType::String, "Name of the sound record, BodyImpact07 or SoulAbsorb.",
     Confidence::Fact},
    {"72", "soundFadeTime", FieldType::Float32,
     "SFX FadeInOut Time (s) of the editor: 0.1 to 1.5 on 92 events of the sound actions.", Confidence::Hypothesis},
    {"74", "soundLinearFalloff", FieldType::Bool8,
     "SFX LinearFalloff of the editor: the byte 1 on 140 events of the sound actions.", Confidence::Hypothesis},
    {"76", "soundLowPassMinDistance", FieldType::Float32,
     "SFX Low Pass Filter Min Distance of the editor: 4 to 80 on 167 events of the sound actions, 70 on 76.",
     Confidence::Hypothesis},
    {"77", "soundLowPassMaxDistance", FieldType::Float32,
     "SFX Low Pass Filter Max Distance of the editor: 60 to 200 on the same 167 events, 200 on 80.",
     Confidence::Hypothesis},
};

// The sound actions of the namespace items (11.12): the records the catalog
// lists as the kind "action", TGCSFXSettings in the executable. An action is a
// list of the event records of the effects, each naming one sound record; the
// game plays them as the variants of one noise. The templates name an action
// through the sound links (88,7,70,0), the scripts through PlaySound2D(global
// id), and item 78 of the system pack binds 54 of them (46 distinct) to its 57
// interface slots.
constexpr FieldEntry kAction[] = {
    {"1", "payload", FieldType::Byte, "One zero byte on every record of the game; the events sit in field 40.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]<editor group id>\\index.", Confidence::Fact,
     true},
    {"21", "name", FieldType::String, "Display name of the action, Send Minion Voice, Beetle Walk or Death.",
     Confidence::Fact, true},
    {"22", "globalId", FieldType::Id,
     "Global id, the one every namespace record carries; a sound link of a template, a slot of item 78 and "
     "PlaySound2D of the scripts name it.",
     Confidence::Fact, true},
    {"23", "flag", FieldType::Byte, "The byte 1 on every record of the game.", Confidence::Fact, true},
    {"40", "events", FieldType::List, "List {10 next id, 1 -> the event records, 20, 21, 22}.", Confidence::Fact, true},
    {"40/10", "nextEventId", FieldType::Int32, "Above every event id of the action, 1 to 83.", Confidence::Fact, true},
    {"40/1", "eventList", FieldType::Records,
     "The event records (8,0,115,0), 1 to 42 of them; 8 561 over the 1 984 actions; one zero byte on one action.",
     Confidence::Fact, true},
    {"40/20", "maxSimultaneous", FieldType::Int32,
     "MaxSimultaneous of the editor, how many sounds of the action may play at once: 1 to 16 on 572 actions.",
     Confidence::Hypothesis},
    {"40/21", "nextDelay", FieldType::Float32,
     "NextDelay (s) of the editor, the pause before another sound of the action: 0.01 to 9 on 533 actions.",
     Confidence::Hypothesis},
    {"40/22", "nextDelaySpread", FieldType::Float32, "NextDelay (+-) of the editor: 0.01 to 3 on 528 actions.",
     Confidence::Hypothesis},
};

// The target priority sets of item 71 of System.psp (11.12). The weights are
// named after the property table of the editor, Brown, Red, Green, Blue and
// Overlord Priority: the set "Wisp - Minions (BRG) Only" carries 20, 21 and 22
// and no 23 or 26, the set of id 10 for the Overlord alone carries 26 alone.
constexpr FieldEntry kTargetPrioritySet[] = {
    {"1", "id", FieldType::Int32,
     "Id of the set, 4 to 10 in item 71, where the chase and guard behaviours of the characters name it in their "
     "field 32, and 105 to 140 in 60/51.",
     Confidence::Fact, true},
    {"2", "name", FieldType::String, "Name of the set, Default Target or Wisp - Minions (BRG) Only.", Confidence::Fact,
     true},
    {"20", "brownPriority", FieldType::Int32, "Weight of the brown minions as a target; 1000 in the default set.",
     Confidence::Fact},
    {"21", "redPriority", FieldType::Int32, "Weight of the red minions; 900 in the default set.", Confidence::Fact},
    {"22", "greenPriority", FieldType::Int32, "Weight of the green minions; 800 in the default set.", Confidence::Fact},
    {"23", "bluePriority", FieldType::Int32,
     "Weight of the blue minions; 600 in the default set, absent from the set for browns, reds and greens.",
     Confidence::Fact},
    {"25", "othersPriority", FieldType::Int32,
     "Weight of the characters that are neither minions nor the Overlord: 1 on the set for a cutscene beast "
     "that hunts NPCs only, 0 on the other six of item 71; on all 34 sets of 60/51.",
     Confidence::Hypothesis, true},
    {"26", "overlordPriority", FieldType::Int32,
     "Weight of the Overlord; 700 in the default set, 100 where the name says Overlord first, absent where "
     "it says minions only.",
     Confidence::Fact},
    {"32", "flag", FieldType::Byte, "One zero byte, on the cutscene set alone of item 71 and on 12 of the 34 of 60/51.",
     Confidence::Hypothesis},
};

// The link records a template keeps in wrapped lists: kind 64 characters in
// field 117 (10 402 effect links and 645 sound links), kind 48 destructibles in
// 202 and 203, kind 70 objects in 41 and 66, kind 32 items in 139 and 137, and
// a few more fields; the schema walks the field of the characters.
constexpr FieldEntry kEffectLink[] = {
    {"22", "bone", FieldType::String, "Name of the bone the effect hangs off, L_Elbow or tail_pointer.",
     Confidence::Fact},
    {"25", "mode", FieldType::Int32, "0, 1 or 2 on every link; what it selects is not settled.", Confidence::Hypothesis,
     true},
    {"40", "target", FieldType::List, "List {20 -> the effect reference, 21 offset, 22}.", Confidence::Fact, true},
    {"40/20", "targetRef", FieldType::List, "List {19 global id, 20 name} of the effect.", Confidence::Fact, true},
    {"40/20/19", "targetId", FieldType::Id, "Global id of the effect record (its field 22).", Confidence::Fact},
    {"40/20/20", "targetName", FieldType::String, "Name of the effect record beside its id.", Confidence::Fact},
    {"40/21", "offset", FieldType::Vec3, "Offset of the effect from the bone, on 1 277 links.", Confidence::Hypothesis},
};

constexpr FieldEntry kSoundLink[] = {
    {"22", "bone", FieldType::String, "Name of the bone the sound plays at, on 1 381 links.", Confidence::Fact},
    {"25", "mode", FieldType::Int32, "0, 1 or 2 on every link; what it selects is not settled.", Confidence::Hypothesis,
     true},
    {"40", "target", FieldType::List, "List {20 -> the sound action reference}.", Confidence::Fact, true},
    {"40/20", "targetRef", FieldType::List, "List {19 global id, 20 name} of the sound action.", Confidence::Fact,
     true},
    {"40/20/19", "targetId", FieldType::Id,
     "Global id of a sound action record (176,0,0,4), its field 22: 3 066 of the 3 074 links of the game find "
     "one in the installation.",
     Confidence::Fact, true},
    {"40/20/20", "targetName", FieldType::String,
     "Name of the sound action beside its id, Flesh Impact or Fire Bowl Loop; equal to the name of the record on "
     "2 892 of the 3 066 resolved links, the rest were renamed after the link was made.",
     Confidence::Fact, true},
};

constexpr ClassSchema kClasses[] = {
    {"objectTemplate", ClassFlag(ClassFlag::kAny, ClassFlag::kAny, 70, 0), true, Scope::Pack,
     "A prefab of the editor: the model a map entity of the same kind draws, and its ranges.", kTemplate},
    {"pointLightTemplate", ClassFlag(7, 33, 70, 0), true, Scope::Pack,
     "The template of a point light: the light block in field 70, whose fields the entities of class "
     "(4,33,70,0) carry in their field 3080; 51 templates in 17 packs, 45 global ids.",
     kPointLightTemplate},
    {"effect", ClassFlag(52, 0, 115, 0), true, Scope::Pack,
     "A particle effect of a namespace item: the particle types it is made of, each with its events.", kEffect},
    {"effectEmitter", ClassFlag(4, 0, 115, 0), true, Scope::Pack,
     "One particle type of an effect: its motion, size, image, colour and fade, and the events that spawn "
     "other types or play a sound.",
     kEffectEmitter, "effect", "1/30/1/*"},
    {"effectEvent", ClassFlag(8, 0, 115, 0), true, Scope::Pack,
     "One event of a particle type: which type it spawns, how many, and the sound it plays.", kEffectEvent,
     "effectEmitter", "50/1/*"},
    {"effectLink", ClassFlag(86, 7, 70, 0), true, Scope::Pack,
     "An effect a template names, by global id and name, with the bone it hangs off; in field 117 of the "
     "characters and in fields 41, 66, 139, 202 and 203 of the other kinds.",
     kEffectLink, "objectTemplate", "117/1/*"},
    {"soundLink", ClassFlag(88, 7, 70, 0), true, Scope::Pack,
     "A sound action a template names, by global id and name, beside the effect links of the same fields.", kSoundLink,
     "objectTemplate", "117/1/*"},
    {"action",
     ClassFlag(176, 0, 0, 4),
     true,
     Scope::Pack,
     "A sound action of a namespace item: the sound events it is made of, each naming one sound record, and the "
     "limits on how often they play.",
     kAction,
     {},
     {},
     "40/1/*"},
    {"targetPrioritySet", ClassFlag(59, 0, 70, 0), true, Scope::Pack,
     "One target priority set of the system pack, the seven of item 71 or the 34 of the objects in 60/51: the "
     "weights of the minion colours, the Overlord and the rest when a character picks a target.",
     kTargetPrioritySet, "systemTables", "71/45/1/* 60/51/1/*"},
};

} // namespace

std::span<const ClassSchema> templates()
{
    return kClasses;
}

} // namespace th::lab::tables
