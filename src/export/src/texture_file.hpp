#pragma once

// The picture file a texture entry writes to, shared by every model writer:
// named after the record it came from, so two documents naming the same
// chunk agree on one file instead of each writing its own copy.

#include <th/core/file.hpp>
#include <th/core/result.hpp>
#include <th/export/gltf_writer.hpp>
#include <th/image/image.hpp>
#include <th/image/png.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace th::exporter {

/// The picture of one texture entry as a PNG file, or nothing with a reason.
[[nodiscard]] inline Result<Bytes> encodeTexturePng(const GltfTexture& texture)
{
    if (!texture.image || texture.image->levels.empty()) {
        return Error("the picture holds no level");
    }
    if (texture.image->cubeMap) {
        return Error("a cube map has no place in a model document");
    }
    const image::MipLevel* level = texture.image->level(0, 0);
    if (level == nullptr) {
        return Error("the picture holds no base level");
    }
    const Result<Bytes> rgba = image::toRgba8(*texture.image, 0, 0);
    if (!rgba) {
        return rgba.error();
    }
    return image::encodePng(level->width, level->height, ByteSpan(*rgba));
}

/// The file name a texture entry writes to: the name it asks for, otherwise
/// the chunk it came from, shared by every model naming it, or `stem` plus the
/// slot name for a texture that carries neither.
[[nodiscard]] inline std::string textureFileName(const GltfTexture& texture, const std::string& stem)
{
    if (!texture.file.empty()) {
        return file::safeFileName(texture.file) + ".png";
    }
    return file::safeFileName(texture.chunk.empty() ? stem + "_" + texture.name : texture.chunk) + ".png";
}

/// Writes the picture behind `texture` to `directory` under textureFileName()
/// and returns that name. A file already there is left alone unless `texture`
/// was built for this document (a baked picture, rewritten every run); with
/// `overwrite` false a file already there is kept instead, with a warning.
/// A picture that fails to encode leaves a warning in `warnings` and comes
/// back with an empty name, so a caller writes a material without its map
/// rather than failing the whole document.
[[nodiscard]] inline Result<std::string> writeTextureFile(const GltfTexture& texture,
                                                          const std::filesystem::path& directory,
                                                          const std::string& stem, bool overwrite,
                                                          std::vector<std::filesystem::path>& written,
                                                          std::vector<std::string>& warnings, u64& bytes)
{
    const std::string fileName = textureFileName(texture, stem);
    const std::filesystem::path file = directory / file::fromUtf8(fileName);
    if (!texture.derived && std::filesystem::exists(file)) {
        return fileName;
    }
    const Result<Bytes> png = encodeTexturePng(texture);
    if (!png) {
        warnings.push_back("no picture for " + (texture.chunk.empty() ? texture.name : texture.chunk) + ": " +
                           png.error().message);
        return std::string();
    }
    if (!overwrite && std::filesystem::exists(file)) {
        warnings.push_back("kept the file already there: " + file::toUtf8(file));
        return fileName;
    }
    if (!file.parent_path().empty()) {
        if (const Status status = file::ensureDirectory(file.parent_path()); !status) {
            return status.error();
        }
    }
    if (const Status status = file::writeAll(file, ByteSpan(*png)); !status) {
        return status.error();
    }
    written.push_back(file);
    bytes += png->size();
    return fileName;
}

} // namespace th::exporter
