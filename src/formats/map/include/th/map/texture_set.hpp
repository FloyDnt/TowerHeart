#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <string>
#include <vector>

namespace th::map {

/// One texture named by a terrain texture set: the chunk of a TX record of
/// the same pack and the file name the editor stored. The B3 and B4 slots
/// carry a name only; resolveTextureChunk() finds their records by it.
struct TextureRef
{
    std::string chunk;
    std::string name;

    [[nodiscard]] bool empty() const { return chunk.empty() && name.empty(); }
};

/// One piece of ground cover a palette row scatters over its tile: record
/// (121,0,0,4) of the row's field 21 (field 24 repeats the same list byte for
/// byte). The names of the numbers are the labels of the soil cover property
/// table of the game executable, matched by their ranges: fade start is 12 and
/// fade end 24 on all 329 records of the game, the sizes stay inside 0.3..1.6
/// with the minimum never above the maximum, and the colour variation is a
/// packed colour or -1.
struct TerrainCoverItem
{
    /// Field 30: chunk and name of a mesh record, "[TERRAINTEXTURES_HALFLING_MAIN]MESH\4"
    /// "grass_small_Soilcover". The namespace lives in an environment pack of
    /// the same family and not always in the pack of the set.
    TextureRef mesh;
    std::string label;      // field 31, "grass_small", "Flower Purple"
    f32 weight = 0.0f;      // field 32, 0.04 .. 1.5: the share of the cover this piece takes
    f32 fadeStart = 0.0f;   // field 33, distance the cover starts to fade at
    u32 colorVariation = 0; // field 35, packed colour; 0xFFFFFFFF for none
    f32 fadeEnd = 0.0f;     // field 36, distance the cover is gone at
    f32 sizeMin = 0.0f;     // field 37
    f32 sizeMax = 0.0f;     // field 38
};

/// One of the 64 rows of the palette table (field 54). The first sixteen name
/// the atlas tiles; rows 16..31 pair the same tiles with a vegetation cover
/// definition, later rows are spare.
struct TerrainPaletteEntry
{
    std::string name;
    u8 tile = 0;           // field 25: atlas tile the row paints
    bool hasCover = false; // fields 21/24 hold a cover definition
    /// Field 21: the pieces of cover, one to four per row that has any.
    std::vector<TerrainCoverItem> cover;
    /// Fields 22 and 23 of a cover row: how many pieces a square metre gets
    /// and the chance of a piece, in percent ("SoilCover per Square Meter",
    /// "SoilCover Probability (%)" in the property table of the executable);
    /// 7, 13 or 4 and 50, 60 or 70 over the game. Zero on a row without them.
    u8 coverPerSquareMeter = 0;
    u8 coverProbability = 0;
    /// Field 26 of a tile row: the surface type of its footsteps ("Footstep
    /// Type" in the property table), 1 to 10; zero when absent.
    i32 footstepType = 0;
};

/// The terrain texture set record `(126,0,0,4)` of an environment pack, the
/// one the map names through main list item 26. The colour atlas of field 40
/// is 2048 x 2048 and holds the sixteen tiles of the cell palette as a 4 x 4
/// sheet, row major: tile i sits at column i % 4, row i / 4 of the sheet, and
/// tile 15 ("Black") is black in every set of the game. Fields 42..53 are the
/// four side texture sets B1..B4 (colour, normal, specular each) that paint
/// cliff faces; a cell picks one with its 2 bit side weights.
struct TerrainTextureSet
{
    std::string chunk;                        // "[4878]TS\0"
    std::string name;                         // "Terrain Textures Workcamp"
    TextureRef atlasColour;                   // field 40
    TextureRef atlasNormal;                   // field 41
    std::array<TextureRef, 4> sideColour;     // fields 42, 45, 48, 51
    std::array<TextureRef, 4> sideNormal;     // fields 43, 46, 49, 52
    std::array<TextureRef, 4> sideSpecular;   // fields 44, 47, 50, 53
    std::vector<TerrainPaletteEntry> entries; // field 54, 64 records
    TextureRef soil;                          // field 61: sprite sheet of the vegetation cover
    std::string minimap;                      // field 62: file name of the level map picture
};

/// Number of tiles along each axis of the colour atlas.
inline constexpr u32 kAtlasTilesPerSide = 4;

/// World units one atlas tile repeat covers on the ground. Four sets of the
/// game store the number as field 71 ("Terrain Texture Scale" in the property
/// table of the game executable) and the rest live on this default, which is
/// the same value.
inline constexpr f32 kTerrainTileSpan = 4.0f;

/// World units one side texture repeat covers on a cliff face. No set of the
/// game stores it ("Cliff Texture Scale" is absent from all of them), so this
/// one is picked against screenshots.
inline constexpr f32 kTerrainSideSpan = 8.0f;

/// Reads the terrain texture set record of `pack`. The record sits in the
/// namespace item 24 with the chunk `[<ns>]TS\0`; a pack without one answers
/// with an error (only environment packs and System.psp carry it).
[[nodiscard]] Result<TerrainTextureSet> parseTerrainTextureSet(const container::Pack& pack);

/// Chunk of the TX record `ref` names: the chunk itself when the set stored
/// one, otherwise the first record of `pack` whose display name matches the
/// stored name, compared without case and without the extension. Empty when
/// nothing matches.
[[nodiscard]] std::string resolveTextureChunk(const container::Pack& pack, const TextureRef& ref);

} // namespace th::map
