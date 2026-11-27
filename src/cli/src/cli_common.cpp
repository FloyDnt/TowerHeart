#include "cli_common.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/core/version.hpp>
#include <th/effect/effect.hpp>
#include <th/export/action_exporter.hpp>
#include <th/export/cutscene_view.hpp>
#include <th/export/export_job.hpp>
#include <th/export/export_preset.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/export/map_report.hpp>
#include <th/export/text_exporter.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/entity_record.hpp>
#include <th/lab/report.hpp>
#include <th/map/environment.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/script_calls.hpp>
#include <th/map/script_index.hpp>
#include <th/map/template_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/chunk_index.hpp>
#include <th/project/installation_packs.hpp>
#include <th/project/pack_cache.hpp>
#include <th/project/pack_scripts.hpp>
#include <th/save/slot.hpp>
#include <th/script/lua50.hpp>
#include <th/text/localisation.hpp>
#include <th/text/quests.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace th::cli {

json::Value vec3(const Vec3& v)
{
    return json::Value(json::Value::Array{v.x, v.y, v.z});
}

json::Value vec4(f32 x, f32 y, f32 z, f32 w)
{
    return json::Value(json::Value::Array{x, y, z, w});
}

/// Indexes the installation with a percent counter on stderr, the way both
/// the `catalog` and the `export` commands want it. `cacheFolder` may be
/// empty, and the catalog is then built from scratch.
Result<project::Catalog> buildCatalog(const ContentRoot& root, const std::string& cacheFolder)
{
    size_t lastPercent = 101;
    const project::Catalog::Progress progress = [&lastPercent](size_t done, size_t total, const std::string&) {
        const size_t percent = total ? done * 100 / total : 100;
        if (percent != lastPercent && percent % 10 == 0) {
            lastPercent = percent;
            std::fprintf(stderr, "\r%3zu%%", percent);
        }
    };
    Result<project::Catalog> catalog =
        cacheFolder.empty()
            ? project::Catalog::build(root, progress)
            : project::Catalog::buildCached(root, file::fromUtf8(cacheFolder) / "catalog.bin", progress);
    std::fprintf(stderr, "\r     \r");
    return catalog;
}

/// Shared narrowing of the catalog by the `catalog` and `export` switches:
/// asset kind, text in the name or the chunk, expansion only.
bool matchesFilter(const project::AssetEntry& asset, const std::string& kindName, const std::string& search,
                   bool expansionOnly)
{
    if (!kindName.empty() && kindName != assetKindName(asset.kind)) {
        return false;
    }
    if (!search.empty() && str::toLower(asset.name).find(str::toLower(search)) == std::string::npos &&
        str::toLower(asset.chunk).find(str::toLower(search)) == std::string::npos) {
        return false;
    }
    return !expansionOnly || asset.expansion;
}

/// `text` widened to `width` with spaces, for a column of a listing.
std::string pad(std::string text, size_t width)
{
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

/// One decoded level to a file, in the format the image writers agree on.
Status writeTga(const std::filesystem::path& path, u32 width, u32 height, const Bytes& rgba)
{
    const Result<Bytes> file = image::encodeTga(width, height, ByteSpan(rgba));
    if (!file) {
        return file.error();
    }
    return file::writeAll(path, ByteSpan(*file));
}

bool matches(const std::string& candidate, const std::string& wanted)
{
    return !candidate.empty() && str::iequals(candidate, wanted);
}

u64 instructionCount(const script::LuaFunction& function)
{
    u64 total = function.code.size();
    for (const script::LuaFunction& child : function.children) {
        total += instructionCount(child);
    }
    return total;
}

/// The language of --lang, or nothing when the switch is absent; `bad` is set
/// when it names no language of the tables.
std::optional<text::Language> languageOption(const Args& args, bool& bad)
{
    if (!args.has("lang")) {
        return std::nullopt;
    }
    const std::optional<text::Language> language = text::languageFromName(args.get("lang"));
    bad = !language.has_value();
    return language;
}

/// The installation a map file sits in: the first folder above it that holds
/// Resources/ and Maps/. Empty when there is none, and the lines of the
/// timeline then stay keys.
std::filesystem::path installationOf(const std::filesystem::path& mapFile)
{
    for (std::filesystem::path dir = mapFile.parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (ContentRoot(dir).valid()) {
            return dir;
        }
        if (!dir.has_relative_path()) {
            break;
        }
    }
    return {};
}

/// `lab` addresses bytes either by a key under a game root (two arguments) or
/// by a plain file (one argument).
/// Column helpers for the shader listing; the format helper knows no widths.
std::string padRight(std::string text, size_t width)
{
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

std::string padLeft(std::string text, size_t width)
{
    if (text.size() < width) {
        text.insert(0, width - text.size(), ' ');
    }
    return text;
}

/// The pack `thcli effect` reads: a pack file as given, or the system pack
/// under a game root, which holds the 596 effects of the game itself.
std::filesystem::path effectPackPath(const std::filesystem::path& given)
{
    std::error_code ec;
    if (std::filesystem::is_directory(given, ec)) {
        return given / "Resources" / "System.psp";
    }
    return given;
}

std::string rgbText(const effect::Rgb& colour)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", colour.r, colour.g, colour.b);
    return buffer;
}

/// A four byte field printed the way it reads best: a float when its bits are
/// no small integer, the integer otherwise, both when either could be meant.
std::string numberText(const effect::Field& field)
{
    const bool smallInt = field.asInt > -100000 && field.asInt < 100000;
    const bool plausibleFloat = std::isfinite(field.asFloat) && std::fabs(field.asFloat) < 1e6f &&
                                (field.asFloat == 0.0f || std::fabs(field.asFloat) > 1e-5f);
    if (smallInt && field.asInt != 0 && !plausibleFloat) {
        return std::to_string(field.asInt);
    }
    if (!smallInt && plausibleFloat) {
        return str::format("{}", field.asFloat);
    }
    if (field.asInt == 0) {
        return "0";
    }
    return str::format("{} (i32 {})", field.asFloat, field.asInt);
}

/// A field printed by what the schema says it is where the schema says
/// something, by its size otherwise.
std::string fieldValueText(const std::array<u8, 4>& flag, const effect::Field& field)
{
    const lab::FieldEntry* entry = lab::fieldEntry(flag, std::to_string(field.id), lab::Scope::Pack);
    if (entry != nullptr && field.kind == effect::Field::Kind::Number) {
        switch (entry->type) {
        case lab::FieldType::Color: return rgbText(effect::unpackRgb(field.asInt));
        case lab::FieldType::Int32:
        case lab::FieldType::Id: return std::to_string(field.asInt);
        case lab::FieldType::Float32: return str::format("{}", field.asFloat);
        default: break;
        }
    }
    switch (field.kind) {
    case effect::Field::Kind::Number: return numberText(field);
    case effect::Field::Kind::Vec3: return str::format("({} {} {})", field.vec3.x, field.vec3.y, field.vec3.z);
    case effect::Field::Kind::Text: return "\"" + field.text + "\"";
    case effect::Field::Kind::Byte: return std::to_string(field.byte);
    case effect::Field::Kind::List: return str::format("list, {} bytes", field.size);
    case effect::Field::Kind::Raw: return str::format("{} bytes", field.size);
    }
    return {};
}

/// The schema name of a field of an emitter or an event, a question mark on
/// a hypothesis, empty for a field no note has named.
std::string effectFieldName(const std::array<u8, 4>& flag, u32 id)
{
    const lab::FieldEntry* entry = lab::fieldEntry(flag, std::to_string(id), lab::Scope::Pack);
    if (entry == nullptr) {
        return {};
    }
    std::string name(entry->name);
    if (entry->confidence == lab::Confidence::Hypothesis) {
        name += '?';
    }
    return name;
}

/// A value as the report prints it: one line, a long text cut at a character
/// boundary with its length beside it.
std::string valueLine(const std::string& value)
{
    constexpr size_t kShown = 96;
    std::string out;
    size_t cut = value.size();
    if (value.size() > kShown) {
        cut = kShown;
        while (cut > 0 && (static_cast<u8>(value[cut]) & 0xC0) == 0x80) {
            --cut;
        }
    }
    for (size_t i = 0; i < cut; ++i) {
        const char c = value[i];
        out.push_back(c == '\r' || c == '\n' || c == '\t' ? ' ' : c);
    }
    if (cut < value.size()) {
        out += str::format(" ... ({} bytes of text)", value.size());
    }
    return out;
}

/// What an edit of one field did: the two values, the size of the file, the
/// lists laid out again, the derived fields set and the ones left as stored.
Status checkCopyPath(const std::filesystem::path& out, const std::filesystem::path& gameRoot,
                     const std::filesystem::path& path)
{
    if (!gameRoot.empty() && file::liesUnder(out, gameRoot)) {
        return Error("--out lies inside the game folder " + file::toUtf8(gameRoot) +
                     "; the tool never writes into the game, so the copy goes elsewhere and is carried in by hand");
    }
    if (file::samePath(out, path)) {
        return Error("--out names the file being edited; the edit writes a copy");
    }
    return Status::success();
}

Result<lab::EditSession> copySession(const std::filesystem::path& path, const std::filesystem::path& gameRoot)
{
    Result<Bytes> data = file::readAll(path);
    if (!data) {
        return data.error();
    }
    const std::filesystem::path relative =
        !gameRoot.empty() && file::liesUnder(path, gameRoot) ? path.lexically_relative(gameRoot) : path.filename();
    return lab::EditSession::open(std::move(*data), relative);
}

void printScriptEdit(const lab::SessionEdit& edit)
{
    line("script     : {} ({})", edit.subject, edit.className);
    printFieldEdit(edit.result);
}

void addScriptEdit(json::Value& out, const lab::SessionEdit& edit)
{
    out.set("script", edit.subject);
    out.set("place", edit.className);
    out.set("edit", lab::recipeEditJson(edit));
    addFieldEdit(out, edit.result);
}

void printTextureEdit(const lab::SessionEdit& edit)
{
    line("texture    : {} ({})", edit.subject, edit.request.locator.chunk);
    printFieldEdit(edit.result);
}

void addTextureEdit(json::Value& out, const lab::SessionEdit& edit)
{
    out.set("texture", edit.request.locator.chunk);
    out.set("name", edit.subject);
    out.set("edit", lab::recipeEditJson(edit));
    addFieldEdit(out, edit.result);
}

void printFieldEdit(const lab::FieldEdit& edit)
{
    if (edit.inserted) {
        line("put in     : the record lacked the field; it went in at place {}{}", edit.insertIndex + 1,
             edit.insertAfter == 0 ? std::string(", first") : str::format(", behind field {}", edit.insertAfter));
    }
    if (edit.writtenAs != 0) {
        line("written as : field {}: a structure piece turns by its quarter turns about y, and this one carries no "
             "field 21",
             edit.writtenAs);
    }
    line("old value  : {}", valueLine(edit.oldValue));
    line("new value  : {}", valueLine(edit.newValue));
    line("file size  : {} -> {} bytes", str::groupDigits(edit.oldSize), str::groupDigits(edit.newSize));
    const size_t relaid = static_cast<size_t>(
        std::count_if(edit.lists.begin(), edit.lists.end(), [](const container::ListChange& c) { return c.relaid; }));
    const size_t reformed = static_cast<size_t>(std::count_if(
        edit.lists.begin(), edit.lists.end(), [](const container::ListChange& c) { return c.formChanged; }));
    line("lists      : {} from the top to the field, {} with offsets moved, {} with a new form", edit.lists.size(),
         relaid, reformed);
    for (const container::ListChange& change : edit.lists) {
        if (change.formChanged) {
            line("form       : list at byte {}: type {} -> {}, i32 pairs {} -> {}", change.headerOffset,
                 static_cast<int>(change.oldType), static_cast<int>(change.newType), change.oldWide, change.newWide);
        }
    }
    for (const std::string& recomputed : edit.recomputed) {
        line("recomputed : {}", recomputed);
    }
    for (const std::string& warning : edit.warnings) {
        line("warning    : {}", warning);
    }
}

/// What a text request did: the key and the language, the cell, the two
/// strings, the size of the file and the derived fields.
void printTextEdit(const lab::SessionEdit& edit)
{
    line("key        : {}", edit.subject.empty() ? edit.request.key : edit.subject);
    line("language   : {}", edit.request.language);
    for (const std::string& cell : edit.fields) {
        line("cell       : {}", cell);
    }
    line("old text   : {}", valueLine(edit.result.oldValue));
    line("new text   : {}", valueLine(edit.result.newValue));
    line("file size  : {} -> {} bytes", str::groupDigits(edit.result.oldSize), str::groupDigits(edit.result.newSize));
    for (const std::string& recomputed : edit.result.recomputed) {
        line("recomputed : {}", recomputed);
    }
    for (const std::string& warning : edit.result.warnings) {
        line("warning    : {}", warning);
    }
}

/// What a copy or a removal did: the record that came or went, the id and
/// the chunk of a copy, the references a removal leaves, then the sizes and
/// the lists as for a field.
void printRecordEdit(const lab::SessionEdit& edit)
{
    const lab::EditRequest& request = edit.request;
    if (request.kind == lab::EditRequest::Kind::Add) {
        line("added      : {} (template {}) as entity {} in group {}", edit.subject, request.templateId, request.newId,
             request.locator.group);
        line("rule       : the fields of the {}", edit.className);
        for (const std::string& field : edit.fields) {
            line("field      : {}", field);
        }
    } else if (request.kind == lab::EditRequest::Kind::Copy) {
        line("copy of    : {}  {} of {}", request.locator.text(), edit.subject, edit.className);
        if (request.locator.kind == lab::EditLocator::Kind::Entity) {
            line("new id     : {}", request.newId);
            line("position   : {}", request.position.empty() ? "the one of the original" : request.position);
            line("script name: {}", request.keepName ? "kept" : "left out");
        } else {
            line("new chunk  : {}", request.newChunk);
            if (request.newId != 0) {
                line("global id  : {}", request.newId);
            }
        }
    } else {
        line("removed    : {}  {} of {}", request.locator.text(), edit.subject, edit.className);
        line("references : {}", edit.references.empty() ? "none in the file" : std::to_string(edit.references.size()));
        for (const std::string& reference : edit.references) {
            line("             {}", reference);
        }
    }
    line("file size  : {} -> {} bytes", str::groupDigits(edit.result.oldSize), str::groupDigits(edit.result.newSize));
    const size_t relaid = static_cast<size_t>(std::count_if(edit.result.lists.begin(), edit.result.lists.end(),
                                                            [](const container::ListChange& c) { return c.relaid; }));
    line("lists      : {} from the top to the record, {} laid out again", edit.result.lists.size(), relaid);
    for (const container::ListChange& change : edit.result.lists) {
        if (change.oldCount != change.newCount) {
            line("entries    : list at byte {}: {} -> {}{}", change.headerOffset, change.oldCount, change.newCount,
                 change.renumbered ? ", numbered again from the first" : "");
        }
    }
    for (const std::string& recomputed : edit.result.recomputed) {
        line("recomputed : {}", recomputed);
    }
    for (const std::string& warning : edit.result.warnings) {
        line("warning    : {}", warning);
    }
}

json::Value writtenFile(const std::filesystem::path& path)
{
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(path));
    out.set("bytes", error ? json::Value() : json::Value(static_cast<unsigned long long>(size)));
    return out;
}

json::Value textsJson(const std::vector<std::string>& texts)
{
    json::Value out = json::Value::array();
    for (const std::string& text : texts) {
        out.push(text);
    }
    return out;
}

namespace {

json::Value sizesJson(u64 oldSize, u64 newSize)
{
    json::Value out = json::Value::object();
    out.set("old", static_cast<unsigned long long>(oldSize));
    out.set("new", static_cast<unsigned long long>(newSize));
    return out;
}

/// Every list from the top to the edit: where it starts, its sizes, entries
/// and form before and after, and whether it was laid out again.
json::Value listsJson(const std::vector<container::ListChange>& changes)
{
    json::Value lists = json::Value::array();
    for (const container::ListChange& change : changes) {
        json::Value item = json::Value::object();
        item.set("offset", static_cast<unsigned long long>(change.headerOffset));
        item.set("size", sizesJson(change.oldSize, change.newSize));
        item.set("entries", sizesJson(change.oldCount, change.newCount));
        item.set("type", sizesJson(change.oldType, change.newType));
        item.set("widePairs", sizesJson(change.oldWide, change.newWide));
        item.set("relaid", change.relaid);
        item.set("formChanged", change.formChanged);
        item.set("renumbered", change.renumbered);
        lists.push(std::move(item));
    }
    return lists;
}

/// A copy, as members of `out`: the original, its subject and class, and the
/// id or the chunk the copy took.
void addCopy(json::Value& out, const lab::SessionEdit& edit)
{
    const lab::EditRequest& request = edit.request;
    out.set("from", request.locator.text());
    out.set("subject", edit.subject);
    out.set("class", edit.className);
    if (request.locator.kind == lab::EditLocator::Kind::Entity) {
        out.set("id", request.newId);
        out.set("position", request.position.empty() ? json::Value() : json::Value(request.position));
        out.set("keepName", request.keepName);
        return;
    }
    out.set("chunk", request.newChunk);
    out.set("id", request.newId != 0 ? json::Value(request.newId) : json::Value());
}

} // namespace

void addFieldEdit(json::Value& out, const lab::FieldEdit& edit)
{
    if (edit.inserted) {
        json::Value inserted = json::Value::object();
        inserted.set("place", static_cast<unsigned long long>(edit.insertIndex + 1));
        inserted.set("behind", edit.insertAfter == 0 ? json::Value() : json::Value(edit.insertAfter));
        out.set("inserted", std::move(inserted));
    }
    if (edit.writtenAs != 0) {
        out.set("writtenAs", edit.writtenAs);
    }
    out.set("oldValue", edit.oldValue);
    out.set("newValue", edit.newValue);
    out.set("size", sizesJson(edit.oldSize, edit.newSize));
    out.set("lists", listsJson(edit.lists));
    out.set("recomputed", textsJson(edit.recomputed));
    out.set("warnings", textsJson(edit.warnings));
}

void addTextEdit(json::Value& out, const lab::SessionEdit& edit)
{
    out.set("key", edit.subject.empty() ? edit.request.key : edit.subject);
    out.set("language", edit.request.language);
    out.set("cells", textsJson(edit.fields));
    out.set("edit", lab::recipeEditJson(edit));
    addFieldEdit(out, edit.result);
}

void addRecordEdit(json::Value& out, const lab::SessionEdit& edit)
{
    const lab::EditRequest& request = edit.request;
    out.set("edit", lab::recipeEditJson(edit));
    if (request.kind == lab::EditRequest::Kind::Add) {
        out.set("subject", edit.subject);
        out.set("template", request.templateId);
        out.set("id", request.newId);
        out.set("group", request.locator.group);
        out.set("class", edit.className);
        out.set("fields", textsJson(edit.fields));
    } else if (request.kind == lab::EditRequest::Kind::Copy) {
        addCopy(out, edit);
    } else {
        out.set("from", request.locator.text());
        out.set("subject", edit.subject);
        out.set("class", edit.className);
        out.set("references", textsJson(edit.references));
    }
    out.set("size", sizesJson(edit.result.oldSize, edit.result.newSize));
    out.set("lists", listsJson(edit.result.lists));
    out.set("recomputed", textsJson(edit.result.recomputed));
    out.set("warnings", textsJson(edit.result.warnings));
}

/// The template index of the installation, built (or read from the cache
/// under the temp folder, as thcli map keeps it) the first time it is asked.
std::shared_ptr<map::TemplateIndex> templateIndexOf(const std::filesystem::path& gameRoot, std::string& failure)
{
    static std::map<std::string, std::shared_ptr<map::TemplateIndex>> built;
    const std::string key = file::toUtf8(gameRoot);
    if (const auto found = built.find(key); found != built.end()) {
        return found->second;
    }
    std::vector<ContentFile> packs;
    for (const ContentFile& cf : ContentRoot{gameRoot}.scan()) {
        if (cf.kind == ContentKind::ResourcePack) {
            packs.push_back(cf);
        }
    }
    // kept between runs where the run may write; built afresh where it may not
    const std::optional<std::filesystem::path> cacheFile = file::indexFile("th_cli", "templates.bin");
    Result<map::TemplateIndex> index =
        cacheFile ? map::TemplateIndex::buildCached(packs, *cacheFile) : map::TemplateIndex::build(packs);
    if (!index) {
        failure = index.error().message;
        return nullptr;
    }
    auto shared = std::make_shared<map::TemplateIndex>(std::move(*index));
    built[key] = shared;
    return shared;
}

Result<map::MetaInts> metaIntsOf(const Args& args, std::string_view slotOption, std::string_view intsOption)
{
    const std::string slot = args.get(std::string(slotOption));
    return save::metaIntsOf(slot.empty() ? std::filesystem::path() : file::fromUtf8(slot),
                            args.get(std::string(intsOption)));
}

/// How a session of this installation finds a template by its global id.
lab::TemplateLookup templateLookupOf(const std::filesystem::path& gameRoot)
{
    return [gameRoot](u32 id) -> std::optional<lab::TemplateFacts> {
        std::string failure;
        const std::shared_ptr<map::TemplateIndex> index = templateIndexOf(gameRoot, failure);
        if (!index) {
            return std::nullopt;
        }
        const map::ObjectTemplate* found = index->find(id);
        if (found == nullptr) {
            return std::nullopt;
        }
        lab::TemplateFacts facts;
        facts.id = found->id;
        facts.flag = found->flag;
        facts.name = found->name;
        return facts;
    };
}

} // namespace th::cli
