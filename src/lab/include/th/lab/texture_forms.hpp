#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/image/image.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/texture_edit.hpp>

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// What the records of a pack read a texture as: a slot of a material by its
/// role, a picture of the terrain set, a picture of a window.
enum class TextureUse : u8
{
    Colour,
    Normal,
    Mask,
    Specular,
    Reflection,
    Terrain,
    Interface
};

/// "colour map", "normal map", "mask", "specular colour", "reflection",
/// "terrain picture", "interface picture".
[[nodiscard]] const char* textureUseName(TextureUse use);

/// The uses of the texture `chunk` in `pack`: the slots of its materials that
/// name the chunk (a role of the class of the material), the terrain set of
/// item 24 (by the chunk, or by the name where a field names no chunk) and the
/// windows of item 39. The slots of other packs are not searched: a texture of
/// a system pack is named from every pack, so its uses here may be none.
[[nodiscard]] std::set<TextureUse> textureUses(const container::Pack& pack, std::string_view chunk);

/// The formats the textures of the game hold for a use: the census of the
/// 6 893 texture records by the records that name them (colour maps and normal
/// maps all five, masks DXT1, DXT3, DXT5 and BGR, specular colours DXT1, DXT3
/// and BGR, reflections DXT1, terrain pictures DXT1, DXT3, DXT5 and BGRA, a
/// window none).
[[nodiscard]] std::vector<image::PixelFormat> heldFormats(TextureUse use);

/// The game holds textures of that use with the top level alone (colour maps,
/// normal maps, masks and specular colours; no terrain picture, reflection or
/// window).
[[nodiscard]] bool holdsTopLevelAlone(TextureUse use);

/// Why the game holds no texture of that size; empty when it holds one: both
/// sides a power of two from 8 to 2048, one side at most 8 times the other
/// (38 sizes over the 6 893 records).
[[nodiscard]] std::string sizeRefusal(u32 width, u32 height);

/// The format keeps an alpha a normal map turned into the layout of the game
/// can hold x in: DXT3, DXT5 and BGRA; DXT1 (whose alpha is a texel left out)
/// and BGR do not.
[[nodiscard]] bool holdsAlpha(image::PixelFormat format);

/// The levels a whole chain of that size holds: halved down to one texel.
[[nodiscard]] size_t wholeChain(u32 width, u32 height);

/// What a replace asks beyond keeping the record as it is (textures-1, the
/// plain way): the size of the picture given, a format named, the whole chain
/// or the top level alone, a normal map of the blue kind turned into the
/// layout of the game.
struct TextureForm
{
    enum class Size : u8
    {
        Kept,
        Picture
    };
    enum class Levels : u8
    {
        Kept,
        Whole,
        TopAlone
    };

    Size size = Size::Kept;
    std::optional<image::PixelFormat> format;
    Levels levels = Levels::Kept;
    bool turnNormal = false;

    /// The record may change its size, format or count of levels.
    [[nodiscard]] bool reshapes() const;
    [[nodiscard]] bool plain() const { return !reshapes() && !turnNormal; }
    /// "size=picture format=dxt5 levels=top normal=turn", the words that are asked.
    [[nodiscard]] std::vector<std::string> words() const;

    [[nodiscard]] bool operator==(const TextureForm& other) const = default;
};

/// "dxt1", "dxt3", "dxt5", "bgr", "bgra".
[[nodiscard]] std::string formatWord(image::PixelFormat format);
[[nodiscard]] Result<image::PixelFormat> formatOfWord(std::string_view word);

/// One word of a form, "size=picture", "format=dxt5", "levels=whole",
/// "levels=top", "normal=turn", set into `form`; refused for any other word.
[[nodiscard]] Status addFormWord(TextureForm& form, std::string_view word);

/// What the form asks of the target given that picture, the uses of the
/// texture deciding what the game holds: the size, the format and the count
/// of levels the record takes, or why it does not go (a normal map turned into
/// a format without an alpha among the refusals: x would be lost).
struct TextureShape
{
    std::string refusal;
    u32 width = 0;
    u32 height = 0;
    image::PixelFormat format = image::PixelFormat::Unknown;
    size_t levels = 0;
};

[[nodiscard]] TextureShape shapeOf(const TextureTarget& target, const image::Image& picture, const TextureForm& form,
                                   const std::set<TextureUse>& uses);

/// The levels of `target` made from `picture` in the shape the form asks;
/// planTexture() when the form keeps the record as it is. A picture of the
/// asked format holding the asked levels is copied; any other is decoded, its
/// top level turned (a normal map of the blue kind), scaled to the size and
/// halved down the chain, every level encoded.
[[nodiscard]] Result<TexturePlan> planTextureForm(const TextureTarget& target, const image::Image& picture,
                                                  const TextureForm& form, const std::set<TextureUse>& uses);

/// The level list of the target as the plan writes it anew: the bytes of field
/// 1/20 of the record, {1 -> level records}, each level record with its fields
/// in the order the first stored level keeps them and a plain row padded to
/// eight bytes with the bytes the stored level of that place and width keeps
/// there, zeros otherwise; laid out by the rule of the game's lists.
[[nodiscard]] Result<Bytes> textureLevelList(const EditableFile& file, const TexturePlan& plan);

/// The file with the level list of the target written anew from the plan
/// (field 1/20 of the record: every level record with the fields in the order
/// the first stored level keeps them, a plain row padded to eight bytes with
/// the bytes the stored level of that place and width keeps there, zeros
/// otherwise), every list above laid out again and the payload size of the
/// pack recomputed.
[[nodiscard]] Result<container::EntryReplacement> writeTextureLevels(const EditableFile& file, const TexturePlan& plan);

} // namespace th::lab
