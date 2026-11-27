#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
#include <th/lab/edit_session.hpp>
#include <th/lab/texture_edit.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>

namespace th::cli {

namespace {

constexpr Argument kTextureArguments[] = {
    {.name = "pack", .kind = Kind::File, .meaning = "the resource pack"},
    {.name = "chunk", .meaning = "the chunk of the texture record"},
};
constexpr Argument kTextureTgaArguments[] = {
    {.name = "pack", .kind = Kind::File, .meaning = "the resource pack"},
    {.name = "chunk", .meaning = "the chunk of the texture record"},
    {.name = "out.tga",
     .kind = Kind::OutFile,
     .meaning = "the face and mip of --face and --mip written as a TGA picture"},
};
constexpr Option kTextureOptions[] = {kJsonOption};
constexpr Option kTextureTgaOptions[] = {
    {.name = "face", .kind = Kind::Number, .placeholder = "N", .meaning = "cube map face to write, 0 unless given"},
    {.name = "mip", .kind = Kind::Number, .placeholder = "N", .meaning = "mip level to write, 0 unless given"},
    kJsonOption,
};
constexpr Option kPictureOut{.name = "out",
                             .kind = Kind::OutFile,
                             .placeholder = "<copy>",
                             .required = true,
                             .meaning = "the copy of the pack with the new picture; refused inside the game and on "
                                        "the pack itself"};
constexpr std::string_view kFormatWords[] = {"dxt1", "dxt3", "dxt5", "bgr", "bgra"};
constexpr std::string_view kLevelWords[] = {"whole", "top"};
constexpr Option kPictureSize{.name = "picture-size",
                              .meaning = "the record takes the size of the picture: both sides powers of two from 8 "
                                         "to 2048, one at most 8 times the other"};
constexpr Option kFormat{.name = "format",
                         .kind = Kind::Choice,
                         .placeholder = "<format>",
                         .choices = kFormatWords,
                         .meaning = "the record takes that format, where the game holds it for the use of the texture"};
constexpr Option kLevels{.name = "levels",
                         .kind = Kind::Choice,
                         .placeholder = "<whole|top>",
                         .choices = kLevelWords,
                         .meaning = "the record holds the whole chain, or its top level alone where the game holds "
                                    "such a texture"};
constexpr Option kTurnNormal{.name = "turn-normal",
                             .meaning = "the picture is a normal map of the blue kind (x in red, y in green), turned "
                                        "into the layout of the game: x in alpha, y in green"};
constexpr Option kPictureFile{.name = "picture",
                              .kind = Kind::File,
                              .placeholder = "<file>",
                              .required = true,
                              .meaning = "the picture: a PNG, a TGA or a DDS file, of any size"};
constexpr Option kFromTexture{.name = "from",
                              .kind = Kind::FileChunk,
                              .placeholder = "<pack|chunk>",
                              .required = true,
                              .meaning = "another texture of the game: a pack of an installation and the chunk of "
                                         "the texture in it"};
constexpr Option kTexturePictureOptions[] = {kPictureFile, kPictureSize, kFormat,    kLevels,
                                             kTurnNormal,  kPictureOut,  kJsonOption};
constexpr Option kTextureFromOptions[] = {kFromTexture, kPictureSize, kFormat,    kLevels,
                                          kTurnNormal,  kPictureOut,  kJsonOption};
constexpr Option kTextureFacesOptions[] = {
    {.name = "cube-face",
     .kind = Kind::File,
     .placeholder = "<file>",
     .required = true,
     .repeatable = true,
     .meaning = "one face of the cube map, six of them in the order +X, -X, +Y, -Y, +Z, -Z"},
    kPictureOut,
    kJsonOption,
};
constexpr Option kTextureAddOptions[] = {
    {.name = "add",
     .kind = Kind::Text,
     .placeholder = "<name>",
     .required = true,
     .meaning = "the name of the texture added, plain ASCII"},
    {.name = "chunk",
     .kind = Kind::Text,
     .placeholder = "<chunk>",
     .meaning = "the chunk of the texture added; the next index of the namespace of <chunk> unless given"},
    {.name = "picture",
     .kind = Kind::File,
     .placeholder = "<file>",
     .group = "source",
     .meaning = "its picture: a PNG, a TGA or a DDS file"},
    {.name = "from",
     .kind = Kind::FileChunk,
     .placeholder = "<pack|chunk>",
     .group = "source",
     .meaning = "its picture: another texture of the game"},
    kPictureSize,
    kFormat,
    kLevels,
    kTurnNormal,
    kPictureOut,
    kJsonOption,
};
constexpr Form kTextureForms[] = {
    {.id = "texture",
     .usage = "thcli texture <pack> <chunk> [--json]",
     .description = "texture: size, mips, faces, colour key",
     .arguments = kTextureArguments,
     .options = kTextureOptions},
    {.id = "texture.tga",
     .usage = "thcli texture <pack> <chunk> <out.tga> [--face N] [--mip N] [--json]",
     .description = "the same, and one face and mip written as a TGA picture",
     .arguments = kTextureTgaArguments,
     .options = kTextureTgaOptions,
     .writes = true},
    {.id = "texture.picture",
     .usage =
         "thcli texture <pack> <chunk> --picture <file> [--picture-size] [--format <format>] [--levels <whole|top>] "
         "[--turn-normal] --out <copy> [--json]",
     .description = "the picture of a texture, a cube map (a DDS file with six faces) or an interface picture "
                    "replaced in a copy of the pack. The record keeps its size, format and levels unless asked: the "
                    "picture is scaled to the stored size, its levels made anew by halving and encoded into the "
                    "stored format; a picture of that format and size with as many levels is copied level by level. "
                    "A texture takes the size of the picture, another format or the whole chain or its top level "
                    "alone where the game holds such a texture for its use; a normal map of the blue kind is turned "
                    "when asked and named when not; --out inside the game is refused",
     .arguments = kTextureArguments,
     .options = kTexturePictureOptions,
     .writes = true},
    {.id = "texture.from",
     .usage = "thcli texture <pack> <chunk> --from <pack|chunk> [--picture-size] [--format <format>] [--levels "
              "<whole|top>] [--turn-normal] --out <copy> [--json]",
     .description = "the same with another texture of the game as the picture, read as installed",
     .arguments = kTextureArguments,
     .options = kTextureFromOptions,
     .writes = true},
    {.id = "texture.faces",
     .usage = "thcli texture <pack> <chunk> --cube-face <file> (six times) --out <copy> [--json]",
     .description = "the six faces of a cube map replaced, +X, -X, +Y, -Y, +Z, -Z, each scaled to the stored size, "
                    "halved and encoded into the stored format",
     .arguments = kTextureArguments,
     .options = kTextureFacesOptions,
     .writes = true},
    {.id = "texture.add",
     .usage = "thcli texture <pack> <chunk> --add <name> [--chunk <chunk>] (--picture <file> | --from <pack|chunk>) "
              "[--picture-size] [--format <format>] [--levels <whole|top>] [--turn-normal] --out <copy> [--json]",
     .description = "a texture added to a copy of the pack as a copy of the texture <chunk> under a chunk and a name "
                    "of its own, then given its picture as --picture would; a slot of a material names it by "
                    "thcli material",
     .arguments = kTextureArguments,
     .options = kTextureAddOptions,
     .writes = true},
};

} // namespace

const Description kTextureDescription{
    .summary = "texture: size, mips, faces, colour key; its picture replaced, a texture added", .forms = kTextureForms};

namespace {

/// The size, format, faces, mips and colour key of the texture as one JSON object.
json::Value textureJson(const std::filesystem::path& path, const std::string& chunk, const image::Image& texture,
                        bool hasColourKey)
{
    json::Value out = json::Value::object();
    out.set("pack", file::toUtf8(path));
    out.set("chunk", chunk);
    out.set("name", texture.name);
    out.set("width", texture.width);
    out.set("height", texture.height);
    out.set("format", image::pixelFormatName(texture.format));
    out.set("source", image::sourceFormatName(texture.source));
    out.set("faces", texture.faces());
    out.set("mips", texture.mipCount());
    out.set("cubeMap", texture.cubeMap);
    out.set("colourKeyed", hasColourKey);
    return out;
}

/// Prints the size, format, mips, faces and colour key of the texture as text.
void printTextureText(const std::string& chunk, const image::Image& texture, bool hasColourKey)
{
    line("texture    : {}  ({})", texture.name, chunk);
    line("size       : {} x {}", texture.width, texture.height);
    line("stored as  : {}  (source {})", image::pixelFormatName(texture.format),
         image::sourceFormatName(texture.source));
    line("mips       : {}", texture.mipCount());
    line("faces      : {}{}", texture.faces(), texture.cubeMap ? "  (cube map)" : "");
    line("colour key : {}", hasColourKey ? "yes" : "no");
}

/// Writes the face and mip of --face and --mip into the TGA file the third positional names and adds it to
/// `written`; returns the exit code of the command.
int writeTextureLevel(const Args& args, const image::Image& texture, json::Value& written)
{
    const u32 face = static_cast<u32>(args.getInt("face", 0));
    const u32 mip = static_cast<u32>(args.getInt("mip", 0));
    const image::MipLevel* level = texture.level(face, mip);
    if (level == nullptr) {
        return fail("no such face/mip: face " + std::to_string(face) + " mip " + std::to_string(mip));
    }
    Result<Bytes> rgba = image::toRgba8(texture, face, mip);
    if (!rgba) {
        return fail(rgba.error().message);
    }
    const std::filesystem::path out = file::fromUtf8(args.positional[2]);
    if (const Status status = writeTga(out, level->width, level->height, *rgba); !status) {
        return fail(status.error().message);
    }
    json::Value item = writtenFile(out);
    item.set("face", face);
    item.set("mip", mip);
    item.set("width", level->width);
    item.set("height", level->height);
    written.push(std::move(item));
    if (!args.has("json")) {
        line("wrote      : {} x {}  ->  {}", level->width, level->height, file::toUtf8(out));
    }
    return 0;
}

std::string joined(const std::vector<std::string>& names)
{
    std::string out;
    for (const std::string& name : names) {
        out += (out.empty() ? "" : ", ") + name;
    }
    return out;
}

/// The picture of --picture, or the texture of --from read from its pack.
Result<lab::TexturePicture> pictureOf(const Args& args)
{
    if (args.has("picture")) {
        return lab::readPictureFile(file::fromUtf8(args.get("picture")), args.get("picture"));
    }
    const std::string from = args.get("from");
    const size_t bar = from.rfind('|');
    if (bar == std::string::npos || bar == 0 || bar + 1 == from.size()) {
        return Error(str::format("--from {} names no texture: <pack>|<chunk>", from));
    }
    const std::filesystem::path pack = std::filesystem::absolute(file::fromUtf8(from.substr(0, bar)));
    const std::filesystem::path root = installationOf(pack);
    if (root.empty()) {
        return Error(str::format("the pack of --from, {}, lies in no installation", file::toUtf8(pack)));
    }
    std::string relative = file::toUtf8(pack.lexically_relative(root));
    std::replace(relative.begin(), relative.end(), '\\', '/');
    return lab::readGameTexture(root, relative, from.substr(bar + 1));
}

/// The form the options ask.
Result<lab::TextureForm> formOf(const Args& args)
{
    lab::TextureForm form;
    std::vector<std::string> words;
    if (args.has("picture-size")) {
        words.emplace_back("size=picture");
    }
    if (args.has("format")) {
        words.push_back("format=" + args.get("format"));
    }
    if (args.has("levels")) {
        words.push_back("levels=" + args.get("levels"));
    }
    if (args.has("turn-normal")) {
        words.emplace_back("normal=turn");
    }
    for (const std::string& word : words) {
        if (Status status = lab::addFormWord(form, word); !status) {
            return status.error();
        }
    }
    return form;
}

/// The texture request of the line for the record `chunk`: its picture, or its
/// six faces, and the form asked.
Result<lab::EditRequest> textureRequestOf(const Args& args, const std::string& chunk)
{
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.locator = lab::EditLocator::record(chunk);
    if (args.fits("texture.faces")) {
        for (const std::string& path : args.getAll("cube-face")) {
            Result<lab::TexturePicture> face = lab::readPictureFile(file::fromUtf8(path), path);
            if (!face) {
                return face.error();
            }
            request.faces.push_back(std::make_shared<const lab::TexturePicture>(std::move(*face)));
        }
        return request;
    }
    Result<lab::TextureForm> form = formOf(args);
    Result<lab::TexturePicture> picture = form ? pictureOf(args) : Result<lab::TexturePicture>(form.error());
    if (!picture) {
        return picture.error();
    }
    request.form = *form;
    request.picture = std::make_shared<const lab::TexturePicture>(std::move(*picture));
    return request;
}

/// What the copy holds now: the texture read back from it, and the materials
/// of the pack that read it as a normal map.
struct TextureReadBack
{
    image::Image texture;
    std::vector<std::string> normalMapOf;
};

Result<TextureReadBack> readBackTexture(const std::filesystem::path& out, const std::string& chunk)
{
    Result<container::Pack> pack = container::Pack::open(out);
    if (!pack) {
        return pack.error();
    }
    Result<image::Image> texture = image::TextureLoader(*pack).load(chunk);
    if (!texture) {
        return texture.error();
    }
    return TextureReadBack{std::move(*texture), lab::normalMapReaders(*pack, chunk)};
}

json::Value replacedJson(const std::filesystem::path& path, const lab::SessionEdit& edit,
                         const std::filesystem::path& out, const TextureReadBack& readBack)
{
    json::Value doc = json::Value::object();
    doc.set("pack", file::toUtf8(path));
    const lab::SessionEdit& picture = edit.isBatch() ? edit.parts.back() : edit;
    if (edit.isBatch()) {
        json::Value added = json::Value::object();
        added.set("chunk", edit.parts.front().request.newChunk);
        added.set("name", edit.parts.front().request.newName);
        added.set("copyOf", edit.parts.front().request.locator.chunk);
        doc.set("added", std::move(added));
    }
    addTextureEdit(doc, picture);
    doc.set("edit", lab::recipeEditJson(edit));
    doc.set("normalMapOf", textsJson(readBack.normalMapOf));
    json::Value written = json::Value::array();
    written.push(writtenFile(out));
    doc.set("written", std::move(written));
    json::Value back = json::Value::object();
    back.set("width", readBack.texture.width);
    back.set("height", readBack.texture.height);
    back.set("format", image::pixelFormatName(readBack.texture.format));
    back.set("mips", readBack.texture.mipCount());
    back.set("faces", readBack.texture.faces());
    doc.set("readBack", std::move(back));
    return doc;
}

void printReplaced(const std::filesystem::path& path, const lab::SessionEdit& edit, const std::filesystem::path& out,
                   const TextureReadBack& readBack)
{
    line("pack       : {}", file::toUtf8(path));
    if (edit.isBatch()) {
        const lab::EditRequest& copy = edit.parts.front().request;
        line("added      : {} {} (a copy of {}); the pack {} -> {} bytes", copy.newChunk, copy.newName,
             copy.locator.chunk, str::groupDigits(edit.result.oldSize), str::groupDigits(edit.result.newSize));
    }
    printTextureEdit(edit.isBatch() ? edit.parts.back() : edit);
    if (!readBack.normalMapOf.empty()) {
        line("normal map : read so by {} (x in alpha, y in green)", joined(readBack.normalMapOf));
    }
    line("written    : {}", file::toUtf8(out));
    line("read back  : {} x {} {}, {} levels{}", readBack.texture.width, readBack.texture.height,
         image::pixelFormatName(readBack.texture.format), readBack.texture.mipCount(),
         readBack.texture.cubeMap ? ", six faces" : "");
}

/// The edit of the line applied to the session: the request of the picture,
/// or for texture.add a batch of the copy and its picture; returns the edit
/// and the chunk to read back.
Result<std::pair<lab::SessionEdit, std::string>> applyLine(const Args& args, lab::EditSession& session)
{
    std::string chunk = args.positional[1];
    std::vector<lab::EditRequest> requests;
    if (args.fits("texture.add")) {
        Result<std::string> added =
            args.has("chunk") ? Result<std::string>(args.get("chunk")) : lab::nextChunkBeside(session.file(), chunk);
        if (!added) {
            return added.error();
        }
        lab::EditRequest copy;
        copy.kind = lab::EditRequest::Kind::Copy;
        copy.locator = lab::EditLocator::record(chunk);
        copy.newChunk = *added;
        copy.newName = args.get("add");
        requests.push_back(std::move(copy));
        chunk = *added;
    }
    Result<lab::EditRequest> picture = textureRequestOf(args, chunk);
    if (!picture) {
        return picture.error();
    }
    requests.push_back(std::move(*picture));
    Result<lab::SessionEdit> edit =
        requests.size() == 1 ? session.apply(requests.front())
                             : session.applyBatch(str::format("texture {} added", args.get("add")), requests);
    if (!edit) {
        return edit.error();
    }
    return std::make_pair(std::move(*edit), chunk);
}

/// thcli texture <pack> <chunk> --picture <file> | --from <pack>|<chunk> |
/// --cube-face <file> x6 [--add <name>] --out <copy>: the picture of the record
/// made through a session; the copy is read back.
int replaceTexture(const Args& args)
{
    const std::filesystem::path path = std::filesystem::absolute(file::fromUtf8(args.positional[0]));
    const std::filesystem::path gameRoot = installationOf(path);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (Status checked = checkCopyPath(out, gameRoot, path); !checked) {
        return fail(checked.error().message);
    }
    Result<lab::EditSession> session = copySession(path, gameRoot);
    Result<std::pair<lab::SessionEdit, std::string>> edit =
        session ? applyLine(args, *session) : Result<std::pair<lab::SessionEdit, std::string>>(session.error());
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    const Result<TextureReadBack> readBack = readBackTexture(out, edit->second);
    if (!readBack) {
        return fail(readBack.error().message);
    }
    if (args.has("json")) {
        printJson(replacedJson(path, edit->first, out, *readBack));
        return 0;
    }
    printReplaced(path, edit->first, out, *readBack);
    return 0;
}

} // namespace

int runTexture(const Args& args)
{
    if (args.fits("texture.picture") || args.fits("texture.from") || args.fits("texture.faces") ||
        args.fits("texture.add")) {
        return replaceTexture(args);
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const std::string& chunk = args.positional[1];
    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }

    const image::TextureLoader loader(*pack);
    Result<image::Image> texture = loader.load(chunk);
    if (!texture) {
        return fail(texture.error().message);
    }

    const container::AssetRecord* record = pack->findRecord(chunk);
    const bool hasColourKey = record && record->record.flag == image::recordClass::kInterfaceImageKeyed;
    if (!args.has("json")) {
        printTextureText(chunk, *texture, hasColourKey);
    }
    json::Value written = json::Value::array();
    if (args.fits("texture.tga")) {
        if (const int code = writeTextureLevel(args, *texture, written); code != 0) {
            return code;
        }
    }
    // the document goes out once the picture is written
    if (args.has("json")) {
        json::Value out = textureJson(path, chunk, *texture, hasColourKey);
        if (args.fits("texture.tga")) {
            out.set("written", std::move(written));
        }
        printJson(out);
    }
    return 0;
}

} // namespace th::cli
