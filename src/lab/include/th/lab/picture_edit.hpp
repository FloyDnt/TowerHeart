#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/image/image.hpp>
#include <th/image/loader.hpp>
#include <th/lab/edit.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace th::lab {

/// A cube map record (153,0,65,0) as an edit finds it: six faces of the same
/// chain one after another (all 13 of the game: DXT1, a whole chain a face),
/// built as a texture record is, {1 payload {20 levels, 21 tail}, 19, 20, 21}.
struct CubeTarget
{
    std::string chunk;
    std::string name;
    Span record;
    image::PixelFormat format = image::PixelFormat::Unknown;
    u32 width = 0;
    u32 height = 0;
    size_t levelsPerFace = 0;
    std::vector<image::StoredLevel> levels; // face major: every level of face 0, then face 1 ...
};

/// The cube map `chunk` of the pack; refused for a chunk no record carries
/// and for a record of any other class.
[[nodiscard]] Result<CubeTarget> cubeTarget(const EditableFile& file, std::string_view chunk);

/// The levels six faces give a cube map, kept in its size, format and count
/// of levels: a cube map of the format and size of the target with as many
/// levels a face is copied level by level; any other face is decoded, its top
/// level scaled to the size of the target, halved down the chain and encoded.
struct CubePlan
{
    CubeTarget target;
    std::vector<Bytes> levels; // face major, dense
    bool copied = false;
    bool scaled = false;
    u32 pictureWidth = 0;
    u32 pictureHeight = 0;
};

/// `faces` is one cube map (a DDS file with six faces) or six pictures in the
/// order of a DDS cube map: +X, -X, +Y, -Y, +Z, -Z. Refused for any other
/// count, a picture without pixels and a single picture that is no cube map.
[[nodiscard]] Result<CubePlan> planCube(const CubeTarget& target, const std::vector<image::Image>& faces);

/// "cube.dds copied face by face" or "six pictures 64x64, scaled to 32x32, 6
/// levels a face made by halving, encoded as BC1 (DXT1)".
[[nodiscard]] std::string cubePlanText(const CubePlan& plan, std::string_view source);

/// The levels of the plan written over the pixels of the level records;
/// nothing else moves.
void writeCubePlan(Bytes& file, const CubePlan& plan);

/// An interface picture (152, 118, 119) as an edit finds it.
struct InterfaceTarget
{
    std::string chunk;
    std::string name;
    Span record;
    std::array<u8, 4> flag{};
    image::StoredPicture stored;
};

/// The interface picture `chunk` of the pack; refused for a chunk no record
/// carries and for a record of any other class.
[[nodiscard]] Result<InterfaceTarget> interfaceTarget(const EditableFile& file, std::string_view chunk);

/// "27x30 BGRA", "64x64 RGB565", "64x64 RGB565 with the colour key 0xF800".
[[nodiscard]] std::string interfaceText(const InterfaceTarget& target);

/// The pixels a picture gives an interface picture, kept in its size and its
/// format: the top level of the picture scaled to the stored size and written
/// as BGRA (152) or RGB565 (118), the keyed class (119) taking its colour key
/// for every texel with an alpha under 128 and for no other.
struct InterfacePlan
{
    InterfaceTarget target;
    Bytes pixels; // dense rows in the stored format
    bool scaled = false;
    u32 pictureWidth = 0;
    u32 pictureHeight = 0;
};

[[nodiscard]] Result<InterfacePlan> planInterfacePicture(const InterfaceTarget& target, const image::Image& picture);

/// "Icon.png 40x40 RGBA8, scaled to 27x30, written as BGRA".
[[nodiscard]] std::string interfacePlanText(const InterfacePlan& plan, std::string_view source);

/// The pixels of the plan written row by row over the stored ones, the
/// padding of a row kept; nothing else moves.
void writeInterfacePlan(Bytes& file, const InterfacePlan& plan);

} // namespace th::lab
