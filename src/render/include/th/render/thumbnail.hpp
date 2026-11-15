#pragma once

#include <th/container/pack.hpp>
#include <th/core/asset.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/geometry/loader.hpp>

#include <filesystem>
#include <string>

namespace th::render {

class Renderer;

/// Side of a rendered thumbnail in pixels. Icons are shown far smaller than
/// this; the stored image is big enough that a tile view can use it too.
inline constexpr u32 kThumbnailSize = 256;

/// Version of the stored thumbnails, written into the image id of each file and
/// checked on reading: a file of another version is not read, and the store
/// draws the thumbnail anew at the same name, so the folder never grows by a
/// version. Bump it whenever what a thumbnail shows changes.
/// 1: the box of a model leaves its helper boxes out.
inline constexpr u32 kThumbnailVersion = 1;

/// File name of the stored thumbnail of `ref`: a short readable prefix plus a
/// hash of the whole key. Asset names and chunks carry spaces, backslashes and
/// brackets and run long, so the key itself cannot be a file name; the prefix
/// is there to make the folder readable, the hash is what identifies.
[[nodiscard]] std::string thumbnailFileName(const AssetRef& ref);

/// Renders the model record `chunk` of `pack` into `size` by `size` RGBA8
/// pixels, top row first, over a fully transparent background. Skinned meshes
/// are drawn in their rest pose. `source` resolves meshes, materials and
/// textures stored in other packs and may be null; a slot that stays
/// unresolved is left out. Fails when the record is not a model, or when
/// nothing of it can be drawn.
///
/// Colours come back premultiplied by the coverage of the edge pixels, which
/// is what the multisample resolve of an opaque model over a transparent clear
/// produces, and what compositing the image over the background of a list
/// expects.
[[nodiscard]] Result<Bytes> renderModelThumbnail(Renderer& renderer, const container::Pack& pack,
                                                 const std::string& chunk, const geometry::PackSource* source,
                                                 u32 size = kThumbnailSize);

/// Thumbnails kept on disk, one uncompressed 32 bit TGA per asset, in a folder
/// of the project cache. The records of a pack never change, so a file of
/// kThumbnailVersion that is there is the answer; one of another version is
/// removed and drawn anew.
class ThumbnailStore
{
public:
    explicit ThumbnailStore(std::filesystem::path directory);

    [[nodiscard]] const std::filesystem::path& directory() const { return m_directory; }
    [[nodiscard]] std::filesystem::path fileOf(const AssetRef& ref) const;

    /// The thumbnail of `ref`: read back when the store holds one of this
    /// version, otherwise rendered and stored in place of whatever lay at its
    /// name. `fromDisk`, when given, tells the two apart.
    [[nodiscard]] Result<Bytes> load(Renderer& renderer, const AssetRef& ref, const container::Pack& pack,
                                     const geometry::PackSource* source, u32 size = kThumbnailSize,
                                     bool* fromDisk = nullptr);

    /// Reads a stored thumbnail of the expected size and of kThumbnailVersion
    /// (an error when the file is missing, of another version or not one of
    /// ours).
    [[nodiscard]] Result<Bytes> read(const AssetRef& ref, u32 size) const;
    [[nodiscard]] Status write(const AssetRef& ref, u32 size, const Bytes& rgba) const;

private:
    std::filesystem::path m_directory;
};

} // namespace th::render
