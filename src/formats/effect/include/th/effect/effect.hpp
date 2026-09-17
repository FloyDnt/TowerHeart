#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The particle effects of the namespace items of a pack. An effect is a list
// of particle types, which the editor calls particles (a starter, a spark, a
// puff of smoke); a particle type keeps its numbers and the events that spawn
// other types of the same effect or play a sound. Every sprite is a cell of
// one atlas, the particle map: the texture [PARTICLES]TX\0 of System
// Content1.prp cut by the CPT_ table of item 86 of System.psp.
namespace th::effect {

/// Record classes of the effect system.
namespace recordClass {
inline constexpr std::array<u8, 4> kEffect{52, 0, 115, 0};    // an effect record of a namespace item
inline constexpr std::array<u8, 4> kEmitter{4, 0, 115, 0};    // one particle type of an effect
inline constexpr std::array<u8, 4> kEvent{8, 0, 115, 0};      // one event of a particle type
inline constexpr std::array<u8, 4> kEffectLink{86, 7, 70, 0}; // a template naming an effect
inline constexpr std::array<u8, 4> kSoundLink{88, 7, 70, 0};  // a template naming a sound

[[nodiscard]] inline bool isEffect(const std::array<u8, 4>& flag)
{
    return flag == kEffect;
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
inline constexpr u32 kTargetEmitter = 50; // i32, the id of an emitter of the same effect, -1 for none
inline constexpr u32 kSoundLink = 70;     // list {21 sound name} on four events; one zero byte otherwise
inline constexpr u32 kSoundLinkName = 21;
} // namespace eventField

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
    /// The sound the event plays, from the link of field 70.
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

/// An effect or a sound an object template names: the records (86,7,70,0) and
/// (88,7,70,0) inside the wrapped lists of the template fields.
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
