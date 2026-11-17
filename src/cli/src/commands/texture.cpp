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
constexpr Option kTexturePictureOptions[] = {
    {.name = "picture",
     .kind = Kind::File,
     .placeholder = "<file>",
     .required = true,
     .meaning = "the picture: a PNG, a TGA or a DDS file, of any size"},
    kPictureOut,
    kJsonOption,
};
constexpr Option kTextureFromOptions[] = {
    {.name = "from",
     .kind = Kind::Text,
     .placeholder = "<pack|chunk>",
     .required = true,
     .meaning = "another texture of the game: a pack of an installation and the chunk of the texture in it"},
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
     .usage = "thcli texture <pack> <chunk> --picture <file> --out <copy> [--json]",
     .description = "the picture of the texture replaced in a copy of the pack: the picture scaled to the size the "
                    "record holds, its levels made anew by halving and encoded into the stored format (BGR, BGRA, "
                    "DXT1, DXT3, DXT5); a picture of that format and size with as many levels is copied level by "
                    "level; the channels go as they are given, so a normal map of the game keeps x in alpha and y "
                    "in green; a cube map, an interface picture and --out inside the game are refused",
     .arguments = kTextureArguments,
     .options = kTexturePictureOptions,
     .writes = true},
    {.id = "texture.from",
     .usage = "thcli texture <pack> <chunk> --from <pack|chunk> --out <copy> [--json]",
     .description = "the same with another texture of the game as the picture, read as installed",
     .arguments = kTextureArguments,
     .options = kTextureFromOptions,
     .writes = true},
};

} // namespace

const Description kTextureDescription{.summary = "texture: size, mips, faces, colour key; its picture replaced",
                                      .forms = kTextureForms};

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
    if (args.fits("texture.picture")) {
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
    addTextureEdit(doc, edit);
    doc.set("normalMapOf", textsJson(readBack.normalMapOf));
    json::Value written = json::Value::array();
    written.push(writtenFile(out));
    doc.set("written", std::move(written));
    json::Value back = json::Value::object();
    back.set("width", readBack.texture.width);
    back.set("height", readBack.texture.height);
    back.set("format", image::pixelFormatName(readBack.texture.format));
    back.set("mips", readBack.texture.mipCount());
    doc.set("readBack", std::move(back));
    return doc;
}

/// thcli texture <pack> <chunk> --picture <file> | --from <pack>|<chunk> --out
/// <copy>: the levels of the texture made from the picture through a session
/// of one request; the copy is read back.
int replaceTexture(const Args& args)
{
    const std::filesystem::path path = std::filesystem::absolute(file::fromUtf8(args.positional[0]));
    const std::filesystem::path gameRoot = installationOf(path);
    const std::filesystem::path out = file::fromUtf8(args.get("out"));
    if (Status checked = checkCopyPath(out, gameRoot, path); !checked) {
        return fail(checked.error().message);
    }
    Result<lab::TexturePicture> picture = pictureOf(args);
    Result<lab::EditSession> session =
        picture ? copySession(path, gameRoot) : Result<lab::EditSession>(picture.error());
    if (!session) {
        return fail(session.error().message);
    }
    lab::EditRequest request;
    request.kind = lab::EditRequest::Kind::Texture;
    request.locator = lab::EditLocator::record(args.positional[1]);
    request.picture = std::make_shared<const lab::TexturePicture>(std::move(*picture));
    Result<lab::SessionEdit> edit = session->apply(request);
    if (!edit) {
        return fail(edit.error().message);
    }
    if (Status status = file::writeAll(out, session->bytes()); !status) {
        return fail(status.error().message);
    }
    const Result<TextureReadBack> readBack = readBackTexture(out, args.positional[1]);
    if (!readBack) {
        return fail(readBack.error().message);
    }
    if (args.has("json")) {
        printJson(replacedJson(path, *edit, out, *readBack));
        return 0;
    }
    line("pack       : {}", file::toUtf8(path));
    printTextureEdit(*edit);
    if (!readBack->normalMapOf.empty()) {
        line("normal map : read so by {} (x in alpha, y in green)", joined(readBack->normalMapOf));
    }
    line("written    : {}", file::toUtf8(out));
    line("read back  : {} x {} {}, {} levels", readBack->texture.width, readBack->texture.height,
         image::pixelFormatName(readBack->texture.format), readBack->texture.mipCount());
    return 0;
}

} // namespace

int runTexture(const Args& args)
{
    if (args.fits("texture.picture") || args.fits("texture.from")) {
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
