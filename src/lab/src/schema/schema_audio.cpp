#include "tables.hpp"

// Sound effects. One class, and the audio file sits inside the record.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kSoundEffect[] = {
    {"1", "payload", FieldType::List, "Payload of the record: the audio file itself, RIFF or MP3.", Confidence::Fact,
     true},
    {"19", "endMarker", FieldType::Int32, "Always -1; the marker every record of the game carries.",
     Confidence::Hypothesis, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [namespace]SFX\\index.", Confidence::Fact, true},
    {"21", "name", FieldType::String, "Display name of the sound.", Confidence::Fact, true},
    {"100", "sourceFile", FieldType::String,
     "Name of the file the sound was imported from; its extension matches the magic of the payload on every record.",
     Confidence::Fact, true},
    {"101", "dataFormat", FieldType::Int32,
     "-1 keeps the payload as the file was; 1 stands on the two records that hold MP3.", Confidence::Hypothesis},
};

constexpr ClassSchema kClasses[] = {
    {"soundEffect", ClassFlag(0, 0, 161, 0), true, Scope::Pack, "One sound of the game, the audio file included.",
     kSoundEffect},
};

} // namespace

std::span<const ClassSchema> audio()
{
    return kClasses;
}

} // namespace th::lab::tables
