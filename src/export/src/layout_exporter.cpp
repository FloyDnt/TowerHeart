#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/layout_exporter.hpp>
#include <th/lab/schema.hpp>

#include <string>
#include <vector>

namespace th::exporter {

namespace {

/// The base pack the patch pack borrows its pictures from.
constexpr std::string_view kBasePack = "Interface.prp";
constexpr std::string_view kPatchPack = "Interface Patch.prp";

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
std::string jsonKey(const ui::Control& control, std::string_view path, u32 id)
{
    const std::string full = lab::joinPath(path, id);
    const std::string_view named = lab::fieldName(control.flag, full, lab::Scope::Pack);
    return named.empty() ? "f" + std::to_string(id) : std::string(named);
}

/// Whether the schema reads the field as a float; a four byte number is
/// otherwise written as the integer it also is.
bool isFloatField(const ui::Control& control, std::string_view path, u32 id)
{
    const lab::FieldEntry* entry = lab::fieldEntry(control.flag, lab::joinPath(path, id), lab::Scope::Pack);
    return entry != nullptr && entry->type == lab::FieldType::Float32;
}

json::Value referenceJson(const ui::Control& control, u32 fieldId, const ui::Reference& reference,
                          const LayoutResolver& resolver)
{
    const ResolvedReference resolved = resolveReference(control, fieldId, reference, resolver);
    json::Value out = json::Value::object();
    out.set("kind", referenceKindName(resolved.kind));
    if (reference.hasChunk && resolved.kind != ui::ReferenceKind::Text) {
        out.set("chunk", reference.chunk);
    }
    if (resolved.kind == ui::ReferenceKind::Text) {
        out.set(resolved.isKey ? "key" : "literal", reference.chunk);
        if (!resolved.text.empty()) {
            out.set("text", resolved.text);
        }
    } else if (reference.hasName) {
        out.set("name", reference.name);
    }
    if (resolved.kind != ui::ReferenceKind::Text || resolved.isKey) {
        out.set("resolved", resolved.resolved);
    }
    if (resolved.resolved && !resolved.target.empty()) {
        out.set("target", resolved.target);
    }
    if (resolved.kind == ui::ReferenceKind::Picture) {
        out.set("drawn", ui::pictureDrawnWord(control, fieldId));
    }
    return out;
}

json::Value rectJson(i32 left, i32 top, const ui::ControlPlace& place)
{
    json::Value out = json::Value::object();
    out.set("left", left);
    out.set("top", top);
    out.set("width", place.across.size);
    out.set("height", place.down.size);
    return out;
}

json::Value fieldJson(const ui::Control& control, const ui::Field& field, const LayoutResolver& resolver)
{
    switch (field.kind) {
    case ui::Field::Kind::Number:
        if (isFloatField(control, "", field.id)) {
            return json::Value(static_cast<double>(field.asFloat));
        }
        return json::Value(field.asInt);
    case ui::Field::Kind::Byte: return json::Value(static_cast<int>(field.byte));
    case ui::Field::Kind::Vec3: {
        json::Value out = json::Value::array();
        out.push(static_cast<double>(field.vec3.x));
        out.push(static_cast<double>(field.vec3.y));
        out.push(static_cast<double>(field.vec3.z));
        return out;
    }
    case ui::Field::Kind::Text: return json::Value(field.text);
    case ui::Field::Kind::Reference: return referenceJson(control, field.id, field.reference, resolver);
    case ui::Field::Kind::Children:
    case ui::Field::Kind::List:
    case ui::Field::Kind::Raw: break;
    }
    json::Value out = json::Value::object();
    out.set("bytes", static_cast<unsigned long long>(field.size));
    return out;
}

json::Value controlJson(const ui::Layout& layout, const ui::Control& control, const LayoutResolver& resolver,
                        const ui::ControlPlace* parent)
{
    const ui::ControlPlace place = ui::placeControl(control, parent);
    json::Value out = json::Value::object();
    out.set("walk", ui::layoutWalk(layout, control));
    out.set("class", ui::controlKindName(control.kind));
    out.set("flag",
            str::format("({},{},{},{})", static_cast<unsigned>(control.flag[0]), static_cast<unsigned>(control.flag[1]),
                        static_cast<unsigned>(control.flag[2]), static_cast<unsigned>(control.flag[3])));
    out.set("name", control.name);
    out.set("left", control.left);
    out.set("top", control.top);
    out.set("width", control.width);
    out.set("height", control.height);
    // where the game puts it at 1920 x 1080 by its alignment fields, inside its
    // parent and on the screen; the pixel fields above are what an editor saved
    out.set("place", rectJson(place.across.start, place.down.start, place));
    out.set("screen", rectJson(place.screenLeft, place.screenTop, place));
    out.set("visible", control.visible);
    out.set("serial", control.serial);
    if (control.parentField != 0) {
        out.set("parentField", static_cast<unsigned>(control.parentField));
    }
    json::Value fields = json::Value::object();
    for (const ui::Field& field : control.fields) {
        if (field.kind == ui::Field::Kind::Children) {
            continue;
        }
        if (field.kind == ui::Field::Kind::List) {
            // the text style block: its entries named by their path, 52/20 and so on
            json::Value block = json::Value::object();
            const std::string path = std::to_string(field.id);
            for (const ui::Field& entry : field.entries) {
                json::Value value;
                switch (entry.kind) {
                case ui::Field::Kind::Number:
                    value = isFloatField(control, path, entry.id) ? json::Value(static_cast<double>(entry.asFloat))
                                                                  : json::Value(entry.asInt);
                    break;
                case ui::Field::Kind::Byte: value = json::Value(static_cast<int>(entry.byte)); break;
                case ui::Field::Kind::Text: value = json::Value(entry.text); break;
                default: value = json::Value(static_cast<unsigned long long>(entry.size)); break;
                }
                block.set(jsonKey(control, path, entry.id), std::move(value));
            }
            fields.set(jsonKey(control, "", field.id), std::move(block));
            continue;
        }
        fields.set(jsonKey(control, "", field.id), fieldJson(control, field, resolver));
    }
    out.set("fields", std::move(fields));
    json::Value children = json::Value::array();
    for (const ui::Control& child : control.children) {
        children.push(controlJson(layout, child, resolver, &place));
    }
    out.set("children", std::move(children));
    return out;
}

} // namespace

ResolvedReference resolveReference(const ui::Control& control, u32 fieldId, const ui::Reference& reference,
                                   const LayoutResolver& resolver)
{
    ResolvedReference out;
    out.kind = ui::referenceKind(control.kind, fieldId);
    switch (out.kind) {
    case ui::ReferenceKind::Text:
        out.isKey = reference.hasChunk && ui::isTextKey(reference.chunk);
        if (!out.isKey) {
            out.resolved = true; // a literal is its own text
            out.text = reference.chunk;
            return out;
        }
        if (resolver.strings != nullptr) {
            if (const text::StringRow* row = resolver.strings->find(reference.chunk)) {
                out.resolved = true;
                out.text = resolver.strings->text(reference.chunk);
                out.target = row->scene + "/" + row->id;
            }
        }
        return out;
    case ui::ReferenceKind::Font: {
        // the three TrueType fonts of Language/ENGLISH, by stem
        const std::string_view name = reference.hasName ? reference.name : reference.chunk;
        for (const char* font : {"Overlord.TTF", "Subtitle.ttf", "Title.TTF"}) {
            const std::string_view stem = std::string_view(font).substr(0, std::string_view(font).find('.'));
            if (str::iequals(stem, name)) {
                out.resolved = true;
                out.target = std::string("Language/ENGLISH/") + font;
                return out;
            }
        }
        return out;
    }
    case ui::ReferenceKind::Picture:
        if (resolver.pictures != nullptr) {
            if (const std::optional<ui::PictureIndex::Hit> hit = resolver.pictures->resolve(reference)) {
                out.resolved = true;
                out.target = file::toUtf8(hit->pack->path().filename()) + "|" + hit->record->chunk;
                return out;
            }
        }
        [[fallthrough]];
    case ui::ReferenceKind::Model:
    case ui::ReferenceKind::Animation:
    case ui::ReferenceKind::Effect:
    case ui::ReferenceKind::Unknown:
        if (resolver.chunks != nullptr && reference.hasChunk) {
            if (const std::filesystem::path* found = resolver.chunks->file(reference.chunk)) {
                out.resolved = true;
                out.target = relativeTo(*found, resolver.gameRoot) + "|" + reference.chunk;
            }
        }
        return out;
    }
    return out;
}

json::Value layoutJson(const ui::Layout& layout, const LayoutResolver& resolver)
{
    json::Value out = json::Value::object();
    out.set("chunk", layout.chunk);
    out.set("name", layout.name);
    out.set("globalId", static_cast<unsigned>(layout.globalId));
    if (!layout.walk.empty()) {
        out.set("walk", layout.walk);
    }
    out.set("designWidth", ui::kDesignWidth);
    out.set("designHeight", ui::kDesignHeight);
    out.set("controls", static_cast<unsigned long long>(layout.controlCount()));
    out.set("depth", static_cast<unsigned long long>(layout.depth()));
    json::Value roots = json::Value::array();
    for (const ui::Control& root : layout.roots) {
        roots.push(controlJson(layout, root, resolver, nullptr));
    }
    out.set("roots", std::move(roots));
    return out;
}

Result<ExportOutput> LayoutExporter::run(const AssetRef& asset, const ExportTarget& target,
                                         const ExportOptions& options, const ExportContext& context,
                                         const ProgressCallback& progress, const CancelToken& cancel)
{
    const std::filesystem::path source = context.resolve(asset);
    progress({0.1f, "reading the pack"});
    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(source);
    if (!pack) {
        return pack.error();
    }
    const ui::LayoutLoader loader(**pack);
    const container::AssetRecord* record = nullptr;
    for (const container::AssetRecord& candidate : loader.layouts()) {
        if (candidate.chunk == asset.chunk) {
            record = &candidate;
            break;
        }
    }
    if (record == nullptr) {
        return Error("no window layout " + asset.chunk + " in " + file::toUtf8(source.filename()));
    }
    Result<ui::Layout> layout = loader.load(*record);
    if (!layout) {
        return layout.error();
    }
    if (cancel.cancelled()) {
        return Error("cancelled");
    }

    // the pictures: the pack itself, and the base pack when this is the patch,
    // whose controls name records of the base by chunk
    progress({0.4f, "resolving the references"});
    ui::PictureIndex pictures(**pack);
    std::shared_ptr<const container::Pack> base;
    if (str::iequals(file::toUtf8(source.filename()), kPatchPack)) {
        const std::filesystem::path basePath = source.parent_path() / std::filesystem::path(kBasePack);
        if (Result<std::shared_ptr<const container::Pack>> opened = context.openPack(basePath)) {
            base = *opened;
            pictures.add(*base);
        }
    }
    LayoutResolver resolver;
    resolver.pictures = &pictures;
    resolver.chunks = context.chunkIndex();
    resolver.gameRoot = context.gameRoot;
    std::shared_ptr<const text::LocalizationIndex> strings;
    bool needsText = false;
    ui::forEachControl(*layout, [&needsText](const ui::Control& control, size_t) {
        const ui::Reference* text = control.text();
        if (text != nullptr && text->hasChunk && ui::isTextKey(text->chunk)) {
            needsText = true;
        }
    });
    ExportOutput output;
    if (needsText && !context.gameRoot.empty()) {
        if (Result<std::shared_ptr<const text::LocalizationIndex>> index = context.localizationIndex()) {
            strings = *index;
            resolver.strings = strings.get();
        } else {
            output.warnings.push_back("the text keys stay keys: " + index.error().message);
        }
    }

    progress({0.8f, "writing the json"});
    const std::string text = json::stringify(layoutJson(*layout, resolver)) + "\n";
    const std::filesystem::path out = target.file("json");
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return output;
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status.error();
    }
    const ByteSpan bytes = asBytes(text);
    if (const Status status = file::writeAll(out, bytes); !status) {
        return status.error();
    }
    output.written.push_back(out);
    output.bytes += bytes.size();
    progress({1.0f, "done"});
    return output;
}

} // namespace th::exporter
