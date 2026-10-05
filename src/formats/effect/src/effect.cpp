#include <th/core/strings.hpp>
#include <th/effect/effect.hpp>

#include <algorithm>
#include <cstring>

namespace th::effect {

namespace {

using container::Entry;
using container::List;
using container::Record;

constexpr u32 kNamespaceSkip[] = {19, 20, 22, 26, 28};

/// An i32 length followed by that many printable characters, a trailing zero
/// allowed inside the count.
bool readText(ByteSpan file, const Entry& entry, std::string& out)
{
    if (entry.size() < 5 || entry.offset() + entry.size() > file.size()) {
        return false;
    }
    i32 length = 0;
    std::memcpy(&length, file.data() + entry.offset(), 4);
    if (length < 0 || static_cast<u64>(length) + 4 != entry.size()) {
        return false;
    }
    ByteSpan text = file.subspan(static_cast<size_t>(entry.offset()) + 4, static_cast<size_t>(length));
    size_t n = text.size();
    while (n > 0 && text[n - 1] == 0) {
        --n;
    }
    if (n == 0 || !str::isPrintableAscii(text.subspan(0, n))) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(text.data()), n);
    return true;
}

/// The empty wrapped record list: a list of one entry holding an empty list.
bool emptyWrappedList(ByteSpan file, const Entry& entry)
{
    static constexpr u8 kEmpty[4] = {1, 1, 0, 0};
    return entry.size() == 4 && entry.offset() + 4 <= file.size() &&
           std::memcmp(file.data() + entry.offset(), kEmpty, 4) == 0;
}

Field readField(ByteSpan file, const Entry& entry)
{
    Field field;
    field.id = entry.id;
    field.size = entry.size();
    const size_t at = static_cast<size_t>(entry.offset());
    if (field.size == 4 && !emptyWrappedList(file, entry)) {
        field.kind = Field::Kind::Number;
        std::memcpy(&field.asInt, file.data() + at, 4);
        std::memcpy(&field.asFloat, file.data() + at, 4);
        return field;
    }
    if (field.size == 1) {
        field.kind = Field::Kind::Byte;
        field.byte = file[at];
        return field;
    }
    if (readText(file, entry, field.text)) {
        field.kind = Field::Kind::Text;
        return field;
    }
    if (field.size == 12) {
        field.kind = Field::Kind::Vec3;
        std::memcpy(&field.vec3.x, file.data() + at, 4);
        std::memcpy(&field.vec3.y, file.data() + at + 4, 4);
        std::memcpy(&field.vec3.z, file.data() + at + 8, 4);
        return field;
    }
    if (const std::optional<List> list = container::parseList(file, entry); list && !list->empty()) {
        field.kind = Field::Kind::List;
        return field;
    }
    return field;
}

const Field* findField(const std::vector<Field>& fields, u32 id)
{
    for (const Field& field : fields) {
        if (field.id == id) {
            return &field;
        }
    }
    return nullptr;
}

std::optional<i32> numberOf(const std::vector<Field>& fields, u32 id)
{
    const Field* field = findField(fields, id);
    if (field == nullptr || field->kind != Field::Kind::Number) {
        return std::nullopt;
    }
    return field->asInt;
}

/// The records of a wrapped list {10 next id, 1 -> records}: the list of
/// field `id` of `list`, or nothing when the field holds the empty form.
struct WrappedRecords
{
    i32 nextId = 0;
    std::vector<Record> records;
};

Result<WrappedRecords> wrappedRecordsOf(ByteSpan file, const List& list, u32 id, const char* what)
{
    WrappedRecords out;
    const Entry* entry = list.find(id);
    if (entry == nullptr || emptyWrappedList(file, *entry)) {
        return out;
    }
    const std::optional<List> wrapper = container::parseList(file, *entry);
    if (!wrapper) {
        return Error(std::string("the ") + what + " list of field " + std::to_string(id) + " is not a list");
    }
    if (const Entry* next = wrapper->find(effectField::kNextEmitterId); next != nullptr && next->size() == 4) {
        out.nextId = container::readI32(file, *next);
    }
    const Entry* inner = wrapper->find(effectField::kEmitterList);
    if (inner == nullptr) {
        return Error(std::string("the ") + what + " list of field " + std::to_string(id) + " has no entry 1");
    }
    if (inner->size() <= 1) {
        return out; // one zero byte: no records
    }
    const std::optional<List> records = container::parseList(file, *inner);
    if (!records) {
        return Error(std::string("the ") + what + " records of field " + std::to_string(id) + " are not a list");
    }
    out.records.reserve(records->size());
    for (const Entry& e : records->entries) {
        std::optional<Record> record = container::parseRecord(file, e);
        if (!record) {
            return Error(std::string("entry ") + std::to_string(e.id) + " of the " + what + " list is not a record");
        }
        out.records.push_back(std::move(*record));
    }
    return out;
}

Result<Event> parseEvent(ByteSpan file, const Record& record)
{
    if (record.flag != recordClass::kEvent) {
        return Error("an event record has the class " + record.flagText());
    }
    Event event;
    for (const Entry& entry : record.list.entries) {
        event.fields.push_back(readField(file, entry));
    }
    event.id = numberOf(event.fields, eventField::kId).value_or(-1);
    if (const Field* name = findField(event.fields, eventField::kName); name && name->kind == Field::Kind::Text) {
        event.name = name->text;
    }
    if (const std::optional<i32> target = numberOf(event.fields, eventField::kTargetEmitter); target && *target >= 0) {
        event.targetEmitter = *target;
    }
    if (const Entry* link = record.list.find(eventField::kSoundLink); link != nullptr && link->size() > 1) {
        if (const std::optional<List> list = container::parseList(file, *link)) {
            if (const Entry* chunk = list->find(eventField::kSoundLinkChunk)) {
                readText(file, *chunk, event.soundChunk);
            }
            if (const Entry* name = list->find(eventField::kSoundLinkName)) {
                readText(file, *name, event.soundName);
            }
        }
    }
    return event;
}

/// A four byte float field of a list, when it is there and four bytes long.
std::optional<f32> floatOf(ByteSpan file, const List& list, u32 id)
{
    const Entry* entry = list.find(id);
    if (entry == nullptr || entry->size() != 4) {
        return std::nullopt;
    }
    f32 value = 0.0f;
    std::memcpy(&value, file.data() + entry->offset(), 4);
    return value;
}

std::optional<i32> intOf(ByteSpan file, const List& list, u32 id)
{
    const Entry* entry = list.find(id);
    if (entry == nullptr || entry->size() != 4) {
        return std::nullopt;
    }
    return container::readI32(file, *entry);
}

Result<TargetPrioritySet> parseTargetPrioritySet(ByteSpan file, const Record& record)
{
    if (record.flag != recordClass::kTargetPrioritySet) {
        return Error("a target priority set has the class " + record.flagText());
    }
    TargetPrioritySet set;
    for (const Entry& entry : record.list.entries) {
        set.fields.push_back(readField(file, entry));
    }
    set.id = numberOf(set.fields, priorityField::kId).value_or(-1);
    if (const Field* name = findField(set.fields, priorityField::kName); name && name->kind == Field::Kind::Text) {
        set.name = name->text;
    }
    set.brown = numberOf(set.fields, priorityField::kBrown);
    set.red = numberOf(set.fields, priorityField::kRed);
    set.green = numberOf(set.fields, priorityField::kGreen);
    set.blue = numberOf(set.fields, priorityField::kBlue);
    set.others = numberOf(set.fields, priorityField::kOthers);
    set.overlord = numberOf(set.fields, priorityField::kOverlord);
    return set;
}

Result<Emitter> parseEmitter(ByteSpan file, const Record& record)
{
    if (record.flag != recordClass::kEmitter) {
        return Error("a particle type record has the class " + record.flagText());
    }
    Emitter emitter;
    for (const Entry& entry : record.list.entries) {
        emitter.fields.push_back(readField(file, entry));
    }
    emitter.id = numberOf(emitter.fields, emitterField::kId).value_or(-1);
    if (const Field* name = findField(emitter.fields, emitterField::kName); name && name->kind == Field::Kind::Text) {
        emitter.name = name->text;
    }
    Result<WrappedRecords> events = wrappedRecordsOf(file, record.list, emitterField::kEvents, "event");
    if (!events) {
        return events.error();
    }
    emitter.nextEventId = events->nextId;
    for (const Record& eventRecord : events->records) {
        Result<Event> event = parseEvent(file, eventRecord);
        if (!event) {
            return event.error();
        }
        emitter.events.push_back(std::move(*event));
    }
    return emitter;
}

} // namespace

const char* fieldKindName(Field::Kind kind)
{
    switch (kind) {
    case Field::Kind::Number: return "number";
    case Field::Kind::Vec3: return "vec3";
    case Field::Kind::Text: return "text";
    case Field::Kind::Byte: return "byte";
    case Field::Kind::List: return "list";
    case Field::Kind::Raw: return "raw";
    }
    return "?";
}

Rgb unpackRgb(i32 packed)
{
    const u32 bits = static_cast<u32>(packed);
    return Rgb{static_cast<u8>(bits & 0xFF), static_cast<u8>((bits >> 8) & 0xFF), static_cast<u8>((bits >> 16) & 0xFF)};
}

const Field* Event::field(u32 fieldId) const
{
    return findField(fields, fieldId);
}

const Field* Emitter::field(u32 fieldId) const
{
    return findField(fields, fieldId);
}

std::optional<i32> Emitter::imageMin() const
{
    return numberOf(fields, emitterField::kImageMin);
}

std::optional<i32> Emitter::imageMax() const
{
    return numberOf(fields, emitterField::kImageMax);
}

std::optional<Rgb> Emitter::colorMin() const
{
    const std::optional<i32> packed = numberOf(fields, emitterField::kColorMin);
    return packed ? std::optional<Rgb>(unpackRgb(*packed)) : std::nullopt;
}

std::optional<Rgb> Emitter::colorMax() const
{
    const std::optional<i32> packed = numberOf(fields, emitterField::kColorMax);
    return packed ? std::optional<Rgb>(unpackRgb(*packed)) : std::nullopt;
}

const Emitter* Effect::emitter(i32 id) const
{
    for (const Emitter& emitter : emitters) {
        if (emitter.id == id) {
            return &emitter;
        }
    }
    return nullptr;
}

size_t Effect::eventCount() const
{
    size_t count = 0;
    for (const Emitter& emitter : emitters) {
        count += emitter.events.size();
    }
    return count;
}

Result<Effect> parseEffect(ByteSpan file, const container::AssetRecord& record)
{
    if (!recordClass::isEffect(record.record.flag)) {
        return Error(record.chunk + " is not an effect record");
    }
    try {
        Effect effect;
        effect.chunk = record.chunk;
        effect.name = record.name;
        const List& fields = record.record.list;
        if (const Entry* id = fields.find(effectField::kGlobalId); id != nullptr && id->size() == 4) {
            effect.globalId = container::readU32(file, *id);
        }
        if (const Entry* flag = fields.find(effectField::kFlag); flag != nullptr && flag->size() == 1) {
            effect.flag = file[static_cast<size_t>(flag->offset())];
        }
        const Entry* payload = fields.find(effectField::kPayload);
        if (payload == nullptr) {
            return Error(record.chunk + ": no payload list in field 1");
        }
        const std::optional<List> outer = container::parseList(file, *payload);
        if (!outer) {
            return Error(record.chunk + ": field 1 is not a list");
        }
        const Entry* emitters = outer->find(effectField::kEmitters);
        if (emitters == nullptr) {
            return Error(record.chunk + ": the payload holds no field 30");
        }
        const std::optional<List> inner = container::parseList(file, *emitters);
        if (!inner) {
            return Error(record.chunk + ": field 1/30 is not a list");
        }
        // the emitter list lives at the level of field 30 itself: {10 next id, 1 -> records}
        List holder;
        holder.entries.push_back(*emitters);
        Result<WrappedRecords> parsed = wrappedRecordsOf(file, holder, effectField::kEmitters, "particle type");
        if (!parsed) {
            return Error(record.chunk + ": " + parsed.error().message);
        }
        effect.nextEmitterId = parsed->nextId;
        for (const Record& emitterRecord : parsed->records) {
            Result<Emitter> emitter = parseEmitter(file, emitterRecord);
            if (!emitter) {
                return Error(record.chunk + ": " + emitter.error().message);
            }
            effect.emitters.push_back(std::move(*emitter));
        }
        return effect;
    } catch (const ReadError& error) {
        return Error(record.chunk + ": " + error.what());
    }
}

Result<ParticleMap> parseParticleMap(ByteSpan table)
{
    if (table.size() < 5) {
        return Error("a particle map holds at least a magic and a version byte");
    }
    ParticleMap map;
    map.magic.assign(reinterpret_cast<const char*>(table.data()), 4);
    if (!str::isPrintableAscii(table.subspan(0, 4))) {
        return Error("a particle map starts with a printable magic");
    }
    const ByteSpan body = table.subspan(5);
    if (body.size() % 16 != 0) {
        return Error("a particle map holds sixteen bytes per cell, " + std::to_string(body.size()) +
                     " bytes do not divide");
    }
    map.cells.resize(body.size() / 16);
    for (size_t i = 0; i < map.cells.size(); ++i) {
        AtlasCell& cell = map.cells[i];
        std::memcpy(&cell.left, body.data() + 16 * i, 4);
        std::memcpy(&cell.bottom, body.data() + 16 * i + 4, 4);
        std::memcpy(&cell.right, body.data() + 16 * i + 8, 4);
        std::memcpy(&cell.top, body.data() + 16 * i + 12, 4);
    }
    return map;
}

Result<ParticleMap> loadParticleMap(const container::Pack& systemPack, u32 item)
{
    const Entry* entry = systemPack.topList().find(item);
    if (entry == nullptr) {
        return Error("the pack has no top level item " + std::to_string(item));
    }
    const std::optional<List> list = container::parseList(systemPack.bytes(), *entry);
    if (!list) {
        return Error("item " + std::to_string(item) + " is not a list");
    }
    const Entry* size = list->find(10);
    const Entry* blob = list->find(11);
    if (size == nullptr || blob == nullptr || size->size() != 4) {
        return Error("item " + std::to_string(item) + " is not {10 size, 11 table}");
    }
    try {
        const i32 declared = container::readI32(systemPack.bytes(), *size);
        if (declared < 0 || static_cast<u64>(declared) != blob->size()) {
            return Error("item " + std::to_string(item) + " states " + std::to_string(declared) +
                         " bytes for a table of " + std::to_string(blob->size()));
        }
    } catch (const ReadError& error) {
        return Error(error.what());
    }
    return parseParticleMap(
        systemPack.bytes().subspan(static_cast<size_t>(blob->offset()), static_cast<size_t>(blob->size())));
}

std::vector<EffectLink> effectLinksOf(ByteSpan file, const container::AssetRecord& templateRecord)
{
    std::vector<EffectLink> links;
    for (const Entry& entry : templateRecord.record.list.entries) {
        if (entry.size() < 8) {
            continue;
        }
        const std::optional<List> outer = container::parseList(file, entry);
        if (!outer || outer->size() != 1 || outer->entries.front().id != 1 || outer->entries.front().size() <= 1) {
            continue;
        }
        const std::optional<List> records = container::parseList(file, outer->entries.front());
        if (!records) {
            continue;
        }
        for (const Entry& e : records->entries) {
            const std::optional<Record> record = container::parseRecord(file, e);
            if (!record) {
                break;
            }
            if (record->flag[1] != 7 || record->flag[2] != 70 || record->flag[3] != 0) {
                break; // a wrapped list of other records
            }
            const bool sound = record->flag == recordClass::kSoundLink;
            if (!sound && record->flag != recordClass::kEffectLink) {
                continue; // a link of another kind, (91,7,70,0) or (94,7,70,0), beside the effects
            }
            EffectLink link;
            link.hostField = entry.id;
            link.sound = sound;
            if (const Entry* bone = record->list.find(linkField::kBone)) {
                readText(file, *bone, link.bone);
            }
            if (const Entry* target = record->list.find(linkField::kTarget)) {
                if (const std::optional<List> targetList = container::parseList(file, *target)) {
                    if (const Entry* ref = targetList->find(linkField::kTargetRef)) {
                        if (const std::optional<List> refList = container::parseList(file, *ref)) {
                            if (const Entry* id = refList->find(linkField::kTargetId); id && id->size() == 4) {
                                std::memcpy(&link.globalId, file.data() + id->offset(), 4);
                            }
                            if (const Entry* name = refList->find(linkField::kTargetName)) {
                                readText(file, *name, link.name);
                            }
                        }
                    }
                    if (const Entry* offset = targetList->find(linkField::kOffset); offset && offset->size() == 12) {
                        std::memcpy(&link.offset.x, file.data() + offset->offset(), 4);
                        std::memcpy(&link.offset.y, file.data() + offset->offset() + 4, 4);
                        std::memcpy(&link.offset.z, file.data() + offset->offset() + 8, 4);
                    }
                }
            }
            links.push_back(std::move(link));
        }
    }
    return links;
}

const Event* Action::event(i32 id) const
{
    for (const Event& item : events) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

Result<Action> parseAction(ByteSpan file, const container::AssetRecord& record)
{
    if (!recordClass::isAction(record.record.flag)) {
        return Error(record.chunk + " is not a sound action record");
    }
    try {
        Action action;
        action.chunk = record.chunk;
        action.name = record.name;
        const List& fields = record.record.list;
        if (const Entry* id = fields.find(actionField::kGlobalId); id != nullptr && id->size() == 4) {
            action.globalId = container::readU32(file, *id);
        }
        if (const Entry* flag = fields.find(actionField::kFlag); flag != nullptr && flag->size() == 1) {
            action.flag = file[static_cast<size_t>(flag->offset())];
        }
        const Entry* events = fields.find(actionField::kEvents);
        if (events == nullptr) {
            return Error(record.chunk + ": no event list in field 40");
        }
        const std::optional<List> holder = container::parseList(file, *events);
        if (!holder) {
            return Error(record.chunk + ": field 40 is not a list");
        }
        action.maxSimultaneous = intOf(file, *holder, actionField::kMaxSimultaneous);
        action.nextDelay = floatOf(file, *holder, actionField::kNextDelay);
        action.nextDelaySpread = floatOf(file, *holder, actionField::kNextDelaySpread);
        // the event list lives at the level of field 40 itself: {10 next id, 1 -> records}
        List wrapper;
        wrapper.entries.push_back(*events);
        Result<WrappedRecords> parsed = wrappedRecordsOf(file, wrapper, actionField::kEvents, "event");
        if (!parsed) {
            return Error(record.chunk + ": " + parsed.error().message);
        }
        action.nextEventId = parsed->nextId;
        for (const Record& eventRecord : parsed->records) {
            Result<Event> event = parseEvent(file, eventRecord);
            if (!event) {
                return Error(record.chunk + ": " + event.error().message);
            }
            action.events.push_back(std::move(*event));
        }
        return action;
    } catch (const ReadError& error) {
        return Error(record.chunk + ": " + error.what());
    }
}

const Field* TargetPrioritySet::field(u32 fieldId) const
{
    return findField(fields, fieldId);
}

const TargetPrioritySet* TargetPriorities::set(i32 id) const
{
    for (const TargetPrioritySet& item : sets) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

Result<TargetPriorities> loadTargetPriorities(const container::Pack& systemPack)
{
    const ByteSpan file = systemPack.bytes();
    const Entry* item = systemPack.topList().find(kTargetPrioritiesItem);
    if (item == nullptr) {
        return Error("the pack has no top level item " + std::to_string(kTargetPrioritiesItem));
    }
    const std::optional<List> list = container::parseList(file, *item);
    if (!list) {
        return Error("item " + std::to_string(kTargetPrioritiesItem) + " is not a list");
    }
    try {
        TargetPriorities out;
        out.range = floatOf(file, *list, 40).value_or(0.0f);
        out.rangeTwo = floatOf(file, *list, 46).value_or(0.0f);
        if (const Entry* flag = list->find(43); flag != nullptr && flag->size() == 1) {
            out.flag = file[static_cast<size_t>(flag->offset())];
        }
        const Entry* sets = list->find(45);
        if (sets == nullptr) {
            return Error("item " + std::to_string(kTargetPrioritiesItem) + " holds no set list in field 45");
        }
        List wrapper;
        wrapper.entries.push_back(*sets);
        Result<WrappedRecords> parsed = wrappedRecordsOf(file, wrapper, 45, "target priority set");
        if (!parsed) {
            return parsed.error();
        }
        out.nextSetId = parsed->nextId;
        for (const Record& record : parsed->records) {
            Result<TargetPrioritySet> set = parseTargetPrioritySet(file, record);
            if (!set) {
                return set.error();
            }
            out.sets.push_back(std::move(*set));
        }
        return out;
    } catch (const ReadError& error) {
        return Error(error.what());
    }
}

Result<ActionSlots> loadActionSlots(const container::Pack& systemPack)
{
    const ByteSpan file = systemPack.bytes();
    const Entry* item = systemPack.topList().find(kActionSlotsItem);
    if (item == nullptr) {
        return Error("the pack has no top level item " + std::to_string(kActionSlotsItem));
    }
    const std::optional<List> list = container::parseList(file, *item);
    if (!list) {
        return Error("item " + std::to_string(kActionSlotsItem) + " is not a list");
    }
    try {
        ActionSlots out;
        for (const Entry& entry : list->entries) {
            // a slot is list {20 -> {19 global id, 20 name}}; a number or a byte is a parameter
            if (entry.size() <= 4) {
                out.parameters.push_back(readField(file, entry));
                if (entry.id == 40 && entry.size() == 4) {
                    out.version = container::readI32(file, entry);
                }
                continue;
            }
            const std::optional<List> slot = container::parseList(file, entry);
            if (!slot) {
                return Error("slot " + std::to_string(entry.id) + " of item " + std::to_string(kActionSlotsItem) +
                             " is not a list");
            }
            const Entry* ref = slot->find(linkField::kTargetRef);
            if (ref == nullptr) {
                return Error("slot " + std::to_string(entry.id) + " holds no entry 20");
            }
            const std::optional<List> pair = container::parseList(file, *ref);
            if (!pair) {
                return Error("slot " + std::to_string(entry.id) + ": entry 20 is not a list");
            }
            ActionSlot bound;
            bound.slot = entry.id;
            if (const Entry* id = pair->find(linkField::kTargetId); id != nullptr && id->size() == 4) {
                bound.targetId = container::readU32(file, *id);
            }
            if (const Entry* name = pair->find(linkField::kTargetName)) {
                readText(file, *name, bound.name);
            }
            out.entries.push_back(std::move(bound));
        }
        return out;
    } catch (const ReadError& error) {
        return Error(error.what());
    }
}

std::vector<PriorityLink> priorityLinksOf(ByteSpan file, const container::AssetRecord& templateRecord)
{
    std::vector<PriorityLink> links;
    const Entry* behaviours = templateRecord.record.list.find(behaviourField::kBehaviours);
    if (behaviours == nullptr) {
        return links;
    }
    const std::optional<List> outer = container::parseList(file, *behaviours);
    if (!outer) {
        return links;
    }
    const Entry* listEntry = outer->find(behaviourField::kBehaviourList);
    if (listEntry == nullptr) {
        return links;
    }
    const std::optional<List> wrapped = container::parseList(file, *listEntry);
    if (!wrapped || wrapped->size() != 1 || wrapped->entries.front().id != 1 || wrapped->entries.front().size() <= 1) {
        return links;
    }
    const std::optional<List> records = container::parseList(file, wrapped->entries.front());
    if (!records) {
        return links;
    }
    for (const Entry& e : records->entries) {
        const std::optional<Record> record = container::parseRecord(file, e);
        if (!record) {
            break;
        }
        const Entry* set = record->list.find(behaviourField::kPrioritySet);
        if (set == nullptr) {
            continue;
        }
        const std::optional<List> inner = container::parseList(file, *set);
        if (!inner) {
            continue;
        }
        const Entry* id = inner->find(behaviourField::kPrioritySetId);
        if (id == nullptr || id->size() != 4) {
            continue;
        }
        PriorityLink link;
        link.behaviourClass = record->flag;
        link.setId = container::readI32(file, *id);
        if (const Entry* name = record->list.find(behaviourField::kName)) {
            readText(file, *name, link.behaviourName);
        }
        links.push_back(std::move(link));
    }
    return links;
}

namespace {

/// The namespace records of a pack whose class `accept` takes, in file order.
template <typename Accept>
std::vector<container::AssetRecord> namespaceRecords(const container::Pack& pack, Accept accept)
{
    std::vector<container::AssetRecord> out;
    for (const Entry& item : pack.topList().entries) {
        if (std::find(std::begin(kNamespaceSkip), std::end(kNamespaceSkip), item.id) != std::end(kNamespaceSkip)) {
            continue;
        }
        for (container::AssetRecord& record : pack.recordsOf(item.id)) {
            if (accept(record.record.flag)) {
                out.push_back(std::move(record));
            }
        }
    }
    return out;
}

} // namespace

EffectLoader::EffectLoader(const container::Pack& pack)
    : m_pack(pack), m_records(namespaceRecords(pack, recordClass::isEffect))
{}

Result<Effect> EffectLoader::load(const container::AssetRecord& record) const
{
    return parseEffect(m_pack.bytes(), record);
}

std::vector<const container::AssetRecord*> EffectLoader::find(std::string_view chunkOrName) const
{
    std::vector<const container::AssetRecord*> out;
    for (const container::AssetRecord& record : m_records) {
        if (str::iequals(record.chunk, chunkOrName) || str::iequals(record.name, chunkOrName)) {
            out.push_back(&record);
        }
    }
    return out;
}

ActionLoader::ActionLoader(const container::Pack& pack)
    : m_pack(pack), m_records(namespaceRecords(pack, recordClass::isAction))
{
    m_globalIds.reserve(m_records.size());
    for (const container::AssetRecord& record : m_records) {
        u32 id = 0;
        if (const Entry* entry = record.record.list.find(actionField::kGlobalId);
            entry != nullptr && entry->size() == 4) {
            std::memcpy(&id, pack.bytes().data() + entry->offset(), 4);
        }
        m_globalIds.push_back(id);
    }
}

Result<Action> ActionLoader::load(const container::AssetRecord& record) const
{
    return parseAction(m_pack.bytes(), record);
}

std::vector<const container::AssetRecord*> ActionLoader::find(std::string_view chunkOrName) const
{
    std::vector<const container::AssetRecord*> out;
    for (const container::AssetRecord& record : m_records) {
        if (str::iequals(record.chunk, chunkOrName) || str::iequals(record.name, chunkOrName)) {
            out.push_back(&record);
        }
    }
    return out;
}

const container::AssetRecord* ActionLoader::byGlobalId(u32 globalId) const
{
    for (size_t i = 0; i < m_records.size(); ++i) {
        if (m_globalIds[i] == globalId) {
            return &m_records[i];
        }
    }
    return nullptr;
}

} // namespace th::effect
