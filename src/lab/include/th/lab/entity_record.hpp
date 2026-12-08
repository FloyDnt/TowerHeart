#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// The record of a new entity of a map, built from what the entities of the
/// 37 maps of the game carry: the class bytes from the ones of the template,
/// the fields every entity of the class (or of its family, the second class
/// byte) carries with the values most of them hold, the varying ones from the
/// request, in the order the game's own serialiser stores them.

/// The class bytes a placed entity takes from the ones of its template: the
/// same kind (the second byte), 70 and 0, and a class byte of its own that
/// the template's class picks (23 -> 20, 33 -> 32, 5 -> 4, ...); 88 253
/// entities, 53 template classes, one entity class each. None for a template
/// class no entity of the game was placed from.
[[nodiscard]] std::optional<std::array<u8, 4>> entityClassOfTemplate(const std::array<u8, 4>& templateFlag);

/// Where the bytes of a field of a new record come from.
enum class EntityFieldSource : u8
{
    Id,            // field 10, the id the map gives the entity
    Template,      // field 11, the global id of the template
    Position,      // field 20, x, y, z
    Rotation,      // field 21, the rotation asked for or the identity
    NavCellX,      // field 22, twice x rounded down
    NavCellZ,      // field 23, twice z rounded down
    StructureCell, // field 60 of a structure piece: x / 4, z / 4, y / 3, each rounded down
    QuarterTurns,  // field 61 of a structure piece: the quarter turns about y of its rotation
    TemplateBlock, // field 3080 of a point light: field 70 of its template as stored
    Default,       // the bytes most entities of the class hold
};

struct EntityFieldRule
{
    u32 id = 0;
    EntityFieldSource source = EntityFieldSource::Default;
    Bytes value; // Default: the bytes
};

/// The fields a new entity of one class is built from.
struct EntityRecordRule
{
    std::array<u8, 4> flag{};
    /// Whose records settled the rule: the class itself when the maps hold at
    /// least a hundred of them, else its family.
    std::string scope;
    /// In the order the records store them.
    std::vector<EntityFieldRule> fields;
    /// Fields more than half of the records carry that the rule has no value
    /// for and leaves out, "12 (the script name) on 219 of 220".
    std::vector<std::string> leftOut;
};

/// The rule of the class with those bytes; refused, with the field that
/// stops it, for a class whose records all carry a field the rule cannot
/// fill: the target of a spawner (42), the name of a logic entity (60), the
/// next waypoint (70), the hooks of a trigger (71), and the classes the maps
/// hold too few of to settle. A point light takes the light block of its
/// template (3080 from field 70).
[[nodiscard]] Result<EntityRecordRule> entityRecordRule(const std::array<u8, 4>& entityFlag);

/// What a new entity is made from.
struct NewEntity
{
    u32 id = 0;
    u32 templateId = 0;
    std::array<u8, 4> flag{}; // the entity class, entityClassOfTemplate()
    Vec3 position;
    std::optional<Quat> rotation; // field 21 as the file stores it, x, y, z, w
    std::optional<u8> seed;       // field 41
    /// Field 70 of the template of a point light, the block field 3080 of
    /// the new light starts as; empty for every other class.
    Bytes lightBlock;
};

struct NewEntityRecord
{
    Bytes bytes; // four class bytes and the list, laid out by the game's rule
    /// One line per field, "20 position: 310.5, 168, 262 (the request)".
    std::vector<std::string> fields;
    std::vector<std::string> leftOut;
    std::string scope;
};

/// The record of `entity` by the rule of its class: a rotation or a seed the
/// rule has no field for goes in where the sequence of the family puts it;
/// refused when the family stores no such field at all, for a point light
/// whose template gave no light block (or one that is no list), and for a
/// light block given to another class.
[[nodiscard]] Result<NewEntityRecord> entityRecordBytes(const NewEntity& entity);

/// The one order the fields of every entity of that family (the second class
/// byte) lie in on the 37 maps; empty for a byte that is no family.
[[nodiscard]] std::span<const u32> entityFieldSequence(u8 kind);

/// Where a new field goes among `present`, the ids of a record in stored
/// order, by `sequence`: in front of the first present field the sequence
/// puts behind it, at the end when none. None when the sequence does not
/// name the field.
[[nodiscard]] std::optional<size_t> fieldInsertIndex(std::span<const u32> sequence, std::span<const u32> present,
                                                     u32 field);

/// Field 60 of a structure piece from its position: x / 4, z / 4 and y / 3,
/// each rounded down (29 814 of 29 814 structures).
[[nodiscard]] std::array<i32, 3> structureCell(const Vec3& position);

/// Field 61 of a structure piece from its rotation: the quarter turns about
/// y, 0 to 3 (14 207 of the 14 211 structures that store a rotation, and 0 on
/// the 15 603 that store none).
[[nodiscard]] u32 quarterTurns(const Quat& rotation);

/// Whether the rotation is a whole number of quarter turns about y, each part
/// within 1e-4 of the rotation quarterTurns() gives (the sign of all four
/// aside): the only turn a structure piece takes, since the game turns it by
/// field 61 alone.
[[nodiscard]] bool isQuarterTurn(const Quat& rotation);

/// A rotation from yaw (about y), pitch (about x) and roll (about z) in
/// degrees, the roll applied first, as the inspector shows them.
[[nodiscard]] Quat rotationFromAngles(f32 yaw, f32 pitch, f32 roll);

/// "x,y,z,w" with nine significant digits, and back.
[[nodiscard]] std::string rotationText(const Quat& rotation);
[[nodiscard]] Result<Quat> parseRotation(std::string_view text);
[[nodiscard]] Result<Vec3> parsePosition(std::string_view text);

} // namespace th::lab
