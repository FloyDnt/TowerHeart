#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/image_exporter.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
#include <th/image/png.hpp>

#include <array>
#include <filesystem>

namespace th::exporter {

namespace {

/// The three ways out, spelled the way ExportOptions::textureFormat takes them.
enum class PictureFormat
{
    Png,
    Tga,
    Dds
};

bool pictureFormatOf(std::string_view name, PictureFormat& format)
{
    if (name == "png") {
        format = PictureFormat::Png;
    } else if (name == "tga") {
        format = PictureFormat::Tga;
    } else if (name == "dds") {
        format = PictureFormat::Dds;
    } else {
        return false;
    }
    return true;
}

const char* extensionOf(PictureFormat format)
{
    switch (format) {
    case PictureFormat::Png: return "png";
    case PictureFormat::Tga: return "tga";
    case PictureFormat::Dds: return "dds";
    }
    return "png";
}

/// Writes one file of the output, minding the overwrite option: a file left in
/// place is a warning, not an error.
Status writeFile(const std::filesystem::path& out, ByteSpan data, const ExportOptions& options, ExportOutput& output)
{
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return {};
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status;
    }
    if (const Status status = file::writeAll(out, data); !status) {
        return status;
    }
    output.written.push_back(out);
    output.bytes += data.size();
    return {};
}

/// The picture a record or a loose file holds, decoded but not converted.
Result<image::Image> readPicture(const AssetRef& asset, const std::filesystem::path& source,
                                 const ExportContext& context)
{
    if (asset.chunk.empty()) {
        const Result<Bytes> data = file::readAll(source);
        if (!data) {
            return data.error();
        }
        const std::string name = asset.name.empty() ? file::toUtf8(source.filename()) : asset.name;
        return file::extension(source) == "tga" ? image::decodeTga(*data, name) : image::decodeDds(*data, name);
    }
    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(source);
    if (!pack) {
        return pack.error();
    }
    // every picture class sits in the main asset list, which is the list
    // findRecord knows; the namespace records carry no pixels
    const container::AssetRecord* record = (*pack)->findRecord(asset.chunk);
    if (record == nullptr) {
        return Error("no record " + asset.chunk + " in " + file::toUtf8(source));
    }
    return image::loadTexture(*record, (*pack)->bytes());
}

} // namespace

const char* cubeFaceSuffix(u32 face)
{
    static constexpr std::array<const char*, 6> kSuffixes{"posx", "negx", "posy", "negy", "posz", "negz"};
    return face < kSuffixes.size() ? kSuffixes[face] : "face";
}

bool ImageExporter::accepts(AssetKind kind) const
{
    return kind == AssetKind::Texture;
}

Result<ExportOutput> ImageExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                        const ExportContext& context, const ProgressCallback& progress,
                                        const CancelToken& cancel)
{
    PictureFormat format = PictureFormat::Png;
    if (!pictureFormatOf(str::toLower(options.textureFormat), format)) {
        return Error("unknown texture format: " + options.textureFormat);
    }
    const std::filesystem::path source = context.resolve(asset);
    ExportOutput output;
    if (format == PictureFormat::Dds) {
        // both options mean re-encoding a stored chain, which is the one thing
        // this format is here to avoid
        if (options.flipTextures) {
            output.warnings.push_back("the DDS keeps the stored rows: turning them over would mean recompressing");
        }
        if (options.textureMip > 0) {
            output.warnings.push_back("the DDS keeps the whole mip chain; the level option is for png and tga");
        }
    }

    progress({0.1f, "reading"});
    // a loose DDS asked for as DDS never gets taken apart: the file on disk is
    // already the answer, and copying it cannot lose a bit
    if (format == PictureFormat::Dds && asset.chunk.empty() && file::extension(source) == "dds") {
        const Result<Bytes> data = file::readAll(source);
        if (!data) {
            return data.error();
        }
        progress({0.8f, "writing"});
        if (const Status status = writeFile(target.file("dds"), ByteSpan(*data), options, output); !status) {
            return status.error();
        }
        return output;
    }

    const Result<image::Image> picture = readPicture(asset, source, context);
    if (!picture) {
        return picture.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }
    if (picture->levels.empty()) {
        return Error("the picture holds no level");
    }

    progress({0.6f, "writing"});
    if (format == PictureFormat::Dds) {
        const Result<Bytes> data = image::encodeDds(*picture);
        if (!data) {
            return data.error();
        }
        if (const Status status = writeFile(target.file("dds"), ByteSpan(*data), options, output); !status) {
            return status.error();
        }
        return output;
    }

    const u32 mips = picture->mipCount();
    if (options.textureMip >= mips) {
        return Error("no mip level " + std::to_string(options.textureMip) + ": the picture carries " +
                     std::to_string(mips));
    }
    // a cube map cannot go into one flat picture, so its faces go side by side
    // under the suffixes DDS orders them by
    for (u32 face = 0; face < picture->faces(); ++face) {
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }
        const image::MipLevel* level = picture->level(face, options.textureMip);
        if (level == nullptr) {
            return Error("face or mip level out of range");
        }
        Result<Bytes> rgba = image::toRgba8(*picture, face, options.textureMip);
        if (!rgba) {
            return rgba.error();
        }
        if (options.flipTextures) {
            image::flipRgba8(*rgba, level->width, level->height);
        }
        const Result<Bytes> data = format == PictureFormat::Png
                                       ? image::encodePng(level->width, level->height, ByteSpan(*rgba))
                                       : image::encodeTga(level->width, level->height, ByteSpan(*rgba));
        if (!data) {
            return data.error();
        }
        std::string name = target.baseName;
        if (picture->cubeMap) {
            name = file::safeFileName(name + "_" + cubeFaceSuffix(face));
        }
        name += '.';
        name += extensionOf(format);
        if (const Status status = writeFile(target.directory / file::fromUtf8(name), ByteSpan(*data), options, output);
            !status) {
            return status.error();
        }
    }
    return output;
}

} // namespace th::exporter
