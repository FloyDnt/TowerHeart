// The texture records of the installation as a texture edit of another size,
// format or count of levels meets them: what each kind of use holds (a colour
// map, a normal map, a mask, a terrain picture, an interface picture), how a
// cube map and an interface picture are built against a texture record, what
// a texture record added to a pack needs, and where the name of a slot of a
// material is found against the packs a map loads.

#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/strings.hpp>
#include <th/geometry/loader.hpp>
#include <th/geometry/material_class.hpp>
#include <th/image/loader.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/texture_forms.hpp>
#include <th/map/map.hpp>

#include <algorithm>
#include <bit>
#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace th;
using th::test::gameRootOrSkip;

namespace {

enum class Use
{
    Colour,
    Normal,
    Mask,
    Specular,
    Reflection,
    Terrain,
    Interface
};

const char* useName(Use use)
{
    switch (use) {
    case Use::Colour: return "colour map";
    case Use::Normal: return "normal map";
    case Use::Mask: return "mask";
    case Use::Specular: return "specular colour";
    case Use::Reflection: return "reflection";
    case Use::Terrain: return "terrain";
    case Use::Interface: return "interface";
    }
    return "?";
}

using Key = std::pair<std::string, std::string>; // pack below the root, chunk

struct Texture
{
    std::string name;
    u32 item = 0;
    u32 width = 0;
    u32 height = 0;
    image::PixelFormat format = image::PixelFormat::Unknown;
    size_t levels = 0;
    size_t full = 0;
    std::set<Use> uses;
};

/// A slot of a material that names a chunk, the `[]` of its namespace put in.
struct Slot
{
    std::string pack;
    std::string chunk;
    Use use = Use::Colour;
};

struct Installation
{
    std::map<Key, Texture> textures;
    std::map<std::string, std::vector<std::string>> holders; // chunk -> packs of a texture or a cube map
    std::vector<Slot> slots;
    std::map<std::string, std::set<std::string>> loads;             // map -> the packs it names, stems in lower case
    std::map<std::string, std::map<std::string, size_t>> fieldSets; // class -> the field ids of a record -> count
    std::map<std::string, std::map<std::string, size_t>> payloadSets;
    std::map<std::string, size_t> pictureRefs;    // class of a picture a window names with a chunk -> references
    std::vector<std::string> cubeFaces;           // a cube map: its size, its levels per face, its faces
    std::map<Key, std::string> interfacePictures; // the pictures of the interface packs -> "152 27x30"
};

u32 fullChain(u32 width, u32 height)
{
    u32 count = 1;
    for (; width > 1 || height > 1; ++count) {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    return count;
}

std::string idsOf(const container::List& list)
{
    std::string out;
    for (const container::Entry& entry : list.entries) {
        out += (out.empty() ? "" : ",") + std::to_string(entry.id);
    }
    return out;
}

std::string stemOf(const std::filesystem::path& path)
{
    return str::toLower(path.stem().string());
}

void noteShape(ByteSpan file, const container::AssetRecord& record, Installation& out)
{
    const std::string flag = record.record.flagText();
    ++out.fieldSets[flag][idsOf(record.record.list)];
    const container::Entry* payload = record.record.list.find(1);
    const std::optional<container::List> fields = payload ? container::parseList(file, *payload) : std::nullopt;
    ++out.payloadSets[flag][fields ? idsOf(*fields) : std::string("none")];
}

void noteCube(ByteSpan file, const container::AssetRecord& record, Installation& out)
{
    Result<std::vector<image::StoredLevel>> levels = image::storedLevels(record, file);
    REQUIRE(levels);
    const size_t perFace = levels->size() / 6;
    bool chains = levels->size() == perFace * 6;
    for (size_t face = 0; chains && face < 6; ++face) {
        for (size_t i = 0; i < perFace; ++i) {
            chains = chains && (*levels)[face * perFace + i].width == (*levels)[i].width &&
                     (*levels)[face * perFace + i].height == (*levels)[i].height;
        }
    }
    out.cubeFaces.push_back(str::format("{} {}x{} {} {} levels a face, {}", record.chunk, levels->front().width,
                                        levels->front().height, image::pixelFormatName(levels->front().format), perFace,
                                        chains ? "six equal chains" : "faces differ"));
}

/// A pack by its path below the game root and its bytes.
struct PackView
{
    std::string relative;
    ByteSpan bytes;
};

void noteTexture(const PackView& pack, u32 item, const container::AssetRecord& record, Installation& out)
{
    Result<std::vector<image::StoredLevel>> levels = image::storedLevels(record, pack.bytes);
    REQUIRE(levels);
    Texture texture;
    texture.name = record.name;
    texture.item = item;
    texture.width = levels->front().width;
    texture.height = levels->front().height;
    texture.format = levels->front().format;
    texture.levels = levels->size();
    texture.full = fullChain(texture.width, texture.height);
    out.textures[{pack.relative, record.chunk}] = std::move(texture);
}

/// The picture records of one pack, wherever the pack keeps them.
void notePictures(const ContentFile& f, const container::Pack& pack, Installation& out)
{
    const std::string relative = f.relative.generic_string();
    for (const container::Entry& item : pack.topList().entries) {
        for (const container::AssetRecord& record : container::recordsInItem(pack.bytes(), item)) {
            const std::array<u8, 4>& flag = record.record.flag;
            if (!image::recordClass::isPicture(flag)) {
                continue;
            }
            noteShape(pack.bytes(), record, out);
            if (flag == image::recordClass::kTexture || flag == image::recordClass::kReflectionMap) {
                out.holders[record.chunk].push_back(relative);
            }
            if (flag == image::recordClass::kTexture) {
                noteTexture(PackView{relative, pack.bytes()}, item.id, record, out);
            } else if (flag == image::recordClass::kReflectionMap) {
                noteCube(pack.bytes(), record, out);
            } else {
                Result<image::Image> picture = image::loadTexture(record, pack.bytes());
                REQUIRE(picture);
                out.interfacePictures[{relative, record.chunk}] =
                    str::format("{} {}x{}", static_cast<int>(flag[0]), picture->width, picture->height);
            }
        }
    }
}

Use slotUse(const geometry::Material& material, const geometry::TextureSlot& slot)
{
    if (&slot == geometry::normalMapOf(material)) {
        return Use::Normal;
    }
    if (&slot == geometry::maskOf(material)) {
        return Use::Mask;
    }
    if (&slot == geometry::specularColorMapOf(material)) {
        return Use::Specular;
    }
    if (&slot == geometry::reflectionMapOf(material)) {
        return Use::Reflection;
    }
    return slot.field == geometry::materialSlot::kDiffuse ? Use::Colour : Use::Mask;
}

void noteSlots(const ContentFile& f, const container::Pack& pack, Installation& out)
{
    const geometry::GeometryLoader loader(pack, nullptr, geometry::DanglingReference::LeaveEmpty);
    for (const container::AssetRecord* record : loader.materials()) {
        Result<geometry::Material> material = loader.loadMaterial(record->chunk);
        REQUIRE(material);
        for (const geometry::TextureSlot& slot : material->textures) {
            if (!slot.chunk.empty()) {
                out.slots.push_back(Slot{f.relative.generic_string(), slot.chunk, slotUse(*material, slot)});
            }
        }
    }
}

/// The pictures a terrain set names: by chunk, or by name in its own pack.
void noteTerrain(const ContentFile& f, const container::Pack& pack, Installation& out)
{
    const std::string relative = f.relative.generic_string();
    for (const container::AssetRecord& set : pack.recordsOf(24)) {
        for (const container::Entry& field : set.record.list.entries) {
            const std::optional<container::List> block =
                field.id >= 40 && field.size() > 4 ? container::parseList(pack.bytes(), field) : std::nullopt;
            if (!block) {
                continue;
            }
            const container::Entry* chunk = block->find(20);
            const container::Entry* name = block->find(21);
            const std::string wanted = chunk ? container::readLengthString(pack.bytes(), *chunk) : std::string();
            const std::string named = name ? container::readLengthString(pack.bytes(), *name) : std::string();
            for (auto& [key, texture] : out.textures) {
                if (key.first == relative && ((!wanted.empty() && key.second == wanted) ||
                                              (wanted.empty() && str::toLower(texture.name) == str::toLower(named)))) {
                    texture.uses.insert(Use::Terrain);
                }
            }
        }
    }
}

using ControlVisit = std::function<void(const ui::Control&)>;

void visitControls(const std::vector<ui::Control>& controls, const ControlVisit& visit)
{
    for (const ui::Control& control : controls) {
        visit(control);
        visitControls(control.children, visit);
    }
}

/// The pictures the windows of an interface pack name with a chunk, looked
/// up in both interface packs (the patch names the pictures of the base).
void noteWindows(const container::Pack& pack, Installation& out)
{
    const ui::LayoutLoader loader(pack);
    for (const container::AssetRecord& record : loader.layouts()) {
        Result<ui::Layout> layout = loader.load(record);
        REQUIRE(layout);
        visitControls(layout->roots, [&](const ui::Control& control) {
            for (const ui::Field& field : control.fields) {
                if (field.kind != ui::Field::Kind::Reference || !field.reference.hasChunk ||
                    ui::referenceKind(control.kind, field.id) != ui::ReferenceKind::Picture) {
                    continue;
                }
                std::string kind = "none";
                for (const auto& [key, text] : out.interfacePictures) {
                    kind = key.second == field.reference.chunk ? text.substr(0, text.find(' ')) : kind;
                }
                for (auto& [key, texture] : out.textures) {
                    if (key.second == field.reference.chunk && key.first.find("Interface") != std::string::npos) {
                        texture.uses.insert(Use::Interface);
                        kind = "61";
                    }
                }
                ++out.pictureRefs[kind];
            }
        });
    }
}

const Installation& installation()
{
    static const Installation out = [] {
        const std::filesystem::path root = gameRootOrSkip();
        Installation built;
        const std::vector<ContentFile> files = ContentRoot(root).scan();
        std::vector<std::pair<ContentFile, container::Pack>> packs;
        for (const ContentFile& f : files) {
            if (f.kind == ContentKind::ResourcePack) {
                Result<container::Pack> pack = container::Pack::open(f.path);
                REQUIRE(pack);
                notePictures(f, *pack, built);
                packs.emplace_back(f, std::move(*pack));
            }
            if (f.kind == ContentKind::Map) {
                Result<map::Map> parsed = map::loadMap(f.path);
                REQUIRE(parsed);
                for (const map::ResourceRef& resource : parsed->resources) {
                    built.loads[f.relative.generic_string()].insert(stemOf(resource.file));
                }
            }
        }
        for (const auto& [f, pack] : packs) {
            noteSlots(f, pack, built);
            noteTerrain(f, pack, built);
            if (stemOf(f.relative) == "interface" || stemOf(f.relative) == "interface patch") {
                noteWindows(pack, built);
            }
        }
        for (const Slot& slot : built.slots) {
            const auto own = built.textures.find({slot.pack, slot.chunk});
            if (own != built.textures.end()) {
                own->second.uses.insert(slot.use);
            }
        }
        return built;
    }();
    return out;
}

std::string tally(const std::map<std::string, size_t>& counts)
{
    std::ostringstream out;
    for (const auto& [what, count] : counts) {
        out << what << " " << count << "; ";
    }
    return out.str();
}

} // namespace

namespace {

/// Per use: the formats, and the chains whole, of the top level alone, or short.
struct UseTable
{
    std::map<Use, std::map<std::string, size_t>> formats;
    std::map<Use, std::map<std::string, size_t>> chains;
    size_t unused = 0;
    u32 smallestSide = 1u << 30;
    u32 largestSide = 0;
    u32 widestRatio = 1;
    std::set<std::pair<u32, u32>> sizes;
    size_t notPowerOfTwo = 0;
};

UseTable useTable(const Installation& all)
{
    UseTable out;
    for (const auto& [key, texture] : all.textures) {
        const std::string chain = texture.levels == texture.full ? "whole"
                                  : texture.levels == 1          ? "top alone"
                                                                 : "short";
        for (const Use use : texture.uses) {
            ++out.formats[use][image::pixelFormatName(texture.format)];
            ++out.chains[use][chain];
        }
        out.unused += texture.uses.empty() ? 1 : 0;
        const u32 small = std::min(texture.width, texture.height);
        const u32 large = std::max(texture.width, texture.height);
        out.smallestSide = std::min(out.smallestSide, small);
        out.largestSide = std::max(out.largestSide, large);
        out.widestRatio = std::max(out.widestRatio, large / small);
        out.sizes.emplace(texture.width, texture.height);
        out.notPowerOfTwo += std::has_single_bit(texture.width) && std::has_single_bit(texture.height) ? 0 : 1;
    }
    return out;
}

using Counts = std::map<std::string, size_t>;

} // namespace

TEST_CASE("the sizes, formats and counts of levels of the textures by their use", "[texture][research][game]")
{
    const UseTable table = useTable(installation());
    for (const auto& [use, counts] : table.formats) {
        WARN(useName(use) << ": " << tally(counts) << tally(table.chains.at(use)));
    }
    WARN("sizes " << table.sizes.size() << ", sides " << table.smallestSide << " to " << table.largestSide
                  << ", one side at most " << table.widestRatio << " times the other");
    CHECK(table.formats.at(Use::Colour) ==
          Counts{{"BC1 (DXT1)", 1944}, {"BC2 (DXT3)", 416}, {"BC3 (DXT5)", 188}, {"BGR8", 7}, {"BGRA8", 9}});
    CHECK(table.chains.at(Use::Colour) == Counts{{"whole", 2533}, {"top alone", 29}, {"short", 2}});
    CHECK(table.formats.at(Use::Normal) ==
          Counts{{"BC1 (DXT1)", 11}, {"BC2 (DXT3)", 68}, {"BC3 (DXT5)", 1449}, {"BGR8", 1}, {"BGRA8", 3}});
    CHECK(table.chains.at(Use::Normal) == Counts{{"whole", 1523}, {"top alone", 9}});
    CHECK(table.formats.at(Use::Mask) ==
          Counts{{"BC1 (DXT1)", 1167}, {"BC2 (DXT3)", 14}, {"BC3 (DXT5)", 33}, {"BGR8", 1}});
    CHECK(table.chains.at(Use::Mask) == Counts{{"whole", 1208}, {"top alone", 7}});
    CHECK(table.formats.at(Use::Specular) == Counts{{"BC1 (DXT1)", 1070}, {"BC2 (DXT3)", 3}, {"BGR8", 1}});
    CHECK(table.chains.at(Use::Specular) == Counts{{"whole", 1067}, {"top alone", 7}});
    CHECK(table.formats.at(Use::Reflection) == Counts{{"BC1 (DXT1)", 3}});
    CHECK(table.formats.at(Use::Terrain) ==
          Counts{{"BC1 (DXT1)", 125}, {"BC2 (DXT3)", 15}, {"BC3 (DXT5)", 194}, {"BGRA8", 15}});
    CHECK(table.chains.at(Use::Terrain) == Counts{{"whole", 349}});
    CHECK_FALSE(table.formats.contains(Use::Interface));
    CHECK(table.unused == 308);
    CHECK(table.sizes.size() == 38);
    CHECK(table.smallestSide == 8);
    CHECK(table.largestSide == 2048);
    CHECK(table.widestRatio == 8);
    CHECK(table.notPowerOfTwo == 0);
    // what the edit offers is what the census holds, use by use
    for (const Use use : {Use::Colour, Use::Normal, Use::Mask, Use::Specular, Use::Reflection, Use::Terrain}) {
        const lab::TextureUse same = static_cast<lab::TextureUse>(use);
        std::set<std::string> offered;
        for (const image::PixelFormat format : lab::heldFormats(same)) {
            offered.insert(image::pixelFormatName(format));
        }
        std::set<std::string> held;
        for (const auto& [format, count] : table.formats.at(use)) {
            held.insert(format);
        }
        INFO(useName(use));
        CHECK(offered == held);
        CHECK(lab::holdsTopLevelAlone(same) == table.chains.at(use).contains("top alone"));
        CHECK(std::string(lab::textureUseName(same)).starts_with(std::string(useName(use)).substr(0, 4)));
    }
    CHECK(lab::sizeRefusal(table.smallestSide, table.smallestSide).empty());
    CHECK(lab::sizeRefusal(table.largestSide, table.largestSide / table.widestRatio).empty());
}

TEST_CASE("a cube map and an interface picture against a texture record", "[texture][research][game]")
{
    const Installation& all = installation();
    CHECK(all.fieldSets.at("(61,0,65,0)") == Counts{{"20,21,19,1", 6893}});
    CHECK(all.payloadSets.at("(61,0,65,0)") == Counts{{"20,21", 6893}});
    CHECK(all.fieldSets.at("(153,0,65,0)") == Counts{{"20,21,19,1", 13}});
    CHECK(all.payloadSets.at("(153,0,65,0)") == Counts{{"20,21", 13}});
    CHECK(all.fieldSets.at("(152,0,65,0)") == Counts{{"20,21,32,33,19,1", 199}});
    CHECK(all.fieldSets.at("(118,0,65,0)") == Counts{{"20,21,32,33,19,1", 53}});
    CHECK(all.fieldSets.at("(119,0,65,0)") == Counts{{"20,21,32,33,40,43,44,19,1", 35}});
    for (const char* flag : {"(152,0,65,0)", "(118,0,65,0)", "(119,0,65,0)"}) {
        CHECK(all.payloadSets.at(flag).size() == 1);
        CHECK(all.payloadSets.at(flag).begin()->first == "30");
    }
    size_t whole = 0;
    for (const std::string& cube : all.cubeFaces) {
        whole += cube.find("BC1 (DXT1)") != std::string::npos && cube.ends_with("six equal chains") ? 1 : 0;
    }
    CHECK(whole == 13);
    WARN("pictures the windows name with a chunk, by class: " << tally(all.pictureRefs));
    CHECK(all.pictureRefs.at("152") == 4811);
    CHECK(all.pictureRefs.at("118") == 466);
    CHECK_FALSE(all.pictureRefs.contains("119"));
    CHECK(all.pictureRefs.at("none") == 119);
}

TEST_CASE("what a texture record added to a pack needs", "[texture][research][game]")
{
    const Installation& all = installation();
    std::map<std::string, size_t> items;
    std::map<std::pair<std::string, std::string>, std::vector<u32>> indices; // pack, namespace -> indices
    std::map<std::pair<std::string, std::string>, size_t> names;             // pack, name in lower case
    for (const auto& [key, texture] : all.textures) {
        ++items[std::to_string(texture.item)];
        const size_t close = key.second.find(']');
        const size_t slash = key.second.rfind('\\');
        REQUIRE(close != std::string::npos);
        REQUIRE(slash != std::string::npos);
        indices[{key.first, key.second.substr(0, close + 1)}].push_back(
            static_cast<u32>(std::stoul(key.second.substr(slash + 1))));
        ++names[{key.first, str::toLower(texture.name)}];
    }
    size_t gaps = 0;
    size_t fromZero = 0;
    for (auto& [ns, list] : indices) {
        std::sort(list.begin(), list.end());
        gaps += list.back() + 1 != list.size() ? 1 : 0;
        fromZero += list.front() == 0 ? 1 : 0;
    }
    size_t doubled = 0;
    for (const auto& [name, count] : names) {
        doubled += count > 1 ? 1 : 0;
    }
    CHECK(items == Counts{{"26", 6893}});
    CHECK(indices.size() == 477);
    CHECK(gaps == 323);
    CHECK(fromZero == 384);
    CHECK(doubled == 247);
}

namespace {

bool isSystemPack(const std::string& pack)
{
    const std::string stem = stemOf(pack);
    return stem == "system" || stem == "system content1" || stem == "system content2";
}

bool namesSystemPack(const std::set<std::string>& packs)
{
    return packs.contains("system") || packs.contains("system content1") || packs.contains("system content2") ||
           packs.contains("interface");
}

} // namespace

TEST_CASE("where a slot of a material finds its texture against the packs a map loads", "[texture][research][game]")
{
    const Installation& all = installation();
    Counts where;
    Counts pairs;
    for (const Slot& slot : all.slots) {
        const auto held = all.holders.find(slot.chunk);
        const bool own = held != all.holders.end() &&
                         std::find(held->second.begin(), held->second.end(), slot.pack) != held->second.end();
        if (own || held == all.holders.end()) {
            ++where[own ? "own pack" : "no pack"];
            continue;
        }
        const bool system = std::any_of(held->second.begin(), held->second.end(), isSystemPack);
        ++where[system ? "a system pack" : "another pack"];
        for (const auto& [map, packs] : all.loads) {
            const bool loaded = std::any_of(held->second.begin(), held->second.end(),
                                            [&](const std::string& pack) { return packs.contains(stemOf(pack)); });
            pairs[system ? "system" : loaded ? "loaded" : "not loaded"] += packs.contains(stemOf(slot.pack)) ? 1 : 0;
        }
    }
    const size_t namingSystem =
        std::count_if(all.loads.begin(), all.loads.end(), [](const auto& map) { return namesSystemPack(map.second); });
    WARN("slots " << all.slots.size() << ": " << tally(where) << "; map and slot pairs: " << tally(pairs));
    CHECK(all.slots.size() == 8660);
    CHECK(where.at("own pack") == 7031);
    CHECK(where.at("no pack") == 220);
    CHECK(where.at("a system pack") == 1374);
    CHECK(where.at("another pack") == 35);
    CHECK(pairs == Counts{{"loaded", 41}, {"not loaded", 40}, {"system", 3321}});
    CHECK(all.loads.size() == 37);
    CHECK(namingSystem == 0);
}

TEST_CASE("the normal maps of the game stored without an alpha", "[texture][research][game]")
{
    const Installation& all = installation();
    std::vector<std::string> plain;
    for (const auto& [key, texture] : all.textures) {
        const bool alpha = texture.format == image::PixelFormat::Bc2 || texture.format == image::PixelFormat::Bc3 ||
                           texture.format == image::PixelFormat::Bgra8;
        if (texture.uses.contains(Use::Normal) && !alpha) {
            plain.push_back(str::format("{} {} {} {}", key.first, key.second, texture.name,
                                        image::pixelFormatName(texture.format)));
        }
    }
    std::string listed;
    for (const std::string& line : plain) {
        listed += "\n" + line;
    }
    WARN("normal maps without an alpha:" << listed);
    CHECK(plain.size() == 12);
}
