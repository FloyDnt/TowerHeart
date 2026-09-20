#include "tables.hpp"

// Object templates: the records of the namespace items of a pack. The second
// flag byte is the kind, and the kind decides which id carries the model, so
// all four model slots are named separately.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kTemplate[] = {
    {"1", "payload", FieldType::List, "Payload of the record; empty on 8 194 of the namespace records.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String,
     "Chunk of the record, [namespace]<editor group id>\\index; the middle part is the folder of branch 30.",
     Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the template.", Confidence::Fact, true},
    {"22", "globalId", FieldType::Id,
     "Global id, the pack id that created the template shifted left by 22 plus its index; a map entity names it.",
     Confidence::Fact, true},
    {"30", "itemModel", FieldType::Ref, "Model of an item template, kind 32.", Confidence::Fact},
    {"31", "model", FieldType::Ref,
     "Model of a light or zone, destructible prop or object template, kinds 33, 48 "
     "and 70.",
     Confidence::Fact},
    {"33", "viewDistance", FieldType::Float32,
     "Distance the object stays visible over, 20 to 1000; a number only on the kinds 70 and 48.", Confidence::Fact},
    {"34", "fadeDistance", FieldType::Float32,
     "Distance the object fades over, 5 to 60, on the kinds 70 and 48; a walkable mesh chunk on a structure.",
     Confidence::Fact},
    {"36", "minScale", FieldType::Float32, "Lower end of the random scale, on the kinds 70 and 48.", Confidence::Fact},
    {"37", "maxScale", FieldType::Float32, "Upper end of the random scale, on the kinds 70 and 48.", Confidence::Fact},
    {"50", "structureModel", FieldType::Ref, "Model of a structure template, kind 80.", Confidence::Fact},
    {"67", "spawnerModel", FieldType::Ref,
     "Model of a spawner or character template, kind 64; an animation chunk on five objects.", Confidence::Fact},
};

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
    {"61", "soundFrequency", FieldType::Int32, "SFX Frequency of the editor, -1 on 9 756 and 44100 on 28.",
     Confidence::Hypothesis},
    {"63", "soundVolume", FieldType::Float32, "SFX Volume (0-1) of the editor, 1 on 9 742 of 9 832.",
     Confidence::Hypothesis},
    {"65", "soundMinDistance", FieldType::Float32, "SFX Min Distance of the editor, 5 on 9 630 of 9 828.",
     Confidence::Hypothesis},
    {"66", "soundMaxDistance", FieldType::Float32, "SFX Max Distance of the editor, 80 on 9 622 of 9 828.",
     Confidence::Hypothesis},
    {"70", "soundLink", FieldType::List, "One zero byte on all but four events; {21 name} names the sound.",
     Confidence::Fact, true},
    {"70/21", "soundName", FieldType::String, "Name of the sound the event plays, SoulAbsorb.", Confidence::Fact},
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
    {"40", "target", FieldType::List, "List {20 -> the sound reference}.", Confidence::Fact, true},
    {"40/20", "targetRef", FieldType::List, "List {19 id, 20 name} of the sound.", Confidence::Fact, true},
    {"40/20/19", "targetId", FieldType::Id, "Id of the sound record.", Confidence::Fact, true},
    {"40/20/20", "targetName", FieldType::String, "Name of the sound record, flesh or fire.", Confidence::Fact, true},
};

constexpr ClassSchema kClasses[] = {
    {"objectTemplate", ClassFlag(ClassFlag::kAny, ClassFlag::kAny, 70, 0), true, Scope::Pack,
     "A prefab of the editor: the model a map entity of the same kind draws, and its ranges.", kTemplate},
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
     "A sound a template names, by id and name, beside the effect links of the same fields.", kSoundLink,
     "objectTemplate", "117/1/*"},
};

} // namespace

std::span<const ClassSchema> templates()
{
    return kClasses;
}

} // namespace th::lab::tables
