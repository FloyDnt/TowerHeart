#include <th/map/texture_set.hpp>

#include <algorithm>
#include <cctype>

namespace th::map {

using container::AssetRecord;
using container::Entry;
using container::List;
using container::Record;

namespace {

/// Class flag of the texture set record; the 64 rows of field 54 are
/// (128,0,0,4) records.
constexpr std::array<u8, 4> kSetFlag = {126, 0, 0, 4};
constexpr std::array<u8, 4> kRowFlag = {128, 0, 0, 4};

namespace setField {
constexpr u32 kAtlasColour = 40; // pairs of chunk + file name from here on
constexpr u32 kAtlasNormal = 41;
constexpr u32 kSideFirst = 42; // 42..53: colour, normal, specular of B1..B4
constexpr u32 kPalette = 54;   // 64 wrapped (128,0,0,4) rows
constexpr u32 kSoil = 61;
constexpr u32 kMinimap = 62;
} // namespace setField

namespace rowField {
constexpr u32 kName = 20;
constexpr u32 kCoverA = 21; // two copies of the cover definition list
constexpr u32 kPerSquareMeter = 22;
constexpr u32 kProbability = 23;
constexpr u32 kCoverB = 24;
constexpr u32 kTile = 25;
constexpr u32 kFootstep = 26;
} // namespace rowField

/// Fields of a cover piece (121,0,0,4).
namespace coverField {
constexpr u32 kMesh = 30;
constexpr u32 kLabel = 31;
constexpr u32 kWeight = 32;
constexpr u32 kFadeStart = 33;
constexpr u32 kColorVariation = 35;
constexpr u32 kFadeEnd = 36;
constexpr u32 kSizeMin = 37;
constexpr u32 kSizeMax = 38;
} // namespace coverField

constexpr std::array<u8, 4> kCoverFlag = {121, 0, 0, 4};

/// A wrapped empty list is the four bytes 01 01 00 00; anything longer holds
/// records.
constexpr u64 kWrappedEmptySize = 4;

std::string stringOf(ByteSpan d, const List& list, u32 id)
{
    const Entry* e = list.find(id);
    if (!e) {
        return {};
    }
    try {
        return container::readLengthString(d, *e);
    } catch (const ReadError&) {
        return {};
    }
}

/// Fields 40..47 and 56..69 hold a list {20 chunk, 21 file name}; the cliff
/// name fields 48..53 the same list without the chunk.
TextureRef refOf(ByteSpan d, const List& fields, u32 id)
{
    TextureRef ref;
    const Entry* e = fields.find(id);
    if (!e) {
        return ref;
    }
    if (std::optional<List> pair = container::parseList(d, *e)) {
        ref.chunk = stringOf(d, *pair, 20);
        ref.name = stringOf(d, *pair, 21);
    }
    return ref;
}

f32 floatOf(ByteSpan d, const List& list, u32 id)
{
    const Entry* e = list.find(id);
    return e && e->size() >= 4 ? container::readF32(d, *e) : 0.0f;
}

/// Field 21 of a cover row: `list { [1] -> list of (121,0,0,4) records }`.
void parseCover(ByteSpan d, const Entry& entry, std::vector<TerrainCoverItem>& out)
{
    std::optional<List> outer = container::parseList(d, entry);
    if (!outer || outer->empty()) {
        return;
    }
    std::optional<List> records = container::parseList(d, outer->entries.front());
    if (!records) {
        return;
    }
    for (const Entry& e : records->entries) {
        std::optional<Record> record = container::parseRecord(d, e);
        if (!record || record->flag != kCoverFlag) {
            continue;
        }
        const List& f = record->list;
        TerrainCoverItem item;
        item.mesh = refOf(d, f, coverField::kMesh);
        item.label = stringOf(d, f, coverField::kLabel);
        item.weight = floatOf(d, f, coverField::kWeight);
        item.fadeStart = floatOf(d, f, coverField::kFadeStart);
        if (const Entry* colour = f.find(coverField::kColorVariation); colour && colour->size() >= 4) {
            item.colorVariation = container::readU32(d, *colour);
        }
        item.fadeEnd = floatOf(d, f, coverField::kFadeEnd);
        item.sizeMin = floatOf(d, f, coverField::kSizeMin);
        item.sizeMax = floatOf(d, f, coverField::kSizeMax);
        out.push_back(std::move(item));
    }
}

void parsePalette(ByteSpan d, const Entry& entry, TerrainTextureSet& set)
{
    // list { [1] -> list of rows }
    std::optional<List> outer = container::parseList(d, entry);
    if (!outer || outer->empty()) {
        return;
    }
    std::optional<List> rows = container::parseList(d, outer->entries.front());
    if (!rows) {
        return;
    }
    set.entries.reserve(rows->size());
    for (const Entry& e : rows->entries) {
        std::optional<Record> row = container::parseRecord(d, e);
        if (!row || row->flag != kRowFlag) {
            continue;
        }
        TerrainPaletteEntry out;
        out.name = stringOf(d, row->list, rowField::kName);
        if (const Entry* tile = row->list.find(rowField::kTile); tile && tile->size() >= 1) {
            out.tile = static_cast<u8>(d[static_cast<size_t>(tile->offset())] & 0x0F);
        }
        for (const u32 id : {rowField::kCoverA, rowField::kCoverB}) {
            if (const Entry* cover = row->list.find(id); cover && cover->size() > kWrappedEmptySize) {
                out.hasCover = true;
            }
        }
        if (const Entry* cover = row->list.find(rowField::kCoverA); cover && cover->size() > kWrappedEmptySize) {
            parseCover(d, *cover, out.cover);
        }
        if (const Entry* field = row->list.find(rowField::kPerSquareMeter); field && field->size() >= 1) {
            out.coverPerSquareMeter = d[static_cast<size_t>(field->offset())];
        }
        if (const Entry* field = row->list.find(rowField::kProbability); field && field->size() >= 1) {
            out.coverProbability = d[static_cast<size_t>(field->offset())];
        }
        if (const Entry* field = row->list.find(rowField::kFootstep); field && field->size() >= 4) {
            out.footstepType = container::readI32(d, *field);
        }
        set.entries.push_back(std::move(out));
    }
}

std::string lowerStem(std::string_view name)
{
    const size_t dot = name.rfind('.');
    std::string out(dot == std::string_view::npos ? name : name.substr(0, dot));
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

Result<TerrainTextureSet> parseTerrainTextureSet(const container::Pack& pack)
{
    const ByteSpan d = pack.bytes();
    for (const Entry& item : pack.topList().entries) {
        if (item.id == container::packItem::kTag || item.id == container::packItem::kPackId ||
            item.id == container::packItem::kTitle || item.id == container::packItem::kRecords ||
            item.id == container::packItem::kEditorXml) {
            continue;
        }
        for (const AssetRecord& record : pack.recordsOf(item.id)) {
            if (record.record.flag != kSetFlag) {
                continue;
            }
            const List& fields = record.record.list;
            TerrainTextureSet set;
            set.chunk = record.chunk;
            set.name = record.name;
            set.atlasColour = refOf(d, fields, setField::kAtlasColour);
            set.atlasNormal = refOf(d, fields, setField::kAtlasNormal);
            for (u32 side = 0; side < 4; ++side) {
                const u32 base = setField::kSideFirst + side * 3;
                set.sideColour[side] = refOf(d, fields, base);
                set.sideNormal[side] = refOf(d, fields, base + 1);
                set.sideSpecular[side] = refOf(d, fields, base + 2);
            }
            if (const Entry* palette = fields.find(setField::kPalette)) {
                parsePalette(d, *palette, set);
            }
            set.soil = refOf(d, fields, setField::kSoil);
            set.minimap = stringOf(d, fields, setField::kMinimap);
            return set;
        }
    }
    return Error("no terrain texture set record in " + pack.header().title);
}

std::string resolveTextureChunk(const container::Pack& pack, const TextureRef& ref)
{
    if (!ref.chunk.empty()) {
        return ref.chunk;
    }
    if (ref.name.empty()) {
        return {};
    }
    const std::string want = lowerStem(ref.name);
    for (const AssetRecord& record : pack.assetRecords()) {
        // TX records only: the name of a mesh may repeat the name of its map
        if (record.record.flag[2] != 65 || record.record.flag[0] != 61) {
            continue;
        }
        if (!record.name.empty() && lowerStem(record.name) == want) {
            return record.chunk;
        }
    }
    return {};
}

} // namespace th::map
