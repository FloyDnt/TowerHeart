#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace th::map {

using container::Entry;
using container::List;
using container::Record;

namespace {

f32 readF32At(ByteSpan d, const Entry& e)
{
    return container::readF32(d, e);
}

std::string stringField(ByteSpan d, const List& list, u32 id)
{
    const Entry* e = list.find(id);
    if (!e) {
        return {};
    }
    try {
        return container::readLengthString(d, *e);
    } catch (const ReadError&) {
        return {};
    }
}

/// Field 21 of a script block: `i32 line count`, then that many lines of
/// `i32 length + bytes` without a trailing NUL. Joined back with newlines;
/// each line is a string of its own, Windows-1252 as the editor wrote it.
std::string scriptSource(ByteSpan d, const List& list, u32 id)
{
    const Entry* e = list.find(id);
    if (!e) {
        return {};
    }
    std::string out;
    try {
        ByteReader r = container::readerFor(d, *e);
        const i32 lines = r.i32v();
        if (lines < 0) {
            return {};
        }
        for (i32 i = 0; i < lines; ++i) {
            const i32 length = r.i32v();
            if (length < 0) {
                break;
            }
            const ByteSpan raw = r.bytes(static_cast<u64>(length));
            if (i != 0) {
                out += '\n';
            }
            out += str::utf8FromFileBytes(asText(raw));
        }
    } catch (const ReadError&) {
        return out; // a cut short source is still worth what was read
    }
    return out;
}

bool readVec3(ByteSpan d, const List& list, u32 id, Vec3& out)
{
    const Entry* e = list.find(id);
    if (!e || e->size() < 12) {
        return false;
    }
    ByteReader r = container::readerFor(d, *e);
    out = r.vec3();
    return true;
}

/// The light block of an entity or a template: fields 3020 to 3027 of a
/// nested list. A field that is not there keeps the default of the struct,
/// the way the game treats a property its editor left out.
bool parsePointLight(ByteSpan d, const Entry& entry, PointLight& out)
{
    std::optional<List> list = container::parseList(d, entry);
    if (!list) {
        return false;
    }
    if (const Entry* e = list->find(3020); e && e->size() >= 4) {
        const i32 effect = container::readI32(d, *e);
        out.effect = effect >= 0 && effect <= 2 ? static_cast<LightEffect>(effect) : LightEffect::None;
    }
    if (const Entry* e = list->find(3021); e && e->size() >= 4) {
        out.effectSpeed = readF32At(d, *e);
    }
    if (const Entry* e = list->find(3022); e && e->size() >= 4) {
        out.effectValue = readF32At(d, *e);
    }
    if (const Entry* e = list->find(3023); e && e->size() >= 4) {
        out.quadratic = container::readI32(d, *e) != 0;
    }
    if (const Entry* e = list->find(3024); e && e->size() >= 4) {
        out.color = container::readU32(d, *e) & 0xFFFFFFu;
    }
    readVec3(d, *list, 3025, out.offset);
    if (const Entry* e = list->find(3027); e && e->size() >= 4) {
        out.radius = readF32At(d, *e);
    }
    return true;
}

/// A reference field: `list { 10 -> u32 }`. Zero when the entry is not one.
u32 refField(ByteSpan d, const Entry& entry)
{
    std::optional<List> list = container::parseList(d, entry);
    if (!list) {
        return 0;
    }
    const Entry* id = list->find(10);
    if (!id || id->size() < 4) {
        return 0;
    }
    try {
        return container::readU32(d, *id);
    } catch (const ReadError&) {
        return 0;
    }
}

/// Most blocks of the main list share one shape: list -> [1] -> list of
/// records. Calls `fn` for every record of every wrapper entry.
template <typename Fn>
void forEachWrappedRecord(ByteSpan d, const Entry& entry, Fn&& fn)
{
    std::optional<List> outer = container::parseList(d, entry);
    if (!outer) {
        return;
    }
    for (const Entry& wrapper : outer->entries) {
        std::optional<List> records = container::parseList(d, wrapper);
        if (!records) {
            continue;
        }
        for (const Entry& e : records->entries) {
            std::optional<Record> record = container::parseRecord(d, e);
            if (record) {
                fn(*record, e);
            }
        }
    }
}

void parseTerrain(ByteSpan d, const Entry& entry, Map& map)
{
    std::optional<List> list = container::parseList(d, entry);
    if (!list) {
        map.warnings.push_back("terrain block is not a list");
        return;
    }
    Terrain& t = map.terrain;
    if (const Entry* w = list->find(30)) {
        t.width = container::readU32(d, *w);
    }
    if (const Entry* h = list->find(31)) {
        t.height = container::readU32(d, *h);
    }
    t.indoorSet = stringField(d, *list, 34);
    t.outdoorSet = stringField(d, *list, 35);
    if (const Entry* water = list->find(36); water && water->size() >= 4) {
        t.waterLevel = readF32At(d, *water);
        t.hasWaterLevel = true;
    }
    const u64 cells = static_cast<u64>(t.width) * t.height;
    if (const Entry* grid = list->find(33); grid == nullptr || grid->size() / 4 < cells) {
        // the viewport and the exporters size their pictures by width and
        // height, so a grid that cannot hold the cells takes the size with it
        if (cells != 0) {
            map.warnings.push_back("terrain grid is smaller than width * height * 4");
        }
        t.width = 0;
        t.height = 0;
    } else {
        t.cells.resize(static_cast<size_t>(cells));
        const u8* p = d.data() + grid->offset();
        for (u64 i = 0; i < cells; ++i, p += 4) {
            TerrainCell& c = t.cells[static_cast<size_t>(i)];
            c.rawHeight = static_cast<u16>(p[0] | ((p[1] & 0x0F) << 8));
            c.flags = static_cast<u8>(p[1] >> 4);
            c.paletteIndex = static_cast<u8>(p[2] & 0x0F);
            c.coverVariant = static_cast<u8>(p[2] >> 4);
            c.sideWeights = p[3];
        }
    }
    if (const Entry* second = list->find(37)) {
        t.coverMask.assign(d.begin() + static_cast<std::ptrdiff_t>(second->offset()),
                           d.begin() + static_cast<std::ptrdiff_t>(std::min<u64>(second->data.end, d.size())));
    }
    // item 39 reads as nested lists to a structure walk, because its bytes
    // are mostly 01; it is a raw grid of one byte per 32 x 32 cells
    if (const Entry* grid = list->find(39); grid && grid->size() == 256) {
        t.sectors.assign(d.begin() + static_cast<std::ptrdiff_t>(grid->offset()),
                         d.begin() + static_cast<std::ptrdiff_t>(grid->offset() + 256));
    }
}

/// The record a script hook is: one field, 10, the id of a script of item 25.
constexpr std::array<u8, 4> kScriptHookFlag = {156, 0, 0, 4};

/// A slot list of script hooks: `list { slot -> list { 10 -> list { 1 ->
/// records (156,0,0,4) } } }`. An empty slot is the four bytes of a wrapped
/// empty list and adds nothing.
void parseScriptHooks(ByteSpan d, const Entry& entry, std::vector<ScriptHook>& out)
{
    std::optional<List> slots = container::parseList(d, entry);
    if (!slots) {
        return;
    }
    for (const Entry& slot : slots->entries) {
        std::optional<List> inner = container::parseList(d, slot);
        if (!inner) {
            continue;
        }
        for (const Entry* ten : inner->findAll(10)) {
            forEachWrappedRecord(d, *ten, [&](const Record& record, const Entry&) {
                if (record.flag != kScriptHookFlag) {
                    return;
                }
                if (const Entry* id = record.list.find(10); id && id->size() >= 4) {
                    out.push_back(ScriptHook{slot.id, container::readU32(d, *id)});
                }
            });
        }
    }
}

/// The hooks of an entity record: `entry` read as a slot list, and when it is
/// none, each of its own entries read as one. The hook records carry their
/// class bytes, which is what keeps a vector or a float from passing for a
/// slot list. Two levels down is as deep as any class of the game keeps them.
void collectEntityHooks(ByteSpan d, const Entry& entry, u32 field, std::vector<ScriptHook>& out, int depth)
{
    if (depth > 2 || entry.size() < 8) {
        return;
    }
    const size_t before = out.size();
    parseScriptHooks(d, entry, out);
    if (out.size() > before) {
        for (size_t i = before; i < out.size(); ++i) {
            out[i].field = field;
        }
        return;
    }
    std::optional<List> list = container::parseList(d, entry);
    if (!list) {
        return;
    }
    for (const Entry& inner : list->entries) {
        collectEntityHooks(d, inner, field, out, depth + 1);
    }
}

/// Field 61 of a logic entity: {1 -> [n] -> records (119,0,70,0) {10 id}},
/// the entities it gathers; the class bytes keep a hook slot list or a number
/// stored in 61 by other classes from passing for members.
std::vector<u32> parseMembers(ByteSpan d, const List& fields)
{
    std::vector<u32> out;
    const Entry* e = fields.find(61);
    const std::optional<List> block = e && e->size() > 4 ? container::parseList(d, *e) : std::nullopt;
    if (!block) {
        return out;
    }
    for (const Entry* members : block->findAll(1)) {
        const std::optional<List> records = container::parseList(d, *members);
        if (!records) {
            continue;
        }
        for (const Entry& m : records->entries) {
            constexpr std::array<u8, 4> kMemberFlag = {119, 0, 70, 0};
            const std::optional<Record> member = container::parseRecord(d, m);
            if (!member || member->flag != kMemberFlag) {
                continue;
            }
            if (const Entry* id = member->list.find(10); id != nullptr && id->size() >= 4) {
                out.push_back(container::readU32(d, *id));
            }
        }
    }
    return out;
}

/// One line of field 49: {20 -> {33 -> {20 key}, 25 -> {21 source lines}},
/// 21 -> i32}. A field 25 left at a zero byte is a line with no condition.
EntityLine parseEntityLine(ByteSpan d, const Record& record)
{
    EntityLine line;
    if (const Entry* number = record.list.find(21); number != nullptr && number->size() == 4) {
        line.number = container::readI32(d, *number);
    }
    const Entry* held = record.list.find(20);
    const std::optional<List> block = held ? container::parseList(d, *held) : std::nullopt;
    if (!block) {
        return line;
    }
    if (const Entry* key = block->find(33); key != nullptr && key->size() > 1) {
        if (const std::optional<List> ref = container::parseList(d, *key)) {
            line.key = stringField(d, *ref, 20);
        }
    }
    if (const Entry* condition = block->find(25); condition != nullptr && condition->size() > 1) {
        if (const std::optional<List> script = container::parseList(d, *condition)) {
            line.condition = scriptSource(d, *script, 21);
        }
    }
    return line;
}

/// Field 49 of a spawner: {1 -> records (8,17,70,0)}, the lines it can say.
/// The class bytes keep whatever another class stores in 49 from passing for
/// lines.
std::vector<EntityLine> parseEntityLines(ByteSpan d, const List& fields)
{
    constexpr std::array<u8, 4> kLineFlag = {8, 17, 70, 0};
    std::vector<EntityLine> out;
    const Entry* e = fields.find(49);
    const std::optional<List> block = e && e->size() > 4 ? container::parseList(d, *e) : std::nullopt;
    const Entry* records = block ? block->find(1) : nullptr;
    const std::optional<List> lines = records ? container::parseList(d, *records) : std::nullopt;
    for (size_t i = 0; lines && i < lines->entries.size(); ++i) {
        const std::optional<Record> record = container::parseRecord(d, lines->entries[i]);
        if (record && record->flag == kLineFlag) {
            out.push_back(parseEntityLine(d, *record));
        }
    }
    return out;
}

Entity parseEntity(ByteSpan d, const Record& record, Span span)
{
    Entity en;
    en.flag = record.flag;
    en.span = span;
    const List& f = record.list;
    try {
        if (const Entry* e = f.find(10)) {
            en.id = container::readU32(d, *e);
        }
        if (const Entry* e = f.find(11)) {
            en.templateId = container::readU32(d, *e);
        }
        en.scriptName = stringField(d, f, 12);
        if (readVec3(d, f, 20, en.position)) {
            en.hasTransform = true;
        }
        if (const Entry* e = f.find(21); e && e->size() >= 16) {
            ByteReader r = container::readerFor(d, *e);
            en.rotation = r.quat();
            en.rotationPresent = true;
        }
        // a structure piece turns in the game by its quarter turns about y;
        // one without field 21 stands as field 61 turns it
        if (const Entry* e = f.find(61); e && e->size() == 4 && en.family() == EntityFamily::Structure) {
            en.quarterTurns = container::readI32(d, *e);
            if (!en.rotationPresent) {
                en.rotation = quarterTurnRotation(en.quarterTurns);
                en.rotationFromTurns = true;
            }
        }
        if (const Entry* e = f.find(22); e && e->size() >= 4) {
            en.navX = container::readI32(d, *e);
        }
        if (const Entry* e = f.find(23); e && e->size() >= 4) {
            en.navZ = container::readI32(d, *e);
        }
        if (const Entry* e = f.find(24); e && e->size() >= 1) {
            en.priority = d[static_cast<size_t>(e->offset())];
        }
        if (const Entry* e = f.find(41); e && e->size() >= 1) {
            en.seed = d[static_cast<size_t>(e->offset())];
            en.seedPresent = true;
        }
        // field 42 is one byte (always 1, so it carries nothing) except on
        // spawners, where it is the id of the entity they belong to
        if (const Entry* e = f.find(42); e && e->size() >= 4) {
            en.targetId = container::readU32(d, *e);
        }
        if (const Entry* e = f.find(70)) {
            en.linkId = refField(d, *e);
        }
        if (const Entry* e = f.find(3080)) {
            en.hasLight = parsePointLight(d, *e, en.light);
        }
        // the radii of an environment zone; other classes keep other numbers
        // in 63 and 64 (the fade distances of the objects), so the class picks
        if (en.flag == kEnvironmentZoneClass) {
            const Entry* start = f.find(63);
            const Entry* end = f.find(64);
            if (start && end && start->size() >= 4 && end->size() >= 4) {
                en.zoneStart = container::readF32(d, *start);
                en.zoneEnd = container::readF32(d, *end);
                en.hasZoneRange = true;
            }
        }
        if (const Entry* e = f.find(60); e && e->size() >= 5) {
            // a string for logic entities, a vector for others
            const i32 len = container::readI32(d, *e);
            if (len > 0 && static_cast<u64>(len) + 4 == e->size()) {
                en.displayName = container::readLengthString(d, *e);
            }
        }
        // the hooks sit in a field the class picks, so every list valued
        // field is tried; the scalar ones above cannot hold a slot list
        for (const Entry& e : f.entries) {
            if (e.id != 12 && e.id != 20 && e.id != 21 && e.id != 3080) {
                collectEntityHooks(d, e, e.id, en.hooks, 0);
            }
        }
        en.members = parseMembers(d, f);
        en.lines = parseEntityLines(d, f);
    } catch (const ReadError&) {
        // keep the partially read entity
    }
    return en;
}

void parseGroups(ByteSpan d, const Entry& entry, Map& map)
{
    const bool listed = visitObjectGroups(
        d, entry,
        [&](const Record& record) {
            EntityGroup group;
            group.name = stringField(d, record.list, 31);
            map.groups.push_back(std::move(group));
        },
        [&](const Record& record, const Entry& e) {
            map.groups.back().entities.push_back(parseEntity(d, record, e.data));
        });
    if (!listed) {
        map.warnings.push_back("object groups block is not a list");
    }
}

void parseSpawnGroups(ByteSpan d, const Entry& entry, Map& map)
{
    forEachWrappedRecord(d, entry, [&](const Record& record, const Entry&) {
        SpawnGroup group;
        if (const Entry* e = record.list.find(10); e && e->size() >= 4) {
            group.id = container::readU32(d, *e);
        }
        group.name = stringField(d, record.list, 12);
        if (const Entry* units = record.list.find(21)) {
            forEachWrappedRecord(d, *units, [&](const Record& unit, const Entry&) {
                SpawnUnit out;
                out.name = stringField(d, unit.list, 20);
                if (const Entry* e = unit.list.find(22); e && e->size() >= 4) {
                    out.templateId = container::readU32(d, *e);
                }
                for (const u32 id : {26u, 27u}) {
                    if (const Entry* e = unit.list.find(id)) {
                        const size_t before = out.hooks.size();
                        parseScriptHooks(d, *e, out.hooks);
                        for (size_t i = before; i < out.hooks.size(); ++i) {
                            out.hooks[i].field = id;
                        }
                    }
                }
                group.units.push_back(std::move(out));
            });
        }
        map.spawnGroups.push_back(std::move(group));
    });
}

void parseCameras(ByteSpan d, const Entry& entry, Map& map)
{
    forEachWrappedRecord(d, entry, [&](const Record& record, const Entry&) {
        MapCamera camera;
        if (const Entry* e = record.list.find(10); e && e->size() >= 4) {
            camera.id = container::readU32(d, *e);
        }
        camera.name = stringField(d, record.list, 12);
        // the same triple as main list items 22 to 24: position, forward, up
        if (readVec3(d, record.list, 20, camera.position) && readVec3(d, record.list, 21, camera.forward)) {
            camera.hasTransform = true;
            readVec3(d, record.list, 22, camera.up);
        }
        map.cameras.push_back(std::move(camera));
    });
}

void parseCutscenes(ByteSpan d, const Entry& entry, Map& map)
{
    // record class 49 is a cut list, 59 a camera rail; both hold their steps
    // in field 20 and reference the cameras of item 102
    constexpr u8 kRailClass = 59;
    forEachWrappedRecord(d, entry, [&](const Record& record, const Entry&) {
        Cutscene scene;
        scene.rail = record.flag[0] == kRailClass;
        if (const Entry* e = record.list.find(10); e && e->size() >= 4) {
            scene.id = container::readU32(d, *e);
        }
        scene.name = stringField(d, record.list, 12);
        if (const Entry* e = record.list.find(50); scene.rail && e && e->size() >= 4) {
            scene.duration = readF32At(d, *e);
        }
        // field 21 is a byte on most cutscenes and a camera reference on a few
        if (const Entry* e = record.list.find(21); e && e->size() > 1) {
            scene.cameraId = refField(d, *e);
        }
        if (const Entry* e = record.list.find(31)) {
            parseScriptHooks(d, *e, scene.hooks);
        }
        if (const Entry* steps = record.list.find(20)) {
            forEachWrappedRecord(d, *steps, [&](const Record& step, const Entry&) {
                CutsceneShot shot;
                if (const Entry* e = step.list.find(50)) {
                    shot.fromCamera = refField(d, *e);
                }
                if (const Entry* e = step.list.find(51)) {
                    shot.toCamera = refField(d, *e);
                }
                if (const Entry* e = step.list.find(52); e && e->size() >= 4) {
                    shot.duration = readF32At(d, *e);
                }
                scene.shots.push_back(shot);
            });
        }
        map.cutscenes.push_back(std::move(scene));
    });
}

/// A {21 source, 22 size, 23 byte code} chunk block, the shape of field 30 of
/// a script record of item 25 and of a script event of a cutscene body.
void readChunkBlock(ByteSpan d, const List& fields, ScriptEntry& script)
{
    script.source = scriptSource(d, fields, 21);
    if (const Entry* code = fields.find(23)) {
        script.bytecode.assign(d.begin() + static_cast<std::ptrdiff_t>(code->offset()),
                               d.begin() + static_cast<std::ptrdiff_t>(std::min<u64>(code->data.end, d.size())));
    }
}

/// The {20 chunk, 21 name} pair a record reference is stored as.
void readRecordPair(ByteSpan d, const Entry& entry, std::string& chunk, std::string& name)
{
    if (std::optional<List> pair = container::parseList(d, entry)) {
        chunk = stringField(d, *pair, 20);
        name = stringField(d, *pair, 21);
    }
}

CutsceneEvent parseCutsceneEvent(ByteSpan d, const Record& record)
{
    CutsceneEvent ev;
    ev.recordClass = record.flag[0];
    const List& f = record.list;
    if (const Entry* e = f.find(20); e && e->size() >= 4) {
        ev.time = readF32At(d, *e);
        ev.hasTime = true;
    }
    ev.name = stringField(d, f, 21);
    if (const Entry* e = f.find(22); e && e->size() >= 4) {
        ev.order = container::readI32(d, *e);
    }
    const Entry* payload = f.find(30);
    switch (ev.recordClass) {
    case cutsceneEvent::kAnimation:
        // 30 -> {20 -> {20 chunk, 21 name} of the animation record, ...}
        if (payload) {
            if (std::optional<List> list = container::parseList(d, *payload)) {
                if (const Entry* ref = list->find(20)) {
                    readRecordPair(d, *ref, ev.chunk, ev.subject);
                }
            }
        }
        ev.actor = stringField(d, f, 33);
        break;
    case cutsceneEvent::kFace:
        // 30 -> {30 -> {19 global id, 20 name} of the face, 31 text key}
        if (payload) {
            if (std::optional<List> list = container::parseList(d, *payload)) {
                ev.subject = stringField(d, *list, 31);
            }
        }
        ev.actor = stringField(d, f, 32);
        break;
    case cutsceneEvent::kShake:
        if (const Entry* e = f.find(50)) {
            if (std::optional<List> list = container::parseList(d, *e)) {
                if (const Entry* seconds = list->find(27); seconds && seconds->size() >= 4) {
                    ev.duration = readF32At(d, *seconds);
                }
            }
        }
        break;
    case cutsceneEvent::kFadeIn:
    case cutsceneEvent::kFadeOut:
        if (payload && payload->size() >= 4) {
            ev.color = container::readU32(d, *payload);
        }
        if (const Entry* e = f.find(31); e && e->size() >= 4) {
            ev.duration = readF32At(d, *e);
        }
        break;
    case cutsceneEvent::kCamera:
        if (payload && payload->size() > 1) {
            ev.cameraId = refField(d, *payload);
        }
        break;
    case cutsceneEvent::kScript:
        ev.script.name = ev.name;
        if (payload && payload->size() > 1) {
            if (std::optional<List> fields = container::parseList(d, *payload)) {
                readChunkBlock(d, *fields, ev.script);
            }
        }
        break;
    case cutsceneEvent::kDialogue:
        if (const Entry* e = f.find(40)) {
            if (std::optional<List> list = container::parseList(d, *e)) {
                ev.subject = stringField(d, *list, 20);
            }
        }
        ev.actor = stringField(d, f, 43);
        break;
    case cutsceneEvent::kSound:
        if (payload && payload->size() > 1) {
            readRecordPair(d, *payload, ev.chunk, ev.subject);
        }
        ev.actor = stringField(d, f, 32);
        break;
    case cutsceneEvent::kSpawnMinion:
        ev.subject = stringField(d, f, 30);
        ev.actor = stringField(d, f, 36);
        if (const Entry* e = f.find(33); e && e->size() >= 1) {
            ev.count = d[static_cast<size_t>(e->offset())];
        }
        break;
    case cutsceneEvent::kCenter: ev.subject = stringField(d, f, 50); break;
    case cutsceneEvent::kVideo: ev.subject = stringField(d, f, 31); break;
    default: break;
    }
    return ev;
}

void parseCutsceneBodies(ByteSpan d, const Entry& entry, Map& map)
{
    constexpr std::array<u8, 4> kBodyFlag = {83, 6, 70, 0};
    constexpr std::array<u8, 4> kTimelineFlag = {84, 6, 70, 0};
    forEachWrappedRecord(d, entry, [&](const Record& record, const Entry&) {
        if (record.flag != kBodyFlag) {
            return;
        }
        CutsceneBody body;
        if (const Entry* e = record.list.find(10); e && e->size() >= 4) {
            body.id = container::readU32(d, *e);
        }
        body.name = stringField(d, record.list, 12);
        if (const Entry* e = record.list.find(40)) {
            parseScriptHooks(d, *e, body.hooks);
        }
        // field 47 is a byte on most bodies and a camera reference on a few
        if (const Entry* e = record.list.find(47); e && e->size() > 1) {
            body.cameraId = refField(d, *e);
        }
        body.centerEntity = stringField(d, record.list, 48);
        if (const Entry* inner = record.list.find(20)) {
            forEachWrappedRecord(d, *inner, [&](const Record& record84, const Entry&) {
                if (record84.flag != kTimelineFlag) {
                    return;
                }
                CutsceneTrack track;
                track.title = stringField(d, record84.list, 20);
                track.description = stringField(d, record84.list, 21);
                if (const Entry* e = record84.list.find(31)) {
                    parseScriptHooks(d, *e, track.hooks);
                }
                // 34 -> {30 -> {1 -> event records}}
                if (const Entry* events = record84.list.find(34)) {
                    if (std::optional<List> thirty = container::parseList(d, *events)) {
                        for (const Entry& e : thirty->entries) {
                            forEachWrappedRecord(d, e, [&](const Record& event, const Entry&) {
                                track.events.push_back(parseCutsceneEvent(d, event));
                            });
                        }
                    }
                }
                body.tracks.push_back(std::move(track));
            });
        }
        map.cutsceneBodies.push_back(std::move(body));
    });
}

/// Fills the points of every spawn group: a spawn point is an entity whose
/// field 70 names the group. The group records carry no position of their own.
void resolveSpawnPoints(Map& map)
{
    if (map.spawnGroups.empty()) {
        return;
    }
    std::unordered_map<u32, size_t> byId;
    byId.reserve(map.spawnGroups.size());
    for (size_t i = 0; i < map.spawnGroups.size(); ++i) {
        byId.emplace(map.spawnGroups[i].id, i);
    }
    for (size_t g = 0; g < map.groups.size(); ++g) {
        const EntityGroup& group = map.groups[g];
        for (size_t e = 0; e < group.entities.size(); ++e) {
            const Entity& entity = group.entities[e];
            if (entity.linkId == 0 || !entity.hasTransform) {
                continue;
            }
            const auto found = byId.find(entity.linkId);
            if (found == byId.end()) {
                continue;
            }
            SpawnPoint point;
            point.entityId = entity.id;
            point.group = static_cast<u32>(g);
            point.entity = static_cast<u32>(e);
            point.position = entity.position;
            map.spawnGroups[found->second].points.push_back(point);
        }
    }
}

void parseReference(ByteSpan d, const Entry& entry, u32& id, std::string& name)
{
    std::optional<List> list = container::parseList(d, entry);
    if (!list) {
        return;
    }
    if (const Entry* e = list->find(19); e && e->size() >= 4) {
        id = container::readU32(d, *e);
    }
    name = stringField(d, *list, 20);
}

void parseResources(ByteSpan d, const Entry& entry, Map& map)
{
    forEachWrappedRecord(d, entry, [&](const Record& record, const Entry&) {
        ResourceRef ref;
        if (const Entry* id = record.list.find(30); id && id->size() >= 4) {
            ref.packId = container::readU32(d, *id);
        }
        ref.name = stringField(d, record.list, 31);
        ref.file = stringField(d, record.list, 32);
        map.resources.push_back(std::move(ref));
    });
}

void parseScripts(ByteSpan d, const Entry& entry, Map& map)
{
    forEachWrappedRecord(d, entry, [&](const Record& record, const Entry&) {
        const Entry* body = record.list.find(30);
        if (!body) {
            return;
        }
        std::optional<List> fields = container::parseList(d, *body);
        if (!fields) {
            return;
        }
        ScriptEntry script;
        if (const Entry* id = record.list.find(10); id && id->size() >= 4) {
            script.id = container::readU32(d, *id);
        }
        script.name = stringField(d, *fields, 20);
        readChunkBlock(d, *fields, script);
        map.scripts.push_back(std::move(script));
    });
}

/// Items 33, 36 and 127: one chunk block {21 source, 22 size, 23 byte code}
/// each, the script of the map itself; an item without byte code (an empty
/// list on some maps) is passed over.
void parseMapChunk(ByteSpan d, const Entry& entry, Map& map)
{
    std::optional<List> fields = container::parseList(d, entry);
    if (!fields || !fields->has(23)) {
        return;
    }
    ScriptEntry script;
    script.name = str::format("item {}", entry.id);
    readChunkBlock(d, *fields, script);
    if (!script.bytecode.empty()) {
        map.mapChunks.push_back(std::move(script));
    }
}

/// An int32 array of a map state: `list { 22 -> int32 count, 23 -> count x int32 }`.
std::vector<i32> stateNumbers(ByteSpan d, const Entry& entry)
{
    std::vector<i32> out;
    std::optional<List> list = container::parseList(d, entry);
    if (!list) {
        return out;
    }
    const Entry* count = list->find(22);
    const Entry* values = list->find(23);
    if (!count || !values || count->size() < 4) {
        return out;
    }
    const i32 n = container::readI32(d, *count);
    if (n < 0 || static_cast<u64>(n) * 4 > values->size()) {
        return out;
    }
    ByteReader r = container::readerFor(d, *values);
    out.reserve(static_cast<size_t>(n));
    for (i32 i = 0; i < n; ++i) {
        out.push_back(r.i32v());
    }
    return out;
}

/// Item 35: records (186,0,0,4) { 20 name, 21 -> { 20 int32 count and that
/// many length strings, 22 and 23 int32 arrays of the same count (the state
/// numbers and the order), 24 one byte } }.
void parseStates(ByteSpan d, const Entry& entry, Map& map)
{
    forEachWrappedRecord(d, entry, [&](const Record& record, const Entry&) {
        MapState state;
        state.name = stringField(d, record.list, 20);
        if (const Entry* body = record.list.find(21)) {
            if (std::optional<List> fields = container::parseList(d, *body)) {
                std::vector<std::string> names;
                if (const Entry* list = fields->find(20); list && list->size() >= 4) {
                    ByteReader r = container::readerFor(d, *list);
                    const i32 n = r.i32v();
                    for (i32 i = 0; i < n && r.remaining() >= 4; ++i) {
                        const i32 length = r.i32v();
                        if (length < 0 || static_cast<u64>(length) > r.remaining()) {
                            break;
                        }
                        std::string text(static_cast<size_t>(length), '\0');
                        for (i32 c = 0; c < length; ++c) {
                            text[static_cast<size_t>(c)] = static_cast<char>(r.u8v());
                        }
                        while (!text.empty() && text.back() == '\0') {
                            text.pop_back();
                        }
                        names.push_back(std::move(text));
                    }
                }
                std::vector<i32> values;
                std::vector<i32> order;
                if (const Entry* e = fields->find(22)) {
                    values = stateNumbers(d, *e);
                }
                if (const Entry* e = fields->find(23)) {
                    order = stateNumbers(d, *e);
                }
                if (const Entry* e = fields->find(24); e && e->size() >= 1) {
                    state.flag = d[static_cast<size_t>(e->offset())];
                }
                for (size_t i = 0; i < names.size(); ++i) {
                    MapStateLayer layer;
                    layer.group = std::move(names[i]);
                    layer.value = i < values.size() ? values[i] : -1;
                    layer.order = i < order.size() ? order[i] : static_cast<i32>(i);
                    state.layers.push_back(std::move(layer));
                }
            }
        }
        map.states.push_back(std::move(state));
    });
}

/// Item 31: `list { 32 -> list { 1 -> records (84,0,70,0) } }`, one record
/// on every map of the game: 31 name, 32..34 bytes, 35 slot list, 50 music.
void parseStartState(ByteSpan d, const Entry& entry, Map& map)
{
    std::optional<List> outer = container::parseList(d, entry);
    if (!outer) {
        return;
    }
    const Entry* wrapped = outer->find(32);
    if (!wrapped) {
        return;
    }
    // one record on every map of the game but one, which keeps an editor
    // leftover named "gfg" in front of its DEFAULT: the DEFAULT record wins,
    // the first one stands in where none is named so
    forEachWrappedRecord(d, *wrapped, [&](const Record& record, const Entry&) {
        const std::string name = stringField(d, record.list, 31);
        if (map.startState.present && map.startState.name == "DEFAULT") {
            return;
        }
        if (map.startState.present && name != "DEFAULT") {
            return;
        }
        map.startState = MapStartState{};
        map.startState.present = true;
        map.startState.name = name;
        map.startState.music = stringField(d, record.list, 50);
        if (const Entry* slots = record.list.find(35)) {
            collectEntityHooks(d, *slots, 35, map.startState.hooks, 0);
        }
    });
}

} // namespace

f32 TerrainCell::height() const
{
    return static_cast<f32>(rawHeight) / 32.0f;
}

u8 TerrainCell::sideIndex() const
{
    u8 best = 0;
    u8 bestWeight = static_cast<u8>(sideWeights & 3);
    for (u8 slot = 1; slot < 4; ++slot) {
        const u8 weight = static_cast<u8>((sideWeights >> (slot * 2)) & 3);
        if (weight > bestWeight) {
            best = slot;
            bestWeight = weight;
        }
    }
    return best;
}

bool Terrain::coverBit(u32 sx, u32 sz) const
{
    const u32 sw = width * 2;
    if (sx >= sw || sz >= height * 2) {
        return false;
    }
    // eight samples per byte, low bit first, 2*width samples per row
    const u64 bit = static_cast<u64>(sz) * sw + sx;
    const u64 byte = bit / 8;
    if (byte >= coverMask.size()) {
        return false;
    }
    return (coverMask[static_cast<size_t>(byte)] >> (bit % 8)) & 1;
}

std::vector<WaterBasin> waterBasins(const Terrain& terrain)
{
    std::vector<WaterBasin> found;
    const u64 total = static_cast<u64>(terrain.width) * terrain.height;
    if (terrain.width < 3 || terrain.height < 3 || terrain.cells.size() < total) {
        return found;
    }
    const u32 w = terrain.width;
    const u32 h = terrain.height;
    const auto count = static_cast<u32>(total);

    const auto bankTile = [](u8 palette) {
        for (const u8 tile : kBankTiles) {
            if (palette == tile) {
                return true;
            }
        }
        return false;
    };

    std::vector<u8> seen(count, 0);
    std::vector<u8> flooded;
    std::vector<u32> bed;
    std::vector<u32> stack;
    for (u32 first = 0; first < count; ++first) {
        if (seen[first]) {
            continue;
        }
        const u16 level = terrain.cells[first].rawHeight;
        bed.clear();
        stack.assign(1, first);
        seen[first] = 1;
        while (!stack.empty()) {
            const u32 index = stack.back();
            stack.pop_back();
            bed.push_back(index);
            const u32 x = index % w;
            const u32 z = index / w;
            const auto visit = [&](u32 neighbour) {
                if (!seen[neighbour] && terrain.cells[neighbour].rawHeight == level) {
                    seen[neighbour] = 1;
                    stack.push_back(neighbour);
                }
            };
            if (x + 1 < w) {
                visit(index + 1);
            }
            if (x > 0) {
                visit(index - 1);
            }
            if (z + 1 < h) {
                visit(index + w);
            }
            if (z > 0) {
                visit(index - w);
            }
        }
        if (bed.size() < kWaterBasinMinCells) {
            continue;
        }
        u32 bank = 0;
        for (const u32 index : bed) {
            if (bankTile(terrain.cells[index].paletteIndex)) {
                ++bank;
            }
        }
        const f32 share = static_cast<f32>(bank) / static_cast<f32>(bed.size());
        if (share < kWaterBasinBankShare) {
            continue;
        }

        // water poured on the bed spreads over every cell at or below it; a
        // spread that reaches the border of the grid runs off the map, which
        // is the floor of a cave or a quarry rather than a pond
        flooded.assign(count, 0);
        for (const u32 index : bed) {
            flooded[index] = 1;
        }
        stack = bed;
        u32 drained = 0;
        bool leaks = false;
        while (!stack.empty()) {
            const u32 index = stack.back();
            stack.pop_back();
            ++drained;
            const u32 x = index % w;
            const u32 z = index / w;
            if (x == 0 || z == 0 || x + 1 == w || z + 1 == h) {
                leaks = true;
                break;
            }
            const u32 neighbours[4] = {index + 1, index - 1, index + w, index - w};
            for (const u32 neighbour : neighbours) {
                if (!flooded[neighbour] && terrain.cells[neighbour].rawHeight <= level) {
                    flooded[neighbour] = 1;
                    stack.push_back(neighbour);
                }
            }
        }
        if (leaks) {
            continue;
        }

        WaterBasin basin;
        basin.level = terrain.cells[first].height();
        basin.cells = static_cast<u32>(bed.size());
        basin.bankShare = share;
        basin.drainedCells = drained;
        basin.minX = basin.maxX = bed.front() % w;
        basin.minZ = basin.maxZ = bed.front() / w;
        for (const u32 index : bed) {
            basin.minX = std::min(basin.minX, index % w);
            basin.maxX = std::max(basin.maxX, index % w);
            basin.minZ = std::min(basin.minZ, index / w);
            basin.maxZ = std::max(basin.maxZ, index / w);
        }
        found.push_back(basin);
    }
    std::sort(found.begin(), found.end(), [](const WaterBasin& a, const WaterBasin& b) {
        if (a.cells != b.cells) {
            return a.cells > b.cells;
        }
        return a.minZ != b.minZ ? a.minZ < b.minZ : a.minX < b.minX;
    });
    return found;
}

size_t Map::entityCount() const
{
    size_t n = 0;
    for (const EntityGroup& g : groups) {
        n += g.entities.size();
    }
    return n;
}

size_t Map::lightCount() const
{
    size_t n = 0;
    for (const EntityGroup& g : groups) {
        for (const Entity& e : g.entities) {
            n += e.hasLight ? 1 : 0;
        }
    }
    return n;
}

size_t Map::zoneEntityCount() const
{
    size_t n = 0;
    for (const EntityGroup& g : groups) {
        for (const Entity& e : g.entities) {
            n += e.flag == kEnvironmentZoneClass ? 1 : 0;
        }
    }
    return n;
}

std::string MapStateLayer::groupName() const
{
    const size_t at = group.find('@');
    return at == std::string::npos ? group : group.substr(at + 1);
}

size_t CutsceneBody::eventCount() const
{
    size_t n = 0;
    for (const CutsceneTrack& track : tracks) {
        n += track.events.size();
    }
    return n;
}

const ScriptEntry* Map::scriptById(u32 id) const
{
    if (id == 0) {
        return nullptr;
    }
    for (const ScriptEntry& script : scripts) {
        if (script.id == id) {
            return &script;
        }
    }
    return nullptr;
}

Result<u64> mainListOffset(ByteSpan d)
{
    Result<MapFileLayout> layout = readMapFileLayout(d);
    if (!layout) {
        return layout.error();
    }
    return layout->main.headerOffset;
}

Result<Map> loadMap(const std::filesystem::path& path)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    return parseMap(*data, path);
}

Quat quarterTurnRotation(i32 turns)
{
    // half the angle of each turn about y: 0, 45, 90 and 135 degrees
    static constexpr f32 kHalfSine[4] = {0.0f, 0.707106769f, 1.0f, 0.707106769f};
    static constexpr f32 kHalfCosine[4] = {1.0f, 0.707106769f, 0.0f, -0.707106769f};
    const size_t quarter = static_cast<size_t>(((turns % 4) + 4) % 4);
    return Quat{0.0f, kHalfSine[quarter], 0.0f, kHalfCosine[quarter]};
}

Result<Map> parseMap(ByteSpan d, std::filesystem::path path)
{
    if (d.size() < 64 || std::memcmp(d.data(), "OMP\0", 4) != 0) {
        return Error("missing OMP signature");
    }
    Map map;
    map.path = std::move(path);

    Result<MapFileLayout> layout = readMapFileLayout(d);
    if (!layout) {
        return layout.error();
    }
    const List& header = layout->header;
    try {
        if (const Entry* w = header.find(20)) {
            map.width = container::readU32(d, *w);
        }
        if (const Entry* h = header.find(21)) {
            map.height = container::readU32(d, *h);
        }
        map.displayName = stringField(d, header, 30);

        for (const Entry& e : layout->main.entries) {
            switch (e.id) {
            case mapItem::kTerrain: parseTerrain(d, e, map); break;
            case mapItem::kObjectGroups: parseGroups(d, e, map); break;
            case mapItem::kCameraPosition:
                if (e.size() >= 12) {
                    map.cameraPosition = container::readerFor(d, e).vec3();
                }
                break;
            case mapItem::kCameraForward:
                if (e.size() >= 12) {
                    map.cameraForward = container::readerFor(d, e).vec3();
                }
                break;
            case mapItem::kCameraUp:
                if (e.size() >= 12) {
                    map.cameraUp = container::readerFor(d, e).vec3();
                }
                break;
            case mapItem::kScripts: parseScripts(d, e, map); break;
            case mapItem::kMapChunk33:
            case mapItem::kMapChunk36:
            case mapItem::kMapChunk127: parseMapChunk(d, e, map); break;
            case mapItem::kTextureSetRef: parseReference(d, e, map.textureSetId, map.textureSetName); break;
            case mapItem::kEnvironmentRef: parseReference(d, e, map.environmentId, map.environmentName); break;
            case mapItem::kActiveEnvironmentRef:
                parseReference(d, e, map.activeEnvironmentId, map.activeEnvironmentName);
                break;
            case mapItem::kResourceTable: parseResources(d, e, map); break;
            case mapItem::kStates: parseStates(d, e, map); break;
            case mapItem::kStartState: parseStartState(d, e, map); break;
            case mapItem::kSpawnGroups: parseSpawnGroups(d, e, map); break;
            case mapItem::kCameras: parseCameras(d, e, map); break;
            case mapItem::kCutscenes: parseCutscenes(d, e, map); break;
            case mapItem::kCutsceneBodies: parseCutsceneBodies(d, e, map); break;
            case mapItem::kMapId:
                if (e.size() >= 5) {
                    map.mapId = container::readLengthString(d, e);
                }
                break;
            default: break;
            }
        }
        // the spawn groups take their places from the entities that name
        // them, so they are filled once both blocks have been read
        resolveSpawnPoints(map);
    } catch (const ReadError& e) {
        return Error(std::string("malformed map: ") + e.what());
    }
    return map;
}

} // namespace th::map
