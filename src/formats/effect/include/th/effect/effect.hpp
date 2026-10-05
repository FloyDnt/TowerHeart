#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The particle effects and the sound actions of the namespace items of a
// pack. An effect is a list of particle types, which the editor calls
// particles (a starter, a spark, a puff of smoke); a particle type keeps its
// numbers and the events that spawn other types of the same effect or play a
// sound. Every sprite is a cell of one atlas, the particle map: the texture
// [PARTICLES]TX\0 of System Content1.prp cut by the CPT_ table of item 86 of
// System.psp. A sound action (the catalog kind "action", the engine's
// TGCSFXSettings) is a list of the same event records, each naming one sound
// record by chunk and name: the variants a template plays through its sound
// links, and the system pack binds to interface events in item 78.
namespace th::effect {

/// Record classes of the effect system.
namespace recordClass {
inline constexpr std::array<u8, 4> kEffect{52, 0, 115, 0};           // an effect record of a namespace item
inline constexpr std::array<u8, 4> kEmitter{4, 0, 115, 0};           // one particle type of an effect
inline constexpr std::array<u8, 4> kEvent{8, 0, 115, 0};             // one event of a particle type
inline constexpr std::array<u8, 4> kEffectLink{86, 7, 70, 0};        // a template naming an effect
inline constexpr std::array<u8, 4> kSoundLink{88, 7, 70, 0};         // a template naming a sound action
inline constexpr std::array<u8, 4> kAction{176, 0, 0, 4};            // a sound action record of a namespace item
inline constexpr std::array<u8, 4> kTargetPrioritySet{59, 0, 70, 0}; // one set of item 71 of System.psp

[[nodiscard]] inline bool isEffect(const std::array<u8, 4>& flag)
{
    return flag == kEffect;
}

[[nodiscard]] inline bool isAction(const std::array<u8, 4>& flag)
{
    return flag == kAction;
}
} // namespace recordClass

/// Field ids of an effect record.
namespace effectField {
inline constexpr u32 kPayload = 1;        // list {30}
inline constexpr u32 kEmitters = 30;      // list {10 next id, 1 -> emitter records}
inline constexpr u32 kNextEmitterId = 10; // i32, above every emitter id of the effect
inline constexpr u32 kEmitterList = 1;    // the emitter records, or one zero byte for none
inline constexpr u32 kEndMarker = 19;     // i32 -1
inline constexpr u32 kChunk = 20;         // "[15]3\8"
inline constexpr u32 kName = 21;
inline constexpr u32 kGlobalId = 22; // u32, the same global id every namespace record carries
inline constexpr u32 kFlag = 23;     // one byte, 1 on every record of the game
} // namespace effectField

/// Field ids of a particle type. The ids whose reading rests on the values of
/// every record are here; what the rest of the numbers mean is the business of
/// the schema, which marks its readings as hypotheses.
namespace emitterField {
inline constexpr u32 kId = 1;         // i32, unique inside the effect
inline constexpr u32 kName = 2;       // "Starter", "Fire Loop"
inline constexpr u32 kNameAgain = 20; // the name once more, on a third of the records
inline constexpr u32 kEvents = 50;    // list {10 next id, 1 -> event records}
inline constexpr u32 kNextEventId = 10;
inline constexpr u32 kEventList = 1;
inline constexpr u32 kImageMin = 52; // i32, cell of the particle map, -1 for none
inline constexpr u32 kImageMax = 59; // i32, the same; equal to kImageMin on most records
inline constexpr u32 kColorMin = 58; // packed colour, bytes red, green, blue by rising address
inline constexpr u32 kColorMax = 69; // the same
} // namespace emitterField

/// Field ids of an event.
namespace eventField {
inline constexpr u32 kId = 1;
inline constexpr u32 kName = 2;
inline constexpr u32 kNameAgain = 20;
inline constexpr u32 kTargetEmitter = 50;  // i32, the id of an emitter of the same effect, -1 for none
inline constexpr u32 kSoundLink = 70;      // list {20 sound chunk, 21 sound name}; one zero byte on most effect events
inline constexpr u32 kSoundLinkChunk = 20; // "[OVERLORD]SFX\304", a record of the main list of a pack
inline constexpr u32 kSoundLinkName = 21;
} // namespace eventField

/// Field ids of a sound action record (176,0,0,4). Field 1 is one zero byte;
/// the payload sits in field 40.
namespace actionField {
inline constexpr u32 kPayload = 1; // one zero byte on every record of the game
inline constexpr u32 kEndMarker = 19;
inline constexpr u32 kChunk = 20; // "[23]0\0"
inline constexpr u32 kName = 21;
inline constexpr u32 kGlobalId = 22;
inline constexpr u32 kFlag = 23;            // one byte, 1 on every record of the game
inline constexpr u32 kEvents = 40;          // list {10 next id, 1 -> event records, 20, 21, 22}
inline constexpr u32 kNextEventId = 10;     // i32, above every event id of the action
inline constexpr u32 kEventList = 1;        // the event records (8,0,115,0), or one zero byte for none
inline constexpr u32 kMaxSimultaneous = 20; // i32 1..16 on 572 records; MaxSimultaneous of the editor (hypothesis)
inline constexpr u32 kNextDelay = 21;       // f32 seconds on 533; NextDelay of the editor (hypothesis)
inline constexpr u32 kNextDelaySpread = 22; // f32 on 528; NextDelay (+-) of the editor (hypothesis)
} // namespace actionField

/// Field ids of a target priority set (59,0,70,0), the records of item 71 of
/// System.psp. The weights follow the property names of the editor, Brown,
/// Red, Green, Blue and Overlord Priority, in the order of the ids; the one
/// set for a cutscene beast carries 1 in field 25 and nothing else, so 25 is
/// read as the weight of the characters that are neither minions nor the
/// Overlord (hypothesis).
namespace priorityField {
inline constexpr u32 kId = 1;
inline constexpr u32 kName = 2;
inline constexpr u32 kBrown = 20;
inline constexpr u32 kRed = 21;
inline constexpr u32 kGreen = 22;
inline constexpr u32 kBlue = 23;
inline constexpr u32 kOthers = 25;
inline constexpr u32 kOverlord = 26;
} // namespace priorityField

/// Field ids of the behaviour records a character template keeps in field
/// 112: the records of (x,64,70,0) and (x,73,70,0) under 112/20, each with its
/// name in field 20. A chase behaviour (61,64,70,0) and a guard behaviour
/// (1,73,70,0) name their target priority set in field 32 as {20 set id}: 46
/// behaviours of the game, the Wisp, the Zombie and the Fallen Knight pointing
/// at the sets named after them.
namespace behaviourField {
inline constexpr u32 kBehaviours = 112;
inline constexpr u32 kBehaviourList = 20;
inline constexpr u32 kName = 20;
inline constexpr u32 kPrioritySet = 32;
inline constexpr u32 kPrioritySetId = 20;
} // namespace behaviourField

/// Field ids of a link record inside an object template.
namespace linkField {
inline constexpr u32 kBone = 22;      // name of the bone the effect hangs off
inline constexpr u32 kTarget = 40;    // list {20 -> {19 global id, 21 name}, 21 offset, 22}
inline constexpr u32 kTargetRef = 20; // list {19 global id, 20 name}
inline constexpr u32 kTargetId = 19;  // u32 global id of the effect or the sound
inline constexpr u32 kTargetName = 20;
inline constexpr u32 kOffset = 21; // three floats
} // namespace linkField

/// One stored field of an emitter or an event, read by its size: four bytes
/// are a number kept both ways, twelve bytes three floats, a length prefixed
/// printable text a string, one byte a byte, a list a list; the rest stays raw.
struct Field
{
    enum class Kind : u8
    {
        Number,
        Vec3,
        Text,
        Byte,
        List,
        Raw
    };

    u32 id = 0;
    Kind kind = Kind::Raw;
    u64 size = 0;
    i32 asInt = 0;
    f32 asFloat = 0.0f;
    Vec3 vec3;
    std::string text;
    u8 byte = 0;
};

[[nodiscard]] const char* fieldKindName(Field::Kind kind);

/// A colour as the records pack it: red in the low byte.
struct Rgb
{
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
};

[[nodiscard]] Rgb unpackRgb(i32 packed);

struct Event
{
    i32 id = -1; // -1 when the record carries no field 1
    std::string name;
    std::vector<Field> fields; // every field of the record, in file order
    /// Field 50 when it is not -1: the emitter this event spawns.
    std::optional<i32> targetEmitter;
    /// The sound the event plays, from the link of field 70: the chunk of a
    /// sound record and the cached name of that record.
    std::string soundChunk;
    std::string soundName;

    [[nodiscard]] const Field* field(u32 fieldId) const;
};

struct Emitter
{
    i32 id = -1; // -1 on the three records of the game without a field 1
    std::string name;
    std::vector<Field> fields; // every field of the record, in file order
    i32 nextEventId = 0;
    std::vector<Event> events;

    [[nodiscard]] const Field* field(u32 fieldId) const;
    /// Cells of the particle map, when the record names one (-1 means none).
    [[nodiscard]] std::optional<i32> imageMin() const;
    [[nodiscard]] std::optional<i32> imageMax() const;
    [[nodiscard]] std::optional<Rgb> colorMin() const;
    [[nodiscard]] std::optional<Rgb> colorMax() const;
};

struct Effect
{
    std::string chunk;
    std::string name;
    u32 globalId = 0;
    u8 flag = 0; // field 23
    i32 nextEmitterId = 0;
    std::vector<Emitter> emitters;

    [[nodiscard]] const Emitter* emitter(i32 id) const;
    [[nodiscard]] size_t eventCount() const;
};

[[nodiscard]] Result<Effect> parseEffect(ByteSpan file, const container::AssetRecord& record);

/// A sound action: the events it is made of, each playing one sound record,
/// chosen by the game as the variants of one noise ("Send Minion Voice" holds
/// 42 lines, "Beetle Walk" three footsteps).
struct Action
{
    std::string chunk;
    std::string name;
    u32 globalId = 0;
    u8 flag = 0; // field 23
    i32 nextEventId = 0;
    std::optional<i32> maxSimultaneous; // field 40/20
    std::optional<f32> nextDelay;       // field 40/21
    std::optional<f32> nextDelaySpread; // field 40/22
    std::vector<Event> events;

    [[nodiscard]] const Event* event(i32 id) const;
};

[[nodiscard]] Result<Action> parseAction(ByteSpan file, const container::AssetRecord& record);

/// Reads the sound action records of the namespace items of one pack.
class ActionLoader
{
public:
    explicit ActionLoader(const container::Pack& pack);

    /// Every action record, in file order.
    [[nodiscard]] const std::vector<container::AssetRecord>& actions() const { return m_records; }

    [[nodiscard]] Result<Action> load(const container::AssetRecord& record) const;

    /// The records whose chunk or name matches, case-insensitively.
    [[nodiscard]] std::vector<const container::AssetRecord*> find(std::string_view chunkOrName) const;

    /// The record whose global id (field 22) is `globalId`, or null.
    [[nodiscard]] const container::AssetRecord* byGlobalId(u32 globalId) const;

private:
    const container::Pack& m_pack;
    std::vector<container::AssetRecord> m_records;
    std::vector<u32> m_globalIds; // beside m_records
};

/// One set of item 71 of System.psp: the weights the minions and the
/// Overlord carry when a character picks a target. A weight the record does
/// not store is nullopt, which the sets use for "never".
struct TargetPrioritySet
{
    i32 id = -1;
    std::string name;
    std::optional<i32> brown;
    std::optional<i32> red;
    std::optional<i32> green;
    std::optional<i32> blue;
    std::optional<i32> others;
    std::optional<i32> overlord;
    std::vector<Field> fields; // every field of the record, in file order

    [[nodiscard]] const Field* field(u32 fieldId) const;
};

/// Item 71 of System.psp: {40 f32, 43 byte, 45 -> {10 next id, 1 -> sets}, 46 f32}.
struct TargetPriorities
{
    f32 range = 0.0f;    // field 40, 10 in the game; what it measures is not settled
    u8 flag = 0;         // field 43
    i32 nextSetId = 0;   // field 45/10
    f32 rangeTwo = 0.0f; // field 46, 10 in the game
    std::vector<TargetPrioritySet> sets;

    [[nodiscard]] const TargetPrioritySet* set(i32 id) const;
};

inline constexpr u32 kTargetPrioritiesItem = 71;

[[nodiscard]] Result<TargetPriorities> loadTargetPriorities(const container::Pack& systemPack);

/// One slot of item 78 of System.psp: an event of the engine (a field id
/// of the item) bound to a record of the system pack by global id and name,
/// a sound action on 54 slots and a particle effect on the three others.
struct ActionSlot
{
    u32 slot = 0; // the field id inside item 78, 41 to 115
    u32 targetId = 0;
    std::string name;
};

/// Item 78 of System.psp: {40 i32 version}, the bound slots, and twelve
/// numbers among them (82 i32 128, 83 f32 0.7, 89, 90, 102, 109 floats, 101
/// and 104 to 108 the i32 5121 again) whose meaning is not settled.
struct ActionSlots
{
    i32 version = 0;                 // field 40, 5121 in the game
    std::vector<Field> parameters;   // every entry that is a number or a byte, field 40 included
    std::vector<ActionSlot> entries; // the bound slots; named entries, Qt defines slots as a macro
};

inline constexpr u32 kActionSlotsItem = 78;

[[nodiscard]] Result<ActionSlots> loadActionSlots(const container::Pack& systemPack);

/// A behaviour of a character template that names a target priority set,
/// the "Target priorities to use when picking targets" of the editor.
struct PriorityLink
{
    std::array<u8, 4> behaviourClass{};
    std::string behaviourName;
    i32 setId = -1;
};

/// The behaviours of a template that carry field 32, in file order; empty
/// for a template that is not a character or keeps no such behaviour.
[[nodiscard]] std::vector<PriorityLink> priorityLinksOf(ByteSpan file, const container::AssetRecord& templateRecord);

/// One cell of the particle map as the table stores it: the left and right
/// u, the bottom and top v, v growing downwards so that bottom > top; each
/// edge sits half a texel inside the cell.
struct AtlasCell
{
    f32 left = 0.0f;
    f32 bottom = 0.0f;
    f32 right = 0.0f;
    f32 top = 0.0f;
};

/// The particle map: a magic, one byte, then sixteen bytes per cell. "CPT_"
/// lists the 95 cells of the PC atlas, "CPTX" 88 cells of another layout.
struct ParticleMap
{
    std::string magic;
    std::vector<AtlasCell> cells;
};

inline constexpr u32 kParticleMapItem = 86;        // top level item of System.psp: {10 size, 11 CPT_ table}
inline constexpr u32 kParticleMapConsoleItem = 87; // the same with the CPTX table
inline constexpr std::string_view kParticleMapTexture = "[PARTICLES]TX\\0"; // in System Content1.prp

/// Reads a table out of the bytes that start with its magic.
[[nodiscard]] Result<ParticleMap> parseParticleMap(ByteSpan table);

/// Reads the table of top level item `item` of the system pack.
[[nodiscard]] Result<ParticleMap> loadParticleMap(const container::Pack& systemPack, u32 item = kParticleMapItem);

/// An effect or a sound action an object template names: the records
/// (86,7,70,0) and (88,7,70,0) inside the wrapped lists of the template
/// fields. A sound link names a record of the "action" kind by its global id.
struct EffectLink
{
    u32 hostField = 0; // field of the template the link sits in
    bool sound = false;
    u32 globalId = 0;
    std::string name;
    std::string bone;
    Vec3 offset;
};

/// Every link of a template record, in file order.
[[nodiscard]] std::vector<EffectLink> effectLinksOf(ByteSpan file, const container::AssetRecord& templateRecord);

/// Reads the effect records of the namespace items of one pack.
class EffectLoader
{
public:
    explicit EffectLoader(const container::Pack& pack);

    /// Every effect record, in file order.
    [[nodiscard]] const std::vector<container::AssetRecord>& effects() const { return m_records; }

    [[nodiscard]] Result<Effect> load(const container::AssetRecord& record) const;

    /// The records whose chunk or name matches, case-insensitively.
    [[nodiscard]] std::vector<const container::AssetRecord*> find(std::string_view chunkOrName) const;

private:
    const container::Pack& m_pack;
    std::vector<container::AssetRecord> m_records;
};

} // namespace th::effect
