#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/action_exporter.hpp>
#include <th/lab/schema.hpp>

#include <cmath>
#include <string>
#include <unordered_map>

namespace th::exporter {

namespace {

std::string relativeTo(const std::filesystem::path& path, const std::filesystem::path& root)
{
    if (root.empty()) {
        return file::toUtf8(path);
    }
    std::error_code ec;
    const std::filesystem::path relative = std::filesystem::relative(path, root, ec);
    if (ec || relative.empty() || relative.native().starts_with(L"..")) {
        return file::toUtf8(path);
    }
    return file::toUtf8(relative);
}

/// The name a field goes out under: the schema name, or f<id> for a field
/// the schema leaves unnamed.
std::string jsonKey(const std::array<u8, 4>& flag, u32 id)
{
    const std::string_view named = lab::fieldName(flag, std::to_string(id), lab::Scope::Pack);
    return named.empty() ? "f" + std::to_string(id) : std::string(named);
}

json::Value fieldValue(const std::array<u8, 4>& flag, const effect::Field& field)
{
    switch (field.kind) {
    case effect::Field::Kind::Number: {
        const lab::FieldEntry* entry = lab::fieldEntry(flag, std::to_string(field.id), lab::Scope::Pack);
        if (entry != nullptr && entry->type == lab::FieldType::Float32 && std::isfinite(field.asFloat)) {
            return json::Value(static_cast<double>(field.asFloat));
        }
        if (entry != nullptr) {
            return json::Value(field.asInt);
        }
        // a number the schema does not read: both ways, the reader picks
        json::Value both = json::Value::object();
        both.set("int", field.asInt);
        if (std::isfinite(field.asFloat)) {
            both.set("float", static_cast<double>(field.asFloat));
        }
        return both;
    }
    case effect::Field::Kind::Vec3: {
        json::Value out = json::Value::array();
        out.push(static_cast<double>(field.vec3.x));
        out.push(static_cast<double>(field.vec3.y));
        out.push(static_cast<double>(field.vec3.z));
        return out;
    }
    case effect::Field::Kind::Text: return json::Value(field.text);
    case effect::Field::Kind::Byte: return json::Value(static_cast<int>(field.byte));
    case effect::Field::Kind::List:
    case effect::Field::Kind::Raw: {
        json::Value out = json::Value::object();
        out.set("bytes", static_cast<unsigned long long>(field.size));
        return out;
    }
    }
    return json::Value();
}

json::Value eventJson(const effect::Event& event, const ActionResolver& resolver)
{
    json::Value out = json::Value::object();
    out.set("id", event.id);
    out.set("name", event.name);
    json::Value sound = json::Value::object();
    sound.set("chunk", event.soundChunk);
    sound.set("name", event.soundName);
    const ResolvedSound resolved = resolveSound(event.soundChunk, resolver);
    sound.set("resolved", resolved.resolved);
    if (resolved.resolved) {
        sound.set("file", resolved.file);
        if (!resolved.name.empty() && resolved.name != event.soundName) {
            sound.set("recordName", resolved.name);
        }
    }
    out.set("sound", std::move(sound));
    json::Value fields = json::Value::object();
    for (const effect::Field& field : event.fields) {
        if (field.id == effect::eventField::kId || field.id == effect::eventField::kName ||
            field.id == effect::eventField::kSoundLink) {
            continue;
        }
        fields.set(jsonKey(effect::recordClass::kEvent, field.id), fieldValue(effect::recordClass::kEvent, field));
    }
    out.set("fields", std::move(fields));
    return out;
}

} // namespace

ResolvedSound resolveSound(const std::string& chunk, const ActionResolver& resolver)
{
    ResolvedSound out;
    if (chunk.empty()) {
        return out;
    }
    if (resolver.pack != nullptr) {
        if (const container::AssetRecord* record = resolver.pack->findRecord(chunk)) {
            out.resolved = true;
            out.file = relativeTo(resolver.pack->path(), resolver.gameRoot);
            out.path = resolver.pack->path();
            out.name = record->name;
            return out;
        }
    }
    if (resolver.chunks != nullptr) {
        if (const std::filesystem::path* file = resolver.chunks->file(chunk)) {
            out.resolved = true;
            out.file = relativeTo(*file, resolver.gameRoot);
            out.path = *file;
        }
    }
    return out;
}

json::Value actionJson(const effect::Action& action, const ActionResolver& resolver)
{
    json::Value out = json::Value::object();
    out.set("chunk", action.chunk);
    out.set("name", action.name);
    out.set("globalId", static_cast<unsigned>(action.globalId));
    out.set("flag", static_cast<int>(action.flag));
    out.set("nextEventId", action.nextEventId);
    if (action.maxSimultaneous) {
        out.set("maxSimultaneous", *action.maxSimultaneous);
    }
    if (action.nextDelay) {
        out.set("nextDelay", static_cast<double>(*action.nextDelay));
    }
    if (action.nextDelaySpread) {
        out.set("nextDelaySpread", static_cast<double>(*action.nextDelaySpread));
    }
    json::Value events = json::Value::array();
    for (const effect::Event& event : action.events) {
        events.push(eventJson(event, resolver));
    }
    out.set("events", std::move(events));
    return out;
}

json::Value targetPrioritiesJson(const effect::TargetPriorities& priorities)
{
    json::Value out = json::Value::object();
    out.set("range", static_cast<double>(priorities.range));
    out.set("flag", static_cast<int>(priorities.flag));
    out.set("rangeTwo", static_cast<double>(priorities.rangeTwo));
    out.set("nextSetId", priorities.nextSetId);
    json::Value sets = json::Value::array();
    for (const effect::TargetPrioritySet& set : priorities.sets) {
        json::Value entry = json::Value::object();
        entry.set("id", set.id);
        entry.set("name", set.name);
        const auto weight = [&entry](const char* key, const std::optional<i32>& value) {
            if (value) {
                entry.set(key, *value);
            }
        };
        weight("brown", set.brown);
        weight("red", set.red);
        weight("green", set.green);
        weight("blue", set.blue);
        weight("others", set.others);
        weight("overlord", set.overlord);
        json::Value fields = json::Value::object();
        for (const effect::Field& field : set.fields) {
            fields.set(jsonKey(effect::recordClass::kTargetPrioritySet, field.id),
                       fieldValue(effect::recordClass::kTargetPrioritySet, field));
        }
        entry.set("fields", std::move(fields));
        sets.push(std::move(entry));
    }
    out.set("sets", std::move(sets));
    return out;
}

json::Value actionSlotsJson(const effect::ActionSlots& slots, const effect::ActionLoader* actions,
                            const effect::EffectLoader* effects)
{
    json::Value out = json::Value::object();
    out.set("version", slots.version);
    json::Value parameters = json::Value::object();
    for (const effect::Field& field : slots.parameters) {
        parameters.set("f" + std::to_string(field.id), fieldValue({}, field));
    }
    out.set("parameters", std::move(parameters));
    // the effects carry the same global id in field 22: parsed once, the two
    // slots that name an effect find theirs here
    std::unordered_map<u32, std::string> effectChunks;
    if (effects != nullptr) {
        for (const container::AssetRecord& record : effects->effects()) {
            if (const Result<effect::Effect> parsed = effects->load(record)) {
                effectChunks.emplace(parsed->globalId, record.chunk);
            }
        }
    }
    json::Value list = json::Value::array();
    for (const effect::ActionSlot& slot : slots.entries) {
        json::Value entry = json::Value::object();
        entry.set("slot", static_cast<unsigned>(slot.slot));
        entry.set("globalId", static_cast<unsigned>(slot.targetId));
        entry.set("name", slot.name);
        std::string kind;
        std::string chunk;
        if (actions != nullptr) {
            if (const container::AssetRecord* record = actions->byGlobalId(slot.targetId)) {
                kind = "action";
                chunk = record->chunk;
            }
        }
        if (kind.empty()) {
            if (const auto found = effectChunks.find(slot.targetId); found != effectChunks.end()) {
                kind = "effect";
                chunk = found->second;
            }
        }
        entry.set("resolved", !kind.empty());
        if (!kind.empty()) {
            entry.set("kind", kind);
            entry.set("chunk", chunk);
        }
        list.push(std::move(entry));
    }
    out.set("slots", std::move(list));
    return out;
}

Result<ExportOutput> ActionExporter::run(const AssetRef& asset, const ExportTarget& target,
                                         const ExportOptions& options, const ExportContext& context,
                                         const ProgressCallback& progress, const CancelToken& cancel)
{
    const std::filesystem::path source = context.resolve(asset);
    progress({0.1f, "reading the pack"});
    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(source);
    if (!pack) {
        return pack.error();
    }
    const effect::ActionLoader loader(**pack);
    const container::AssetRecord* record = nullptr;
    for (const container::AssetRecord& candidate : loader.actions()) {
        if (candidate.chunk == asset.chunk) {
            record = &candidate;
            break;
        }
    }
    if (record == nullptr) {
        return Error("no sound action " + asset.chunk + " in " + file::toUtf8(source.filename()));
    }
    Result<effect::Action> action = loader.load(*record);
    if (!action) {
        return action.error();
    }
    if (cancel.cancelled()) {
        return Error("cancelled");
    }

    progress({0.5f, "resolving the sounds"});
    ActionResolver resolver;
    resolver.pack = pack->get();
    resolver.chunks = context.chunkIndex();
    resolver.gameRoot = context.gameRoot;

    progress({0.8f, "writing the json"});
    const std::string text = json::stringify(actionJson(*action, resolver)) + "\n";
    const std::filesystem::path out = target.file("json");
    ExportOutput output;
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return output;
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status.error();
    }
    const ByteSpan bytes(reinterpret_cast<const u8*>(text.data()), text.size());
    if (const Status status = file::writeAll(out, bytes); !status) {
        return status.error();
    }
    output.written.push_back(out);
    output.bytes += bytes.size();
    progress({1.0f, "done"});
    return output;
}

} // namespace th::exporter
