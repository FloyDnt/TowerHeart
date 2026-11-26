#include "commands.hpp"

#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/slot_edit.hpp>

#include <filesystem>

namespace th::cli {

namespace {

constexpr Argument kMaterialArguments[] = {
    {.name = "pack", .kind = Kind::File, .meaning = "the resource pack"},
    {.name = "chunk", .meaning = "the chunk of the material record"},
};
constexpr Option kMaterialOptions[] = {kJsonOption};
constexpr Option kMaterialSlotOptions[] = {
    {.name = "slot",
     .kind = Kind::Text,
     .placeholder = "<field|role>",
     .required = true,
     .meaning = "the slot: its field (30) or its role (colour, normal, mask, specular, reflection)"},
    {.name = "texture",
     .kind = Kind::FileChunk,
     .placeholder = "<chunk|pack|chunk>",
     .required = true,
     .meaning = "a texture of the pack by its chunk, or of a system pack (Resources/System.psp, System Content1, "
                "System Content2) as <path below the game root>|<chunk>"},
    {.name = "out",
     .kind = Kind::OutFile,
     .placeholder = "<copy>",
     .required = true,
     .meaning = "the copy of the pack with the slot set; refused inside the game and on the pack itself"},
    kJsonOption,
};
constexpr Form kMaterialForms[] = {
    {.id = "material",
     .usage = "thcli material <pack> <chunk> [--json]",
     .description = "material: its class and the slots of the class, each with the texture it names and whether the "
                    "pack holds it",
     .arguments = kMaterialArguments,
     .options = kMaterialOptions},
    {.id = "material.slot",
     .usage = "thcli material <pack> <chunk> --slot <field|role> --texture <chunk|pack|chunk> --out <copy> [--json]",
     .description = "a slot of the material set to a texture by its chunk and its name in a copy of the pack: a "
                    "texture of the pack, or of a system pack, which the game holds on every map; a cube map only in "
                    "a reflection",
     .arguments = kMaterialArguments,
     .options = kMaterialSlotOptions,
     .writes = true},
};

/// One slot of the class as the material holds it.
struct SlotRow
{
    lab::MaterialSlot slot;
    std::string chunk;
    std::string name;
    bool inPack = false;
};

Result<std::vector<SlotRow>> slotRows(const container::Pack& pack, const std::string& chunk, u8& shaderClass)
{
    const geometry::GeometryLoader loader(pack, nullptr, geometry::DanglingReference::LeaveEmpty);
    Result<geometry::Material> material = loader.loadMaterial(chunk);
    if (!material) {
        return material.error();
    }
    shaderClass = material->shaderClass;
    std::vector<SlotRow> out;
    for (const lab::MaterialSlot& slot : lab::slotsOfClass(material->shaderClass)) {
        SlotRow row{slot, {}, {}, false};
        if (const geometry::TextureSlot* stored = material->slot(slot.field)) {
            row.chunk = stored->chunk;
            row.name = stored->name;
            row.inPack = pack.findRecord(stored->chunk) != nullptr;
        }
        out.push_back(std::move(row));
    }
    return out;
}

int showMaterial(const Args& args)
{
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }
    u8 shaderClass = 0;
    Result<std::vector<SlotRow>> rows = slotRows(*pack, args.positional[1], shaderClass);
    if (!rows) {
        return fail(rows.error().message);
    }
    const geometry::MaterialClass* cls = geometry::materialClass(shaderClass);
    const std::string className = cls ? std::string(cls->name) : std::string("unknown");
    if (args.has("json")) {
        json::Value doc = json::Value::object();
        doc.set("pack", file::toUtf8(path));
        doc.set("chunk", args.positional[1]);
        doc.set("class", static_cast<int>(shaderClass));
        doc.set("type", className);
        json::Value slots = json::Value::array();
        for (const SlotRow& row : *rows) {
            json::Value item = json::Value::object();
            item.set("field", row.slot.field);
            item.set("role", row.slot.role);
            item.set("chunk", row.chunk);
            item.set("name", row.name);
            item.set("inPack", row.inPack);
            slots.push(std::move(item));
        }
        doc.set("slots", std::move(slots));
        printJson(doc);
        return 0;
    }
    line("material   : {}  (class {}, {})", args.positional[1], static_cast<int>(shaderClass), className);
    for (const SlotRow& row : *rows) {
        line("slot {}    : {}", row.slot.field, row.slot.role);
        line("  texture  : {}",
             row.chunk.empty() ? std::string("empty")
                               : str::format("{} {}{}", row.chunk, row.name, row.inPack ? "" : "  (not in the pack)"));
    }
    return 0;
}

/// The pack of --texture as a path below the game root, the way a recipe keeps
/// it: one given by its full path inside the installation is spelled from it.
std::string packBelowRoot(const std::string& pack, const std::filesystem::path& gameRoot)
{
    const std::filesystem::path path = file::fromUtf8(pack);
    std::error_code error;
    const std::filesystem::path relative =
        path.is_absolute() && file::liesUnder(path, gameRoot) ? std::filesystem::relative(path, gameRoot, error) : path;
    return error || relative.empty() ? pack : file::toUtf8(relative);
}

/// The slot request of the line: a texture of the pack, or of a system pack
/// whose name is read from the installation.
Result<lab::EditRequest> slotRequestOf(const Args& args, const std::filesystem::path& gameRoot)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Slot;
    request.locator = lab::EditLocator::record(args.positional[1]);
    request.field = args.get("slot");
    const std::string texture = args.get("texture");
    const size_t bar = texture.rfind('|');
    if (bar == std::string::npos) {
        request.slotTexture.chunk = texture;
        return request;
    }
    request.slotTexture.chunk = texture.substr(bar + 1);
    if (gameRoot.empty()) {
        return Error("the pack lies in no installation, so the system pack of --texture is not found");
    }
    request.slotTexture.pack = packBelowRoot(texture.substr(0, bar), gameRoot);
    if (Status status = lab::loadSlotTexture(request, gameRoot); !status) {
        return status.error();
    }
    return request;
}

int setSlot(const Args& args)
{
    const std::filesystem::path path = std::filesystem::absolute(file::fromUtf8(args.positional[0]));
    const std::filesystem::path gameRoot = installationOf(path);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (Status checked = checkCopyPath(out, gameRoot, path); !checked) {
        return fail(checked.error().message);
    }
    Result<lab::EditRequest> request = slotRequestOf(args, gameRoot);
    Result<lab::EditSession> session =
        request ? copySession(path, gameRoot) : Result<lab::EditSession>(request.error());
    Result<lab::SessionEdit> edit = session ? session->apply(*request) : Result<lab::SessionEdit>(session.error());
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    if (args.has("json")) {
        json::Value doc = json::Value::object();
        doc.set("pack", file::toUtf8(path));
        doc.set("material", args.positional[1]);
        doc.set("slot", edit->fieldName);
        doc.set("edit", lab::recipeEditJson(*edit));
        addFieldEdit(doc, edit->result);
        json::Value written = json::Value::array();
        written.push(writtenFile(out));
        doc.set("written", std::move(written));
        printJson(doc);
        return 0;
    }
    line("pack       : {}", file::toUtf8(path));
    line("material   : {} ({})", edit->subject, args.positional[1]);
    line("slot       : {} {}", edit->request.field, edit->fieldName);
    printFieldEdit(edit->result);
    line("written    : {}", file::toUtf8(out));
    return 0;
}

} // namespace

const Description kMaterialDescription{.summary = "material: its slots; a slot set to a texture",
                                       .forms = kMaterialForms};

int runMaterial(const Args& args)
{
    if (args.fits("material.slot")) {
        return setSlot(args);
    }
    return showMaterial(args);
}

} // namespace th::cli
