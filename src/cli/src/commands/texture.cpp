#include "commands.hpp"

#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>

#include <filesystem>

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
};

} // namespace

const Description kTextureDescription{.summary = "texture: size, mips, faces, colour key", .forms = kTextureForms};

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

} // namespace

int runTexture(const Args& args)
{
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
