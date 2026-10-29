#include <th/container/writer.hpp>
#include <th/core/strings.hpp>
#include <th/lab/entity_record.hpp>
#include <th/map/map.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace th::lab {

namespace {

constexpr double kPi = 3.14159265358979323846;

/// The class byte of the entity a template of (templateClass, kind) places;
/// the kind and the bytes 70, 0 are the template's.
struct ClassPair
{
    u8 kind;
    u8 templateClass;
    u8 entityClass;
};

// Every pair one of the 88 253 placed entities of the game resolves to; two
// template ids that two records of different classes carry (packs sharing the
// pack id 17) resolve through the copy of the entity's kind.
constexpr ClassPair kClassPairs[] = {
    // objects
    {70, 7, 4},
    {70, 11, 8},
    {70, 23, 20},
    {70, 27, 24},
    {70, 33, 32},
    {70, 41, 38},
    {70, 49, 52},
    {70, 53, 56},
    {70, 57, 60},
    {70, 62, 65},
    {70, 67, 70},
    {70, 88, 85},
    {70, 97, 94},
    {70, 101, 98},
    {70, 105, 102},
    {70, 106, 107},
    {70, 118, 115},
    {70, 119, 128},
    {70, 129, 132},
    {70, 135, 134},
    {70, 145, 142},
    // structures
    {80, 5, 4},
    {80, 19, 18},
    {80, 24, 23},
    {80, 28, 27},
    {80, 33, 32},
    {80, 53, 52},
    {80, 66, 65},
    {80, 71, 70},
    {80, 80, 79},
    {80, 85, 84},
    // destructible props
    {48, 13, 10},
    {48, 19, 16},
    {48, 24, 21},
    {48, 40, 37},
    {48, 74, 71},
    {48, 91, 88},
    // items
    {32, 11, 10},
    {32, 15, 14},
    {32, 17, 16},
    {32, 23, 22},
    {32, 27, 26},
    {32, 55, 54},
    {32, 57, 56},
    {32, 63, 62},
    {32, 67, 66},
    // lights and zones
    {33, 3, 0},
    {33, 7, 4},
    {33, 23, 22},
    {33, 30, 27},
    {33, 32, 31},
    // spawners
    {64, 3, 22},
    {64, 40, 38},
};

// The stored order of the fields of the entities of each family: every
// record of the 37 maps keeps its fields in this order (0 pairs stored the
// other way round within a family; the families differ from each other).
constexpr u32 kSequenceLogic[] = {10, 11, 12, 60, 61, 62, 63, 64, 65, 66, 67, 68};
constexpr u32 kSequenceItem[] = {10, 11, 12, 20, 21, 22, 23, 24};
constexpr u32 kSequenceLight[] = {10, 11, 12, 20, 21, 22, 23, 24, 28, 29, 40, 41, 42, 60, 63, 64, 3080, 3081};
constexpr u32 kSequenceProp[] = {10, 11, 12, 20, 21, 22, 23, 24, 28, 29, 40, 41, 42, 60, 61, 50,
                                 51, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75};
constexpr u32 kSequenceSpawner[] = {10, 11, 12, 20, 21, 22, 23, 24, 41, 42, 46, 48, 49, 50,
                                    51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 500};
constexpr u32 kSequenceObject[] = {10, 11, 12, 20, 21, 22, 23, 24, 28, 29, 40, 41, 42, 30, 50, 51, 53, 60,  61, 62,
                                   63, 64, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80, 81, 82, 83, 84, 100, 101};
constexpr u32 kSequenceStructure[] = {10, 11, 12, 20, 21, 26, 60,  61,  62,  66,  70,  71,  72,  73,  74,
                                      75, 76, 77, 78, 79, 81, 110, 111, 112, 113, 114, 115, 116, 117, 120};

template <typename T>
Bytes bytesOf(T value)
{
    Bytes out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}

/// `{10 -> i32 257}`, the empty script slot every hook list of the game
/// stores (257 names no script).
Bytes emptySlot()
{
    const Bytes marker = bytesOf<i32>(257);
    Result<Bytes> list = container::buildList(std::initializer_list<container::NewListEntry>{{10, ByteSpan(marker)}});
    return list ? *list : Bytes();
}

/// A list of empty script slots under the ids given.
Bytes slots(std::initializer_list<u32> ids)
{
    const Bytes slot = emptySlot();
    std::vector<container::NewListEntry> entries;
    for (const u32 id : ids) {
        entries.push_back({id, ByteSpan(slot)});
    }
    Result<Bytes> list = container::buildList(entries);
    return list ? *list : Bytes();
}

/// `{id -> inner}`.
Bytes wrap(u32 id, const Bytes& inner)
{
    Result<Bytes> list = container::buildList(std::initializer_list<container::NewListEntry>{{id, ByteSpan(inner)}});
    return list ? *list : Bytes();
}

EntityFieldRule from(u32 id, EntityFieldSource source)
{
    EntityFieldRule rule;
    rule.id = id;
    rule.source = source;
    return rule;
}

EntityFieldRule fixed(u32 id, Bytes value)
{
    EntityFieldRule rule;
    rule.id = id;
    rule.source = EntityFieldSource::Default;
    rule.value = std::move(value);
    return rule;
}

const Bytes& emptyList()
{
    static const Bytes kEmpty{0};
    return kEmpty;
}

/// The fields a placed entity of the family carries: the id, the template,
/// the position, the rotation (where the family stores one on more than half
/// of its records), the navigation cell, and the constants.
std::vector<EntityFieldRule> placedBase(bool rotation, bool cullGroup, bool flagByte, bool oneByte)
{
    std::vector<EntityFieldRule> out{from(10, EntityFieldSource::Id), from(11, EntityFieldSource::Template),
                                     from(20, EntityFieldSource::Position)};
    if (rotation) {
        out.push_back(from(21, EntityFieldSource::Rotation));
    }
    out.push_back(from(22, EntityFieldSource::NavCellX));
    out.push_back(from(23, EntityFieldSource::NavCellZ));
    if (cullGroup) {
        out.push_back(fixed(24, bytesOf<i32>(127)));
    }
    if (flagByte) {
        out.push_back(fixed(40, Bytes{0}));
    }
    if (oneByte) {
        out.push_back(fixed(42, Bytes{1}));
    }
    return out;
}

/// The eight slot lists 110 to 117 of the structure classes 18 and 23.
void addStructureSlots(std::vector<EntityFieldRule>& fields)
{
    for (u32 id = 110; id <= 117; ++id) {
        fields.push_back(fixed(id, wrap(20, slots({30, 31}))));
    }
}

Error refused(const std::array<u8, 4>& flag, std::string_view scope, std::string_view field)
{
    return Error(str::format("no record is built for an entity of class ({},{},70,0): every {} carries {}, which "
                             "nothing in the request fills",
                             static_cast<int>(flag[0]), static_cast<int>(flag[1]), scope, field));
}

Error tooFew(const std::array<u8, 4>& flag, size_t records, std::string_view field)
{
    return Error(str::format("no record is built for an entity of class ({},{},70,0): the {} entities of the class "
                             "on the maps of the game carry {}, too few of them to settle its value",
                             static_cast<int>(flag[0]), static_cast<int>(flag[1]), records, field));
}

size_t rankOf(std::span<const u32> sequence, u32 field)
{
    const auto found = std::find(sequence.begin(), sequence.end(), field);
    return found == sequence.end() ? sequence.size() : static_cast<size_t>(found - sequence.begin());
}

std::string floatText(f32 value)
{
    char text[48];
    std::snprintf(text, sizeof text, "%.9g", static_cast<double>(value));
    return text;
}

Result<std::vector<f32>> parseNumbers(std::string_view text, size_t count, std::string_view what)
{
    std::vector<f32> out;
    for (const std::string& part : str::split(text, ',')) {
        const std::string number = str::trim(part);
        f32 value = 0.0f;
        const char* end = number.data() + number.size();
        const std::from_chars_result parsed = std::from_chars(number.data(), end, value);
        if (number.empty() || parsed.ec != std::errc() || parsed.ptr != end) {
            return Error(str::format("{} is not a number of {}", number, what));
        }
        out.push_back(value);
    }
    if (out.size() != count) {
        return Error(str::format("{} takes {} numbers separated by commas, {} were given", what, count, out.size()));
    }
    return out;
}

} // namespace

std::optional<std::array<u8, 4>> entityClassOfTemplate(const std::array<u8, 4>& templateFlag)
{
    if (templateFlag[2] != 70 || templateFlag[3] != 0) {
        return std::nullopt;
    }
    for (const ClassPair& pair : kClassPairs) {
        if (pair.kind == templateFlag[1] && pair.templateClass == templateFlag[0]) {
            return std::array<u8, 4>{pair.entityClass, pair.kind, 70, 0};
        }
    }
    return std::nullopt;
}

std::span<const u32> entityFieldSequence(u8 kind)
{
    switch (kind) {
    case 0: return kSequenceLogic;
    case 32: return kSequenceItem;
    case 33: return kSequenceLight;
    case 48: return kSequenceProp;
    case 64: return kSequenceSpawner;
    case 70: return kSequenceObject;
    case 80: return kSequenceStructure;
    default: return {};
    }
}

Result<EntityRecordRule> entityRecordRule(const std::array<u8, 4>& entityFlag)
{
    if (entityFlag[2] != 70 || entityFlag[3] != 0) {
        return Error(str::format("({},{},{},{}) is not the class of an entity", static_cast<int>(entityFlag[0]),
                                 static_cast<int>(entityFlag[1]), static_cast<int>(entityFlag[2]),
                                 static_cast<int>(entityFlag[3])));
    }
    const u8 cls = entityFlag[0];
    const u8 kind = entityFlag[1];
    EntityRecordRule rule;
    rule.flag = entityFlag;
    rule.scope = str::format("class ({},{},70,0)", static_cast<int>(cls), static_cast<int>(kind));
    const auto scriptNameOut = [&rule](size_t carriers, size_t records) {
        rule.leftOut.push_back(str::format("12 (the script name) on {} of {}, no name in common", carriers, records));
    };
    switch (kind) {
    case 70: {
        // objects: 41 505 placed; 21 on 41 361, 22 and 23 on about 39 200,
        // 24 (127 on 30 526 of 39 162), 40 (0 on 40 931 of 41 505), 42 (1 on
        // all 39 231)
        rule.fields = placedBase(true, true, true, cls != 132);
        switch (cls) {
        case 8:
        case 20:
            // two empty hook slots in 30: 3 628 of 3 650, 6 775 of 6 852
            rule.fields.push_back(fixed(30, slots({30, 31})));
            break;
        case 52:
            rule.fields.push_back(fixed(60, emptyList()));
            rule.fields.push_back(fixed(61, slots({30, 31, 32, 33, 34})));
            break;
        case 56:
            // a waypoint marker: the next marker of its path in 70 (an empty
            // list on 1 889 of 3 198) and three empty lists
            for (const u32 id : {70u, 71u, 72u, 73u}) {
                rule.fields.push_back(fixed(id, emptyList()));
            }
            scriptNameOut(3108, 3198);
            break;
        case 65: rule.fields.push_back(fixed(75, slots({41, 42}))); break;
        case 70:
            rule.fields.push_back(fixed(70, emptyList()));
            rule.fields.push_back(fixed(71, emptyList()));
            scriptNameOut(219, 220);
            break;
        case 94: rule.fields.push_back(fixed(50, wrap(20, emptyList()))); break;
        case 132: rule.fields.push_back(fixed(51, slots({30}))); break;
        case 38: return refused(entityFlag, "trigger", "field 71, the hooks of its scripts");
        case 60: return refused(entityFlag, "character spawner", "field 70, the spawn group it brings in");
        case 85: return refused(entityFlag, "entity of the class", "field 71, the hooks of its scripts");
        case 115: return refused(entityFlag, "blocker", "field 60, a number of its own");
        case 134: return refused(entityFlag, "item spawner", "field 70, an id of its own");
        case 98: return tooFew(entityFlag, 5, "fields 12, 71 and 72");
        case 102: return tooFew(entityFlag, 20, "fields 71, 72 and 80");
        case 107: return tooFew(entityFlag, 6, "fields 60 and 63");
        case 142: return tooFew(entityFlag, 66, "fields 71, 72, 79 and 80");
        case 4:
        case 24:
        case 32:
        case 128: break; // the fields of the family alone
        default: rule.scope = "family 70"; break;
        }
        break;
    }
    case 80: {
        // structures: 29 814 placed; 60 is the cell of the position and 61
        // the quarter turns on all of them, 62 an empty list on 22 588; 21 on
        // 14 211 only, so a rotation goes in when one is asked for, except on
        // the classes that store one on most of theirs
        rule.fields = {from(10, EntityFieldSource::Id),           from(11, EntityFieldSource::Template),
                       from(20, EntityFieldSource::Position),     from(60, EntityFieldSource::StructureCell),
                       from(61, EntityFieldSource::QuarterTurns), fixed(62, emptyList())};
        switch (cls) {
        case 4: break;
        case 14: rule.fields.push_back(from(21, EntityFieldSource::Rotation)); break;
        case 18:
            addStructureSlots(rule.fields);
            scriptNameOut(305, 400);
            break;
        case 23:
            rule.fields.push_back(from(21, EntityFieldSource::Rotation));
            addStructureSlots(rule.fields);
            rule.fields.push_back(fixed(120, wrap(60, slots({30, 31, 32, 33, 34}))));
            scriptNameOut(87, 102);
            break;
        case 27:
            rule.fields.push_back(fixed(70, bytesOf<i32>(0)));
            rule.fields.push_back(fixed(72, slots({30, 31, 32})));
            rule.fields.push_back(fixed(74, emptyList()));
            rule.fields.push_back(fixed(76, emptyList()));
            break;
        case 32: return refused(entityFlag, "entity of the class", "field 62, a list of its own");
        case 79: return refused(entityFlag, "entity of the class", "field 74, a value of its own");
        case 52: return tooFew(entityFlag, 1, "fields 12, 70, 71 and 75 to 81");
        case 65: return tooFew(entityFlag, 1, "fields 12, 70 and 71");
        case 70: return tooFew(entityFlag, 1, "fields 12, 70 and 71");
        case 84: return tooFew(entityFlag, 1, "field 12");
        default: rule.scope = "family 80"; break;
        }
        break;
    }
    case 48: {
        // destructible props: 9 038 placed; the hook list 61 with five empty
        // slots on 7 752 of the 8 558 that carry it
        rule.fields = placedBase(true, true, true, true);
        if (cls != 10 && cls != 71) {
            rule.fields.push_back(fixed(61, wrap(60, slots({30, 31, 32, 33, 34}))));
        }
        switch (cls) {
        case 10: scriptNameOut(356, 385); break;
        case 21: break;
        case 37:
            rule.fields.push_back(fixed(50, bytesOf<f32>(-1.0f)));
            rule.fields.push_back(fixed(51, bytesOf<f32>(-1.0f)));
            scriptNameOut(170, 242);
            break;
        case 71:
            rule.fields.push_back(fixed(62, wrap(10, slots({30, 31}))));
            rule.fields.push_back(fixed(67, Bytes{1}));
            rule.fields.push_back(fixed(71, bytesOf<i32>(2)));
            rule.leftOut.push_back("60 on 51 of 72, no value on half of them");
            rule.leftOut.push_back("63 on 38 of 72, no value on half of them");
            rule.leftOut.push_back("66 on 71 of 72, a list of its own");
            break;
        case 16: return tooFew(entityFlag, 24, "field 60");
        case 88: return refused(entityFlag, "entity of the class", "field 62, a list of its own");
        default: rule.scope = "family 48"; break;
        }
        break;
    }
    case 32: {
        // items: 749 placed; 24 on 714 of them with no value on half (127 on
        // 277), so it goes in where the class holds 127 on most of its records
        rule.fields = placedBase(true, false, false, false);
        switch (cls) {
        case 12:
        case 14:
        case 16:
        case 22:
        case 26:
        case 54:
        case 56:
        case 62: rule.fields.push_back(fixed(24, bytesOf<i32>(127))); break;
        case 66: rule.leftOut.push_back("24 (the cull group) on 327 of 348, no value on half of them"); break;
        case 10:
            return refused(entityFlag, "item of the class",
                           "field 24, the cull group, with no value most of them hold");
        default:
            rule.scope = "family 32";
            rule.leftOut.push_back("24 (the cull group) on 714 of 749, no value on half of them");
            break;
        }
        break;
    }
    case 33: {
        // lights and zones: 3 905 placed; the point lights (class 4, 3 704 of
        // them) all carry the light block 3080, which varies
        rule.fields = placedBase(true, true, true, true);
        switch (cls) {
        case 0:
            rule.leftOut.push_back("63 (the inner radius of the zone) on 93 of 128, no value on half of them");
            rule.leftOut.push_back("64 (the outer radius of the zone) on 93 of 128, no value on half of them");
            break;
        case 22:
            rule.fields = placedBase(true, false, false, false);
            rule.leftOut.push_back("24 (the cull group) on 62 of 71, no value on half of them");
            break;
        case 4: return refused(entityFlag, "point light", "field 3080, the light block");
        case 27: return tooFew(entityFlag, 1, "field 60");
        case 31: return tooFew(entityFlag, 1, "field 40");
        default:
            rule.scope = "family 33";
            rule.leftOut.push_back("3080 (the light block) on 3 704 of 3 905, which varies");
            break;
        }
        break;
    }
    case 64:
        if (cls == 38) {
            return refused(entityFlag, "spawner of the class", "field 53, a block of its own");
        }
        return refused(entityFlag, "spawner", "field 42, the id of the entity it belongs to");
    case 0:
        if (cls == 31) {
            return refused(entityFlag, "logic entity of the class", "field 62, a number of its own");
        }
        return refused(entityFlag, "logic entity", "field 60, its name (and no template places one)");
    default:
        return Error(str::format("({},{},70,0) is of no family of the game's entities: 0, 32, 33, 48, 64, 70 or 80",
                                 static_cast<int>(cls), static_cast<int>(kind)));
    }
    // the fields in the order the records store them
    const std::span<const u32> sequence = entityFieldSequence(kind);
    std::stable_sort(rule.fields.begin(), rule.fields.end(), [&](const EntityFieldRule& a, const EntityFieldRule& b) {
        return rankOf(sequence, a.id) < rankOf(sequence, b.id);
    });
    return rule;
}

std::optional<size_t> fieldInsertIndex(std::span<const u32> sequence, std::span<const u32> present, u32 field)
{
    const size_t rank = rankOf(sequence, field);
    if (rank == sequence.size()) {
        return std::nullopt;
    }
    for (size_t i = 0; i < present.size(); ++i) {
        const size_t other = rankOf(sequence, present[i]);
        if (other != sequence.size() && other > rank) {
            return i;
        }
    }
    return present.size();
}

std::array<i32, 3> structureCell(const Vec3& position)
{
    return {static_cast<i32>(std::floor(static_cast<double>(position.x) / 4.0)),
            static_cast<i32>(std::floor(static_cast<double>(position.z) / 4.0)),
            static_cast<i32>(std::floor(static_cast<double>(position.y) / 3.0))};
}

u32 quarterTurns(const Quat& rotation)
{
    const double length =
        std::sqrt(static_cast<double>(rotation.x) * rotation.x + static_cast<double>(rotation.y) * rotation.y +
                  static_cast<double>(rotation.z) * rotation.z + static_cast<double>(rotation.w) * rotation.w);
    if (!(length > 1e-6)) {
        // no length is no turn; 28 structures of the game store a quaternion
        // of denormal parts with field 61 at 0
        return 0;
    }
    const double x = rotation.x / length;
    const double y = rotation.y / length;
    const double z = rotation.z / length;
    const double w = rotation.w / length;
    // the yaw of the instance matrix: its row 2 holds (2(xz + yw), ., 1 - 2(x^2 + y^2))
    const double yaw = std::atan2(2.0 * (x * z + y * w), 1.0 - 2.0 * (x * x + y * y)) * 180.0 / kPi;
    const long steps = std::lround(yaw / 90.0);
    return static_cast<u32>(((steps % 4) + 4) % 4);
}

bool isQuarterTurn(const Quat& rotation)
{
    const double length =
        std::sqrt(static_cast<double>(rotation.x) * rotation.x + static_cast<double>(rotation.y) * rotation.y +
                  static_cast<double>(rotation.z) * rotation.z + static_cast<double>(rotation.w) * rotation.w);
    if (!(length > 1e-6)) {
        return false;
    }
    const Quat turn = map::quarterTurnRotation(static_cast<i32>(quarterTurns(rotation)));
    const double dot = (rotation.x * turn.x + rotation.y * turn.y + rotation.z * turn.z + rotation.w * turn.w) / length;
    const double sign = dot < 0.0 ? -1.0 : 1.0;
    constexpr double kTolerance = 1e-4;
    return std::abs(rotation.x / length - sign * turn.x) < kTolerance &&
           std::abs(rotation.y / length - sign * turn.y) < kTolerance &&
           std::abs(rotation.z / length - sign * turn.z) < kTolerance &&
           std::abs(rotation.w / length - sign * turn.w) < kTolerance;
}

Quat rotationFromAngles(f32 yaw, f32 pitch, f32 roll)
{
    const auto half = [](f32 degrees) { return static_cast<double>(degrees) * kPi / 360.0; };
    // one turn about each world axis as a unit quaternion, x, y, z, w
    const double y[4] = {0.0, std::sin(half(yaw)), 0.0, std::cos(half(yaw))};
    const double p[4] = {std::sin(half(pitch)), 0.0, 0.0, std::cos(half(pitch))};
    const double r[4] = {0.0, 0.0, std::sin(half(roll)), std::cos(half(roll))};
    const auto product = [](const double* a, const double* b, double* out) {
        out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
        out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
        out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
        out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    };
    // the roll is applied first, so it stands last in the product
    double yp[4];
    double q[4];
    product(y, p, yp);
    product(yp, r, q);
    const double length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    Quat out;
    out.x = static_cast<f32>(q[0] / length);
    out.y = static_cast<f32>(q[1] / length);
    out.z = static_cast<f32>(q[2] / length);
    out.w = static_cast<f32>(q[3] / length);
    return out;
}

std::string rotationText(const Quat& rotation)
{
    return floatText(rotation.x) + "," + floatText(rotation.y) + "," + floatText(rotation.z) + "," +
           floatText(rotation.w);
}

Result<Quat> parseRotation(std::string_view text)
{
    Result<std::vector<f32>> numbers = parseNumbers(text, 4, "a rotation x,y,z,w");
    if (!numbers) {
        return numbers.error();
    }
    return Quat{(*numbers)[0], (*numbers)[1], (*numbers)[2], (*numbers)[3]};
}

Result<Vec3> parsePosition(std::string_view text)
{
    Result<std::vector<f32>> numbers = parseNumbers(text, 3, "a position x,y,z");
    if (!numbers) {
        return numbers.error();
    }
    return Vec3{(*numbers)[0], (*numbers)[1], (*numbers)[2]};
}

Result<NewEntityRecord> entityRecordBytes(const NewEntity& entity)
{
    Result<EntityRecordRule> rule = entityRecordRule(entity.flag);
    if (!rule) {
        return rule.error();
    }
    const std::span<const u32> sequence = entityFieldSequence(entity.flag[1]);
    const Quat rotation = entity.rotation.value_or(Quat{});
    NewEntityRecord out;
    out.scope = rule->scope;
    out.leftOut = rule->leftOut;
    struct Field
    {
        u32 id;
        Bytes bytes;
        std::string line;
    };
    std::vector<Field> fields;
    const auto cell = [](f32 coordinate) {
        return static_cast<i32>(std::floor(2.0 * static_cast<double>(coordinate)));
    };
    bool hasRotation = false;
    for (const EntityFieldRule& field : rule->fields) {
        Field made;
        made.id = field.id;
        switch (field.source) {
        case EntityFieldSource::Id:
            made.bytes = bytesOf<u32>(entity.id);
            made.line = str::format("10 id: {} (the next free id of the map, or the one asked for)", entity.id);
            break;
        case EntityFieldSource::Template:
            made.bytes = bytesOf<u32>(entity.templateId);
            made.line = str::format("11 template: {} (the request)", entity.templateId);
            break;
        case EntityFieldSource::Position: {
            Bytes bytes = bytesOf<f32>(entity.position.x);
            const Bytes y = bytesOf<f32>(entity.position.y);
            const Bytes z = bytesOf<f32>(entity.position.z);
            bytes.insert(bytes.end(), y.begin(), y.end());
            bytes.insert(bytes.end(), z.begin(), z.end());
            made.bytes = std::move(bytes);
            made.line = str::format("20 position: {},{},{} (the request)", floatText(entity.position.x),
                                    floatText(entity.position.y), floatText(entity.position.z));
            break;
        }
        case EntityFieldSource::Rotation: {
            hasRotation = true;
            Bytes bytes = bytesOf<f32>(rotation.x);
            for (const f32 part : {rotation.y, rotation.z, rotation.w}) {
                const Bytes more = bytesOf<f32>(part);
                bytes.insert(bytes.end(), more.begin(), more.end());
            }
            made.bytes = std::move(bytes);
            made.line = str::format("21 rotation: {} ({})", rotationText(rotation),
                                    entity.rotation ? "the request" : "the identity, no turn");
            break;
        }
        case EntityFieldSource::NavCellX:
            made.bytes = bytesOf<i32>(cell(entity.position.x));
            made.line = str::format("22 navigation cell: {} (twice x, rounded down)", cell(entity.position.x));
            break;
        case EntityFieldSource::NavCellZ:
            made.bytes = bytesOf<i32>(cell(entity.position.z));
            made.line = str::format("23 navigation cell: {} (twice z, rounded down)", cell(entity.position.z));
            break;
        case EntityFieldSource::StructureCell: {
            const std::array<i32, 3> c = structureCell(entity.position);
            Bytes bytes = bytesOf<i32>(c[0]);
            for (const i32 part : {c[1], c[2]}) {
                const Bytes more = bytesOf<i32>(part);
                bytes.insert(bytes.end(), more.begin(), more.end());
            }
            made.bytes = std::move(bytes);
            made.line =
                str::format("60 structure cell: {},{},{} (x / 4, z / 4, y / 3, rounded down)", c[0], c[1], c[2]);
            break;
        }
        case EntityFieldSource::QuarterTurns:
            made.bytes = bytesOf<u32>(quarterTurns(rotation));
            made.line = str::format("61 quarter turns: {} (the turns of 90 degrees about y of the rotation)",
                                    quarterTurns(rotation));
            break;
        case EntityFieldSource::Default: {
            made.bytes = field.value;
            std::string hex;
            static constexpr char kDigits[] = "0123456789abcdef";
            for (const u8 byte : field.value) {
                hex.push_back(kDigits[byte >> 4]);
                hex.push_back(kDigits[byte & 15]);
            }
            made.line = str::format("{} {}: {} (the value most entities of the {} hold)", field.id,
                                    field.value.size() == 1   ? "byte"
                                    : field.value.size() == 4 ? "number"
                                                              : "block",
                                    hex, rule->scope);
            break;
        }
        }
        fields.push_back(std::move(made));
    }
    // a rotation or a seed the rule has no field for goes where the sequence
    // of the family puts it
    const auto insertAt = [&](u32 id, Bytes bytes, std::string line) -> Status {
        std::vector<u32> present;
        for (const Field& f : fields) {
            present.push_back(f.id);
        }
        const std::optional<size_t> index = fieldInsertIndex(sequence, present, id);
        if (!index) {
            return Error(str::format("no entity of the family {} of the 37 maps carries field {}, so nothing says "
                                     "where it goes",
                                     static_cast<int>(entity.flag[1]), id));
        }
        fields.insert(fields.begin() + static_cast<std::ptrdiff_t>(*index),
                      Field{id, std::move(bytes), std::move(line)});
        return Status::success();
    };
    // a structure piece turns by its quarter turns (field 61) alone, so its
    // rotation is one of them and goes into no field 21 the rule leaves out
    const bool structure = entity.flag[1] == 80;
    if (structure && entity.rotation && !isQuarterTurn(rotation)) {
        return Error(str::format("a structure piece turns by whole quarter turns about y alone (field 61); {} is no "
                                 "such turn",
                                 rotationText(rotation)));
    }
    if (entity.rotation && !hasRotation && !structure) {
        Bytes bytes = bytesOf<f32>(rotation.x);
        for (const f32 part : {rotation.y, rotation.z, rotation.w}) {
            const Bytes more = bytesOf<f32>(part);
            bytes.insert(bytes.end(), more.begin(), more.end());
        }
        if (Status status = insertAt(21, std::move(bytes),
                                     str::format("21 rotation: {} (the request; put in where the family stores it)",
                                                 rotationText(rotation)));
            !status) {
            return status.error();
        }
    }
    if (entity.seed) {
        if (Status status =
                insertAt(41, Bytes{*entity.seed},
                         str::format("41 seed: {} (the request; put in where the family stores it)", *entity.seed));
            !status) {
            return status.error();
        }
    }
    std::vector<container::NewListEntry> entries;
    entries.reserve(fields.size());
    for (const Field& f : fields) {
        entries.push_back({f.id, ByteSpan(f.bytes)});
        out.fields.push_back(f.line);
    }
    Result<Bytes> list = container::buildList(entries);
    if (!list) {
        return list.error();
    }
    out.bytes.assign(entity.flag.begin(), entity.flag.end());
    out.bytes.insert(out.bytes.end(), list->begin(), list->end());
    return out;
}

} // namespace th::lab
