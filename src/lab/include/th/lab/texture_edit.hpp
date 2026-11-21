#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/lab/edit.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// Where the picture of a texture edit comes from: a picture file (PNG, TGA,
/// DDS) or another texture of the game, named by its pack and chunk. The
/// picture is read once, when the request is made, and travels with it, so
/// an undo or a redo that applies the request again meets the same pixels.
struct TexturePicture
{
    enum class Origin
    {
        File,
        Texture
    };

    Origin origin = Origin::File;
    /// File: the path as it was given (a recipe: relative to the mod folder),
    /// UTF-8; its bytes once read.
    std::string path;
    std::shared_ptr<const Bytes> bytes;
    /// Texture: the pack as a path below the game root ("Resources/Env
    /// Elf.prp") and the chunk; the picture once read.
    std::string pack;
    std::string chunk;
    std::shared_ptr<const image::Image> texture;

    [[nodiscard]] bool loaded() const { return origin == Origin::File ? bytes != nullptr : texture != nullptr; }
    /// "brick.png" (the file name) or "Resources/Env Elf.prp|[ELF]TX\3".
    [[nodiscard]] std::string text() const;
};

/// The picture file at `path`, its bytes read; `name` is the path as the
/// request keeps it.
[[nodiscard]] Result<TexturePicture> readPictureFile(const std::filesystem::path& path, std::string name);

/// The texture `chunk` of the pack `pack` (a path below the game root) of the
/// installation at `gameRoot`, read as installed. A cube map is refused: which
/// of its six faces would stand for the picture is not a choice the tool makes.
[[nodiscard]] Result<TexturePicture> readGameTexture(const std::filesystem::path& gameRoot, std::string_view pack,
                                                     std::string_view chunk);

/// Reads a picture of the game the request names and nobody has read yet;
/// a picture that is read, or a file, is left as it is.
[[nodiscard]] Status loadGameTexture(TexturePicture& picture, const std::filesystem::path& gameRoot);

/// The picture as RGBA8 levels or stored levels: a file decoded, a texture as read.
[[nodiscard]] Result<image::Image> pictureImage(const TexturePicture& picture);

/// A texture record of a pack as an edit finds it: its levels where the file
/// holds them, the format they share and whether its DXT1 blocks use the
/// texel that is not there.
struct TextureTarget
{
    std::string chunk;
    std::string name;
    Span record;
    image::PixelFormat format = image::PixelFormat::Unknown;
    u32 width = 0;
    u32 height = 0;
    std::vector<image::StoredLevel> levels;
    bool punchThrough = false;
};

/// The texture record `chunk` of the pack, found the way an edit finds a
/// record (the main list, then the namespaces). Refused, with the reason, for
/// a chunk no record carries, a cube map, an interface picture and a record
/// of any other class.
[[nodiscard]] Result<TextureTarget> textureTarget(const EditableFile& file, std::string_view chunk);

/// "512x512 DXT1, 10 levels".
[[nodiscard]] std::string targetText(const TextureTarget& target);

/// What a picture makes of a target, decided before anything is encoded:
/// why it does not go, or its levels copied as they are, or its top level
/// scaled (or kept) and the chain made by halving and encoded. planTexture()
/// writes what this decides, and the question of the window is made from it.
struct TextureFit
{
    std::string refusal; // empty when the picture goes
    bool copied = false;
    bool scaled = false;
    u32 pictureWidth = 0;
    u32 pictureHeight = 0;
    image::PixelFormat pictureFormat = image::PixelFormat::Unknown;
};

/// The picture is copied when it has the format and the size of the target
/// and holds every level the target holds, each of the size and the byte
/// count of the stored one; refused for a picture without pixels and a cube
/// map.
[[nodiscard]] TextureFit fitPicture(const TextureTarget& target, const image::Image& picture);

/// The levels a picture gives a target, and how they were made.
struct TexturePlan
{
    TextureTarget target;
    std::vector<Bytes> levels; // dense rows, one per level of the target
    u32 pictureWidth = 0;
    u32 pictureHeight = 0;
    image::PixelFormat pictureFormat = image::PixelFormat::Unknown;
    /// The picture has the format and the size of the target and as many
    /// levels: they are copied level by level, byte for byte.
    bool copied = false;
    /// The top level of the picture was scaled to the size of the target.
    bool scaled = false;
    /// The shape the levels are written in: the one of the target, or the
    /// size, the format and the count of levels a form asked
    /// (planTextureForm()); `relaid` when it differs from the target, so the
    /// level list is written anew (writeTextureLevels()).
    u32 width = 0;
    u32 height = 0;
    image::PixelFormat format = image::PixelFormat::Unknown;
    bool relaid = false;
    /// The picture was a normal map of the blue kind, turned into the layout
    /// of the game before it was scaled and encoded.
    bool turned = false;
};

/// The levels of `target` made from `picture` as fitPicture() decides:
/// copied, or its top level scaled to the size of the target, the chain made
/// by halving (image::mipChain) and every level encoded into the format of
/// the target, a DXT1 target that uses the texel that is not there in the
/// punch-through mode; refused with the refusal of the fit.
[[nodiscard]] Result<TexturePlan> planTexture(const TextureTarget& target, const image::Image& picture);

/// What the plan writes: "Resources/Env Elf.prp|[ELF]TX\3 copied level by
/// level" or "brick.png 300x200 RGBA8, scaled to 512x512, 10 levels made by
/// halving, encoded as BC1 (DXT1)".
[[nodiscard]] std::string planText(const TexturePlan& plan, const TexturePicture& picture);

/// The levels of the plan written into `file` (the bytes the target was found
/// in), each over the pixels of its level record; the padding of a row of the
/// plain formats keeps the bytes the record holds there. Nothing else moves:
/// every level keeps its byte count.
void writeTexturePlan(Bytes& file, const TexturePlan& plan);

/// The materials of `pack` that read the texture `chunk` as a normal map (x
/// in alpha, y in green), by their names.
[[nodiscard]] std::vector<std::string> normalMapReaders(const container::Pack& pack, std::string_view chunk);

} // namespace th::lab
