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

constexpr ClassSchema kClasses[] = {
    {"objectTemplate", ClassFlag(ClassFlag::kAny, ClassFlag::kAny, 70, 0), true, Scope::Pack,
     "A prefab of the editor: the model a map entity of the same kind draws, and its ranges.", kTemplate},
};

} // namespace

std::span<const ClassSchema> templates()
{
    return kClasses;
}

} // namespace th::lab::tables
