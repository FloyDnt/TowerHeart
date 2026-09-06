#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <filesystem>
#include <string>
#include <vector>

// The quests of the campaign: Resources/System_Quests.spf, a list
// {10 i32 99, 1 -> [0..81]} of 82 records (92,0,70,0). The same bytes sit in
// the system pack as item 70.99. Three fields hold localisation keys of the
// SYSTEM_QUESTS_RPK dictionary; a property the record does not carry keeps its
// default, which is why most quests write only a handful of fields.
namespace th::quest {

/// Class flag of a quest record.
inline constexpr std::array<u8, 4> kQuestRecordFlag{92, 0, 70, 0};

/// Shape of a field value, as the file writes it.
enum class ValueKind : u8
{
    Byte,   // a lone byte; zero stands for a property that is not set
    Number, // i32
    Text,   // length prefixed string
    Key,    // {20 string}: a localisation key
    Count,  // {20 i32}
    Script, // {21 source lines, 22 size, 23 Lua chunk}
    Raw,    // bytes of a shape this reader does not name
};

/// One field of a quest record. The names are the properties the executable
/// lists for a quest; only the three key fields are pinned by their contents,
/// the domain and the counter are matched by the order of that property table
/// and stay a reading, not a fact.
struct Field
{
    u32 id = 0;
    std::string name; // empty when no property name is known for that id
    ValueKind kind = ValueKind::Raw;
    i32 number = 0;   // Byte, Number and Count; the size of a Script chunk
    std::string text; // Text and Key
    Span data;        // the value inside the file
};

struct Quest
{
    i32 id = 0;                 // field 1, unique over the file, 8 to 98
    std::string name;           // field 2
    std::string descriptionKey; // field 43, the key of the objective
    std::string doneKey;        // field 44, the key of the line when it is done
    std::string doneEvilKey;    // field 52, the key of the evil ending
    std::vector<Field> fields;  // every field of the record, in file order
    Span span;                  // the record inside the file

    [[nodiscard]] const Field* field(u32 fieldId) const;
};

/// Reads the 82 quest records out of the file (or out of the identical blob of
/// the system pack). Only that layout is accepted.
[[nodiscard]] Result<std::vector<Quest>> parseQuests(ByteSpan bytes);

[[nodiscard]] Result<std::vector<Quest>> loadQuests(const std::filesystem::path& path);

} // namespace th::quest
