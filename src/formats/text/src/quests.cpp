#include <th/container/list.hpp>
#include <th/core/file.hpp>
#include <th/text/quests.hpp>

#include <optional>

namespace th::quest {
namespace {

/// Property names the executable gives the fields of a quest, each held by
/// the data as well: the three keys by their contents; Domain and Subdomain by
/// the D<n>S<m> of the quest names and the sub maps of the domains in item 70
/// of the system pack; CounterMax by the counts the quest texts name; the
/// three script fields by being written in every record in the shape of an
/// empty script, OnCompleted with byte code on 28; ShowCorruption by the 20
/// quests whose script activates a corruption title and Redemption by the six
/// whose script has a redeeming branch. Field 51, an i32 1 on eleven quests,
/// stays unnamed: Priority and Type of quest are both left over for it.
struct FieldName
{
    u32 id;
    const char* name;
};

constexpr FieldName kFieldNames[]{
    {43, "Description"},
    {44, "DescriptionDone"},
    {45, "Domain"},
    {46, "Subdomain"},
    {47, "Script OnEnabled"},
    {48, "Script OnCompleted"},
    {49, "Script OnCounterChanged"},
    {50, "CounterMax"},
    {52, "DescriptionDoneEvil"},
    {54, "ShowCorruption"},
    {55, "Redemption"},
};

std::string nameOf(u32 id)
{
    for (const FieldName& field : kFieldNames) {
        if (field.id == id) {
            return field.name;
        }
    }
    return {};
}

/// Reads one field into the shape its bytes have.
Field readField(ByteSpan bytes, const container::Entry& entry)
{
    Field field;
    field.id = entry.id;
    field.name = nameOf(entry.id);
    field.data = entry.data;
    if (entry.size() == 1) {
        field.kind = ValueKind::Byte;
        field.number = bytes[static_cast<size_t>(entry.offset())];
        return field;
    }
    if (entry.size() == 4) {
        field.kind = ValueKind::Number;
        field.number = container::readI32(bytes, entry);
        return field;
    }
    if (entry.size() > 4) {
        // a bare string: the length counts the bytes that follow it
        const u32 length = container::readU32(bytes, entry);
        if (static_cast<u64>(length) + 4 == entry.size()) {
            field.kind = ValueKind::Text;
            field.text = container::readLengthString(bytes, entry);
            return field;
        }
    }
    if (const std::optional<container::List> list = container::parseList(bytes, entry)) {
        if (list->size() == 1 && list->entries[0].id == 20) {
            const container::Entry& value = list->entries[0];
            if (value.size() == 4) {
                field.kind = ValueKind::Count;
                field.number = container::readI32(bytes, value);
            } else {
                field.kind = ValueKind::Key;
                field.text = container::readLengthString(bytes, value);
            }
            return field;
        }
        const container::Entry* size = list->find(22);
        const container::Entry* code = list->find(23);
        if (size && code) {
            field.kind = ValueKind::Script;
            field.number = static_cast<i32>(code->size());
            field.data = code->data;
            return field;
        }
    }
    return field;
}

} // namespace

const Field* Quest::field(u32 fieldId) const
{
    for (const Field& value : fields) {
        if (value.id == fieldId) {
            return &value;
        }
    }
    return nullptr;
}

Result<std::vector<Quest>> parseQuests(ByteSpan bytes)
{
    try {
        const std::optional<container::List> top = container::parseList(bytes, Span{0, bytes.size()});
        if (!top || top->size() != 2 || top->entries[0].id != 10 || top->entries[1].id != 1) {
            return Error("not a quest file: the top list is not {10 count, 1 records}");
        }
        const std::optional<container::List> array = container::parseList(bytes, top->entries[1]);
        if (!array) {
            return Error("not a quest file: the record array does not parse");
        }
        std::vector<Quest> quests;
        quests.reserve(array->size());
        for (const container::Entry& entry : array->entries) {
            const std::optional<container::Record> record = container::parseRecord(bytes, entry);
            if (!record) {
                return Error("quest " + std::to_string(entry.id) + " is not a record");
            }
            if (record->flag != kQuestRecordFlag) {
                return Error("quest " + std::to_string(entry.id) + " is of class " + record->flagText());
            }
            Quest quest;
            quest.span = entry.data;
            for (const container::Entry& value : record->list.entries) {
                quest.fields.push_back(readField(bytes, value));
            }
            const Field* id = quest.field(1);
            const Field* name = quest.field(2);
            if (!id || id->kind != ValueKind::Number || !name || name->kind != ValueKind::Text) {
                return Error("quest " + std::to_string(entry.id) + " carries no id and name");
            }
            quest.id = id->number;
            quest.name = name->text;
            const auto key = [&quest](u32 fieldId) {
                const Field* value = quest.field(fieldId);
                return value && value->kind == ValueKind::Key ? value->text : std::string();
            };
            quest.descriptionKey = key(43);
            quest.doneKey = key(44);
            quest.doneEvilKey = key(52);
            quests.push_back(std::move(quest));
        }
        return quests;
    } catch (const ReadError& error) {
        return Error(std::string("quest file: ") + error.what());
    }
}

Result<std::vector<Quest>> loadQuests(const std::filesystem::path& path)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    Result<std::vector<Quest>> quests = parseQuests(ByteSpan(data->data(), data->size()));
    if (!quests) {
        return Error(file::toUtf8(path) + ": " + quests.error().message);
    }
    return quests;
}

} // namespace th::quest
