// The point lights of the maps against the templates they are placed from:
// the light block of field 3080 of an entity of (4,33,70,0) against field 70
// of a template of (7,33,70,0), and the other fields every light carries.

#include "edit_builders.hpp"
#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/lab/edit_session.hpp>
#include <th/map/map.hpp>
#include <th/map/map_file.hpp>
#include <th/map/template_index.hpp>
#include <th/render/map_edit.hpp>
#include <th/render/map_markers.hpp>
#include <th/render/map_scene.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

constexpr std::array<u8, 4> kLightClass = {4, 33, 70, 0};
constexpr std::array<u8, 4> kLightTemplateClass = {7, 33, 70, 0};

std::vector<ContentFile> filesOf(const std::filesystem::path& root, ContentKind kind)
{
    std::vector<ContentFile> out;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == kind) {
            out.push_back(f);
        }
    }
    std::sort(out.begin(), out.end(), [](const ContentFile& a, const ContentFile& b) {
        return a.relative.generic_string() < b.relative.generic_string();
    });
    return out;
}

Bytes bytesOf(ByteSpan file, const container::Entry& entry)
{
    const ByteSpan span = file.subspan(static_cast<size_t>(entry.offset()), static_cast<size_t>(entry.size()));
    return Bytes(span.begin(), span.end());
}

/// One copy of a light template: the pack, the name and field 70.
struct LightTemplate
{
    std::string pack;
    std::string name;
    Bytes block;
};

/// Every record of (7,33,70,0) of the packs, by its global id (field 22), in
/// the order of the packs by path.
std::map<u32, std::vector<LightTemplate>> lightTemplates(const std::filesystem::path& root, size_t& packs)
{
    std::map<u32, std::vector<LightTemplate>> out;
    std::set<std::string> holding;
    for (const ContentFile& f : filesOf(root, ContentKind::ResourcePack)) {
        Result<container::Pack> pack = container::Pack::open(f.path);
        REQUIRE(pack);
        const ByteSpan bytes = pack->bytes();
        for (const container::Entry& item : pack->topList().entries) {
            for (const container::AssetRecord& record : container::recordsInItem(bytes, item)) {
                const container::Entry* id = record.record.list.find(22);
                const container::Entry* block = record.record.list.find(70);
                if (record.record.flag != kLightTemplateClass || id == nullptr || block == nullptr) {
                    continue;
                }
                out[container::readU32(bytes, *id)].push_back(
                    {f.relative.generic_string(), record.name, bytesOf(bytes, *block)});
                holding.insert(f.relative.generic_string());
            }
        }
    }
    packs = holding.size();
    return out;
}

/// One light of a map: where it is, its fields and its block.
struct PlacedLight
{
    std::string map;
    u32 templateId = 0xFFFFFFFFu;
    bool templateField = false;
    Bytes block;
    std::map<u32, Bytes> fields;
};

std::vector<PlacedLight> placedLights(const std::filesystem::path& root)
{
    std::vector<PlacedLight> out;
    for (const ContentFile& f : filesOf(root, ContentKind::Map)) {
        Result<Bytes> data = file::readAll(f.path);
        REQUIRE(data);
        const ByteSpan bytes(*data);
        Result<map::MapFileLayout> layout = map::readMapFileLayout(bytes);
        REQUIRE(layout);
        for (const container::Entry* groups : layout->main.findAll(map::mapItem::kObjectGroups)) {
            map::visitObjectGroups(
                bytes, *groups, [](const container::Record&) {},
                [&](const container::Record& record, const container::Entry&) {
                    if (record.flag != kLightClass) {
                        return;
                    }
                    PlacedLight light;
                    light.map = f.relative.filename().string();
                    for (const container::Entry& e : record.list.entries) {
                        light.fields[e.id] = bytesOf(bytes, e);
                    }
                    if (const container::Entry* id = record.list.find(11)) {
                        light.templateField = true;
                        light.templateId = container::readU32(bytes, *id);
                    }
                    if (const container::Entry* block = record.list.find(3080)) {
                        light.block = bytesOf(bytes, *block);
                    }
                    out.push_back(std::move(light));
                });
        }
    }
    return out;
}

/// The fields of a light block, by id: the bytes of each.
std::map<u32, Bytes> blockFields(const Bytes& block)
{
    std::map<u32, Bytes> out;
    std::optional<container::List> list = container::parseList(ByteSpan(block), Span{0, block.size()});
    if (!list) {
        return out;
    }
    for (const container::Entry& e : list->entries) {
        out[e.id] = bytesOf(ByteSpan(block), e);
    }
    return out;
}

/// How the blocks of the lights compare with the ones of their templates.
struct BlockCensus
{
    size_t lights = 0;
    size_t noTemplateField = 0; // field 11 absent
    size_t noTemplate = 0;      // field 11 0xFFFFFFFF
    size_t notALightTemplate = 0;
    size_t equal = 0;      // byte for byte one copy of the template
    size_t equalFirst = 0; // byte for byte the copy of the first pack by path
    size_t templateCopiesDiffer = 0;
    std::map<std::string, size_t> fieldDiffers; // "3024 differs", "3021 light only"
    std::map<size_t, size_t> differingFields;   // how many fields differ -> lights
};

/// The copy of the template whose block is nearest the light's: the fewest
/// fields that differ.
const LightTemplate* nearestCopy(const std::vector<LightTemplate>& copies, const std::map<u32, Bytes>& own)
{
    const LightTemplate* best = nullptr;
    size_t fewest = 0;
    for (const LightTemplate& copy : copies) {
        const std::map<u32, Bytes> theirs = blockFields(copy.block);
        size_t differ = 0;
        std::set<u32> ids;
        for (const auto& [id, bytes] : own) {
            ids.insert(id);
        }
        for (const auto& [id, bytes] : theirs) {
            ids.insert(id);
        }
        for (const u32 id : ids) {
            const auto a = own.find(id);
            const auto b = theirs.find(id);
            differ += a == own.end() || b == theirs.end() || a->second != b->second ? 1 : 0;
        }
        if (best == nullptr || differ < fewest) {
            best = &copy;
            fewest = differ;
        }
    }
    return best;
}

void countDifferences(const std::map<u32, Bytes>& own, const std::map<u32, Bytes>& theirs, BlockCensus& census)
{
    size_t differ = 0;
    std::set<u32> ids;
    for (const auto& [id, bytes] : own) {
        ids.insert(id);
    }
    for (const auto& [id, bytes] : theirs) {
        ids.insert(id);
    }
    for (const u32 id : ids) {
        const auto a = own.find(id);
        const auto b = theirs.find(id);
        if (a == own.end()) {
            ++census.fieldDiffers[str::format("{} template only", id)];
        } else if (b == theirs.end()) {
            ++census.fieldDiffers[str::format("{} light only", id)];
        } else if (a->second != b->second) {
            ++census.fieldDiffers[str::format("{} differs", id)];
        } else {
            continue;
        }
        ++differ;
    }
    ++census.differingFields[differ];
}

BlockCensus blockCensus(const std::vector<PlacedLight>& lights,
                        const std::map<u32, std::vector<LightTemplate>>& templates)
{
    BlockCensus census;
    for (const PlacedLight& light : lights) {
        ++census.lights;
        if (!light.templateField) {
            ++census.noTemplateField;
            continue;
        }
        if (light.templateId == 0xFFFFFFFFu) {
            ++census.noTemplate;
            continue;
        }
        const auto found = templates.find(light.templateId);
        if (found == templates.end()) {
            ++census.notALightTemplate;
            continue;
        }
        const std::vector<LightTemplate>& copies = found->second;
        const bool same = std::any_of(copies.begin(), copies.end(),
                                      [&](const LightTemplate& copy) { return copy.block == light.block; });
        census.equal += same ? 1 : 0;
        census.equalFirst += copies.front().block == light.block ? 1 : 0;
        census.templateCopiesDiffer +=
            std::any_of(copies.begin(), copies.end(),
                        [&](const LightTemplate& copy) { return copy.block != copies.front().block; })
                ? 1
                : 0;
        if (!same) {
            const std::map<u32, Bytes> own = blockFields(light.block);
            countDifferences(own, blockFields(nearestCopy(copies, own)->block), census);
        }
    }
    return census;
}

std::string countsText(const std::map<std::string, size_t>& counts)
{
    std::string out;
    for (const auto& [key, count] : counts) {
        out += str::format(" {}: {};", key, count);
    }
    return out;
}

/// Per field of the block: over the lights of one template, how many hold the
/// template's value, how many the value most of those lights hold when it is
/// not the template's, and how many distinct values the lights take.
struct SpreadCensus
{
    std::map<u32, size_t> templateValue; // lights holding the template's value
    std::map<u32, size_t> otherMajority; // (template, field) pairs whose lights mostly hold another value
    std::map<u32, size_t> pairs;         // (template, field) pairs with lights
    std::map<u32, size_t> singleValue;   // pairs whose lights all hold one value
    size_t anotherTemplatesBlock = 0;    // lights whose block is byte for byte another template's
    std::map<std::string, std::pair<size_t, size_t>> byMap; // equal, lights
    size_t byTemplate = 0;                                  // templates with lights
};

void spreadOfTemplate(const std::vector<const PlacedLight*>& group, const std::map<u32, Bytes>& theirs,
                      SpreadCensus& census)
{
    std::map<u32, std::map<Bytes, size_t>> values;
    for (const PlacedLight* light : group) {
        for (const auto& [id, bytes] : blockFields(light->block)) {
            ++values[id][bytes];
        }
    }
    for (const auto& [id, counts] : values) {
        ++census.pairs[id];
        census.singleValue[id] += counts.size() == 1 ? 1 : 0;
        const auto own = theirs.find(id);
        size_t atTemplate = 0;
        if (own != theirs.end()) {
            const auto found = counts.find(own->second);
            atTemplate = found == counts.end() ? 0 : found->second;
        }
        census.templateValue[id] += atTemplate;
        const auto most = std::max_element(counts.begin(), counts.end(),
                                           [](const auto& a, const auto& b) { return a.second < b.second; });
        census.otherMajority[id] += most->second > atTemplate ? 1 : 0;
    }
}

SpreadCensus spreadCensus(const std::vector<PlacedLight>& lights,
                          const std::map<u32, std::vector<LightTemplate>>& templates)
{
    SpreadCensus census;
    std::map<u32, std::vector<const PlacedLight*>> byTemplate;
    std::set<Bytes> blocks;
    for (const auto& [id, copies] : templates) {
        blocks.insert(copies.front().block);
    }
    for (const PlacedLight& light : lights) {
        byTemplate[light.templateId].push_back(&light);
        const Bytes& own = templates.at(light.templateId).front().block;
        census.anotherTemplatesBlock += light.block != own && blocks.count(light.block) != 0 ? 1 : 0;
        auto& [equal, count] = census.byMap[light.map];
        equal += light.block == own ? 1 : 0;
        ++count;
    }
    census.byTemplate = byTemplate.size();
    for (const auto& [id, group] : byTemplate) {
        spreadOfTemplate(group, blockFields(templates.at(id).front().block), census);
    }
    return census;
}

std::string spreadText(const SpreadCensus& census)
{
    std::string out;
    for (const auto& [id, pairs] : census.pairs) {
        out +=
            str::format("\n  {}: template value on {}, (template, field) pairs {}, one value {}, another value most "
                        "held {}",
                        id, census.templateValue.at(id), pairs, census.singleValue.at(id), census.otherMajority.at(id));
    }
    for (const auto& [name, counts] : census.byMap) {
        out += str::format("\n  {} {} of {}", name, counts.first, counts.second);
    }
    return out;
}

/// The values of the block over the lights of each template.
void checkSpread(const SpreadCensus& spread)
{
    // the lights holding the value of their template, per field
    CHECK(spread.templateValue == std::map<u32, size_t>{{3020, 3198},
                                                        {3021, 2993},
                                                        {3022, 3121},
                                                        {3023, 3132},
                                                        {3024, 1299},
                                                        {3025, 2049},
                                                        {3026, 3428},
                                                        {3027, 764}});
    // of the 37 templates with lights, how many see most of them hold a value
    // other than the template's: the radius on 20, the colour on 11
    CHECK(spread.otherMajority ==
          std::map<u32, size_t>{
              {3020, 3}, {3021, 5}, {3022, 6}, {3023, 1}, {3024, 11}, {3025, 7}, {3026, 1}, {3027, 20}});
    CHECK(spread.anotherTemplatesBlock == 4);
}

} // namespace

TEST_CASE("the block of a point light against the block of its template", "[map][light][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    size_t packs = 0;
    const std::map<u32, std::vector<LightTemplate>> templates = lightTemplates(root, packs);
    size_t records = 0;
    for (const auto& [id, copies] : templates) {
        records += copies.size();
    }
    const std::vector<PlacedLight> lights = placedLights(root);
    const BlockCensus census = blockCensus(lights, templates);
    std::string differing;
    for (const auto& [count, n] : census.differingFields) {
        differing += str::format(" {} fields: {};", count, n);
    }
    const SpreadCensus spread = spreadCensus(lights, templates);
    WARN("light templates: " << records << " records, " << templates.size() << " ids, " << packs << " packs; lights "
                             << census.lights << ", equal " << census.equal
                             << "\nfields:" << countsText(census.fieldDiffers) << "\nper light:" << differing
                             << "\nanother template's block " << spread.anotherTemplatesBlock << spreadText(spread));
    // 51 records of (7,33,70,0) in 17 packs, 45 global ids; the copies of one
    // id hold one block
    CHECK(records == 51);
    CHECK(templates.size() == 45);
    CHECK(packs == 17);
    CHECK(census.templateCopiesDiffer == 0);
    // every light names a light template
    CHECK(census.lights == 3704);
    CHECK(census.noTemplateField == 0);
    CHECK(census.noTemplate == 0);
    CHECK(census.notALightTemplate == 0);
    CHECK(spread.byTemplate == 37);
    // the block of a light is its template's byte for byte on 327 lights; the
    // rest differ in 1 to 8 of its fields, the shape kept: no light carries a
    // field its template lacks, 22 leave out one it has
    CHECK(census.equal == 327);
    CHECK(census.fieldDiffers == std::map<std::string, size_t>{{"3020 differs", 506},
                                                               {"3021 differs", 710},
                                                               {"3021 template only", 1},
                                                               {"3022 differs", 583},
                                                               {"3023 differs", 572},
                                                               {"3024 differs", 2405},
                                                               {"3025 differs", 1636},
                                                               {"3025 template only", 19},
                                                               {"3026 differs", 94},
                                                               {"3026 template only", 2},
                                                               {"3027 differs", 2940}});
    CHECK(census.differingFields ==
          std::map<size_t, size_t>{{1, 564}, {2, 992}, {3, 1022}, {4, 378}, {5, 216}, {6, 174}, {7, 30}, {8, 1}});
    checkSpread(spread);
}

namespace {

/// The other fields of the lights: who carries them and the values.
struct OtherFields
{
    std::map<u32, size_t> present;
    std::map<u32, std::map<std::string, size_t>> values; // the small ones by hex
    size_t identity = 0;                                 // 21 the identity
    size_t aboutY = 0;                                   // 21 a turn about y alone
    size_t navAgrees = 0;                                // 22 and 23 twice x and z rounded down
    size_t navPairs = 0;
};

std::string hexOf(const Bytes& bytes)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (const u8 byte : bytes) {
        out.push_back(kDigits[byte >> 4]);
        out.push_back(kDigits[byte & 15]);
    }
    return out;
}

/// Field 21 against the identity and a turn about y alone, fields 22 and 23
/// against the position.
void countTurnAndCell(const PlacedLight& light, OtherFields& out)
{
    const auto rotation = light.fields.find(21);
    if (rotation != light.fields.end() && rotation->second.size() == 16) {
        Quat q;
        std::memcpy(&q, rotation->second.data(), 16);
        out.identity += q.x == 0.0f && q.y == 0.0f && q.z == 0.0f && q.w == 1.0f ? 1 : 0;
        out.aboutY += q.x == 0.0f && q.z == 0.0f ? 1 : 0;
    }
    const auto position = light.fields.find(20);
    const auto x = light.fields.find(22);
    const auto z = light.fields.find(23);
    if (position == light.fields.end() || x == light.fields.end() || z == light.fields.end()) {
        return;
    }
    Vec3 p;
    std::memcpy(&p, position->second.data(), 12);
    i32 cx = 0;
    i32 cz = 0;
    std::memcpy(&cx, x->second.data(), 4);
    std::memcpy(&cz, z->second.data(), 4);
    ++out.navPairs;
    out.navAgrees +=
        cx == static_cast<i32>(std::floor(2.0 * p.x)) && cz == static_cast<i32>(std::floor(2.0 * p.z)) ? 1 : 0;
}

OtherFields otherFields(const std::vector<PlacedLight>& lights)
{
    OtherFields out;
    for (const PlacedLight& light : lights) {
        for (const auto& [id, bytes] : light.fields) {
            ++out.present[id];
            if (bytes.size() <= 16 && id != 10 && id != 11 && id != 22 && id != 23) {
                ++out.values[id][hexOf(bytes)];
            }
        }
        countTurnAndCell(light, out);
    }
    return out;
}

/// The template index of the installation, built once for the run and kept
/// between runs in the temp folder.
const map::TemplateIndex& installationIndex(const std::filesystem::path& root)
{
    static std::unique_ptr<map::TemplateIndex> index;
    if (!index) {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "towerheart_render";
        std::filesystem::create_directories(dir);
        Result<map::TemplateIndex> built = map::TemplateIndex::buildCached(filesOf(root, ContentKind::ResourcePack),
                                                                           dir / "map_objects_templates.bin");
        REQUIRE(built);
        index = std::make_unique<map::TemplateIndex>(std::move(*built));
    }
    return *index;
}

/// The lights whose template the index of the installation finds as a record
/// of another class than (7,33,70,0).
size_t lightsTheIndexResolvesElsewhere(const std::filesystem::path& root, const std::vector<PlacedLight>& lights)
{
    const map::TemplateIndex& index = installationIndex(root);
    size_t out = 0;
    for (const PlacedLight& light : lights) {
        const map::ObjectTemplate* found = index.find(light.templateId);
        out += found == nullptr || found->flag != kLightTemplateClass ? 1 : 0;
    }
    return out;
}

} // namespace

TEST_CASE("the fields a point light carries besides its block", "[map][light][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::vector<PlacedLight> lights = placedLights(root);
    const OtherFields other = otherFields(lights);
    std::string text;
    for (const auto& [id, count] : other.present) {
        text += str::format("\n  {}: {}", id, count);
        const auto values = other.values.find(id);
        if (values != other.values.end() && values->second.size() <= 3) {
            for (const auto& [hex, n] : values->second) {
                text += str::format(" {}x{}", hex, n);
            }
        }
    }
    WARN("identity " << other.identity << ", about y " << other.aboutY << ", nav agrees " << other.navAgrees << " of "
                     << other.navPairs << text);
    CHECK(lights.size() == 3704);
    CHECK(other.present == std::map<u32, size_t>{{10, 3704},
                                                 {11, 3704},
                                                 {12, 163},
                                                 {20, 3704},
                                                 {21, 3704},
                                                 {22, 2915},
                                                 {23, 2918},
                                                 {24, 2891},
                                                 {28, 2},
                                                 {29, 299},
                                                 {40, 3704},
                                                 {41, 457},
                                                 {42, 3629},
                                                 {3080, 3704},
                                                 {3081, 3}});
    // a turn of its own on every light, none the identity; about y alone on 3 686
    CHECK(other.identity == 0);
    CHECK(other.aboutY == 3686);
    CHECK(other.values.at(21).size() == 3481);
    CHECK(other.navAgrees == 2875);
    CHECK(other.navPairs == 2914);
    CHECK(other.values.at(24).at("7f000000") == 1705);
    CHECK(other.values.at(40).at("00") == 3704);
    CHECK(other.values.at(42).at("01") == 3629);
    CHECK(other.values.at(3081).at("01") == 3);
    // 71303362 (Light- Normal) is also the id of the owl of the other pack of
    // pack id 17, and the index finds the owl for its 50 lights
    CHECK(lightsTheIndexResolvesElsewhere(root, lights) == 50);
}

namespace {

/// The values of a light block read field by field, the way the map parser
/// reads field 3080 (a field left out keeps the default of the struct).
map::PointLight blockValues(const Bytes& block)
{
    map::PointLight out;
    const std::map<u32, Bytes> fields = blockFields(block);
    const auto number = [&](u32 id, auto& value) {
        const auto found = fields.find(id);
        if (found != fields.end() && found->second.size() >= sizeof(value)) {
            std::memcpy(&value, found->second.data(), sizeof(value));
        }
    };
    i32 effect = 0;
    i32 quadratic = 1;
    number(3020, effect);
    number(3021, out.effectSpeed);
    number(3022, out.effectValue);
    number(3023, quadratic);
    number(3024, out.color);
    number(3025, out.offset);
    number(3027, out.radius);
    out.effect = static_cast<map::LightEffect>(effect);
    out.quadratic = quadratic != 0;
    out.color &= 0xFFFFFFu;
    return out;
}

/// How many entities of the map before stand in the map after with the same
/// bytes, group by group and place by place.
size_t entitiesKept(const Bytes& beforeBytes, const map::Map& before, ByteSpan afterBytes, const map::Map& after)
{
    size_t kept = 0;
    for (size_t g = 0; g < before.groups.size(); ++g) {
        for (size_t e = 0; e < before.groups[g].entities.size(); ++e) {
            const Span a = before.groups[g].entities[e].span;
            const Span b = after.groups[g].entities[e].span;
            kept += std::equal(beforeBytes.begin() + static_cast<std::ptrdiff_t>(a.offset),
                               beforeBytes.begin() + static_cast<std::ptrdiff_t>(a.end),
                               afterBytes.begin() + static_cast<std::ptrdiff_t>(b.offset),
                               afterBytes.begin() + static_cast<std::ptrdiff_t>(b.end))
                        ? 1
                        : 0;
        }
    }
    return kept;
}

/// The light the session added, checked against the block of its template.
void checkAddedLight(const map::Entity& made, ByteSpan file, const map::ObjectTemplate& standard)
{
    CHECK(made.flag == kLightClass);
    CHECK(made.templateId == standard.id);
    CHECK(fieldIds(file, made.span) == std::vector<u32>{10, 11, 20, 21, 22, 23, 24, 40, 42, 3080});
    REQUIRE(made.hasLight);
    const map::PointLight values = blockValues(standard.lightBlock);
    CHECK(made.light.color == values.color);
    CHECK(made.light.radius == values.radius);
    CHECK(made.light.quadratic == values.quadratic);
    CHECK(made.light.effect == values.effect);
    CHECK(made.light.effectSpeed == values.effectSpeed);
    CHECK(made.light.effectValue == values.effectValue);
    CHECK(made.light.offset.y == values.offset.y);
    WARN(standard.name << ": colour " << values.color << ", radius " << values.radius << ", offset " << values.offset.y
                       << ", block " << standard.lightBlock.size() << " bytes");
}

} // namespace

TEST_CASE("a light added to the tower from its template is read back with the values of the template",
          "[lab][edit][light][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const std::filesystem::path scratch = scratchFolder("th_light_add");
    const map::TemplateIndex& index = installationIndex(root);
    const lab::TemplateLookup lookup = [&index](u32 id) { return lab::templateFacts(index, id); };
    Result<Bytes> tower = file::readAll(root / "Maps" / "Tower" / "Tower.omp");
    REQUIRE(tower);
    Result<map::Map> before = map::parseMap(*tower);
    REQUIRE(before);
    // 448, Point  Light - Standard of System.psp: the template of every light
    // of the tower
    const map::ObjectTemplate* standard = index.find(448);
    REQUIRE(standard != nullptr);
    CHECK(standard->flag == kLightTemplateClass);
    REQUIRE_FALSE(standard->lightBlock.empty());
    lab::EditSession session = sessionOf(*tower, "Maps/Tower/Tower.omp");
    session.setTemplateLookup(lookup);
    const lab::SessionEdit added = applied(session, *lab::parseEditRequest("add template=448 position=310.5,170,262"));
    CHECK(added.className == "class (4,33,70,0)");
    CHECK(added.request.newId == 33560316);
    Result<map::Map> after = map::parseMap(session.bytes());
    REQUIRE(after);
    REQUIRE(map::readMapFileLayout(session.bytes()));
    const map::Entity* made = entityOf(*after, 33560316);
    REQUIRE(made != nullptr);
    checkAddedLight(*made, session.bytes(), *standard);
    // the file parses whole and every other entity keeps its bytes
    CHECK(after->groups[0].entities.size() == before->groups[0].entities.size() + 1);
    CHECK(entitiesKept(*tower, *before, session.bytes(), *after) == 1042);
    // 2 165 278 -> 2 165 477 bytes
    CHECK(session.bytes().size() == tower->size() + 199);
    // the recipe replayed gives the same bytes
    Result<lab::SavedMod> saved = lab::saveAsMod(session, scratch / "mod", root);
    REQUIRE(saved);
    Result<lab::EditSession> again = lab::applyRecipeFile(saved->recipe, root, lookup);
    REQUIRE(again);
    CHECK(bytesOf(*again) == bytesOf(session));
    // the id of the light template Light- Normal and of the owl of the
    // other pack of pack id 17, which the index keeps: refused, both named
    Result<lab::SessionEdit> shared = session.apply(*lab::parseEditRequest("add template=71303362 position=1,2,3"));
    REQUIRE_FALSE(shared);
    const std::string& message = shared.error().message;
    CHECK(message.find("Light- Normal (7,33,70,0) in Env Halfling - Dungeon 2.prp") != std::string::npos);
    CHECK(message.find("owl (3,64,70,0) in Env Dwarf.prp") != std::string::npos);
    WARN(message);
    // the same for the id Light-Fire and the burned wheat share
    Result<lab::SessionEdit> fire = session.apply(*lab::parseEditRequest("add template=71303364 position=1,2,3"));
    REQUIRE_FALSE(fire);
    CHECK(fire.error().message.find("Light-Fire (97,70,70,0) in Env Halfling - Dungeon 2.prp") != std::string::npos);
    CHECK(fire.error().message.find("Wheat_burned (23,70,70,0) in Env Halfling.prp") != std::string::npos);
    // neither refusal changed the file
    CHECK(bytesOf(*again) == bytesOf(session));
}

namespace {

/// A standing light of the tower: 255.9, 26.6, 135.7, colour 79ab74, radius
/// 20, in the group TO_MISTRESS.
constexpr u32 kTowerLight = 33555612;

/// The bytes of field `field` of the record of entity `id` in `file`.
Bytes entityField(ByteSpan file, const map::Map& map, u32 id, u32 field)
{
    const map::Entity* entity = entityOf(map, id);
    REQUIRE(entity != nullptr);
    const std::optional<container::Record> record = container::parseRecord(file, entity->span);
    REQUIRE(record);
    const container::Entry* entry = record->list.find(field);
    REQUIRE(entry != nullptr);
    const ByteSpan bytes = file.subspan(static_cast<size_t>(entry->offset()), static_cast<size_t>(entry->size()));
    return Bytes(bytes.begin(), bytes.end());
}

/// The light the scene sheds for entity `id`, none when it sheds none.
const render::MapPointLight* sceneLight(const render::MapScene& scene, u32 id)
{
    const auto found = std::find_if(scene.lights.begin(), scene.lights.end(),
                                    [id](const render::MapPointLight& light) { return light.entityId == id; });
    return found == scene.lights.end() ? nullptr : &*found;
}

/// Whether the scene draws a marker for entity `id`.
bool hasMarker(const render::MapScene& scene, u32 id)
{
    return std::any_of(scene.markers.batches.begin(), scene.markers.batches.end(),
                       [id](const render::MapMarkerBatch& batch) {
                           return std::any_of(batch.markers.begin(), batch.markers.end(),
                                              [id](const render::MapMarker& marker) { return marker.entityId == id; });
                       });
}

/// Where the scene puts the light marker of entity `id`; the origin when it
/// puts none.
glm::vec3 markerAt(const render::MapScene& scene, u32 id)
{
    for (const render::MapMarkerBatch& batch : scene.markers.batches) {
        if (batch.kind != render::MarkerKind::PointLight) {
            continue;
        }
        for (size_t i = 0; i < batch.markers.size(); ++i) {
            if (batch.markers[i].entityId == id) {
                return glm::vec3(batch.transforms[i][3]);
            }
        }
    }
    return glm::vec3(0.0f);
}

/// The tower, its parsed map and the scene built from it, with an edit
/// session over the file.
struct TowerLights
{
    Bytes bytes;
    map::Map before;
    render::MapScene scene;
    lab::EditSession session;
};

TowerLights towerLights(const std::filesystem::path& root)
{
    Result<Bytes> tower = file::readAll(root / "Maps" / "Tower" / "Tower.omp");
    REQUIRE(tower);
    Result<map::Map> before = map::parseMap(*tower);
    REQUIRE(before);
    // no pack read: every entity is drawn by its marker, as the window draws
    // one whose model it does not find
    render::MapScene scene = render::buildMapScene(*before);
    scene.markers = render::buildMapMarkers(*before, scene.objects);
    render::numberMapPicks(scene);
    lab::EditSession session = sessionOf(*tower, "Maps/Tower/Tower.omp");
    return TowerLights{std::move(*tower), std::move(*before), std::move(scene), std::move(session)};
}

/// The map the session holds after its last edit.
map::Map parsedAfter(const lab::EditSession& session)
{
    Result<map::Map> after = map::parseMap(session.bytes());
    REQUIRE(after);
    REQUIRE(map::readMapFileLayout(session.bytes()));
    return std::move(*after);
}

} // namespace

TEST_CASE("a light of the tower copied carries its light block byte for byte and the scene lights it",
          "[lab][edit][light][game]")
{
    TowerLights tower = towerLights(gameRootOrSkip());
    const size_t lights = tower.scene.lights.size();
    CHECK(lights == 102);
    const render::MapPointLight* source = sceneLight(tower.scene, kTowerLight);
    REQUIRE(source != nullptr);
    const render::ScenePointLight look = source->light;
    const lab::SessionEdit copied = applied(tower.session, *lab::parseEditRequest("copy entity=33555612"));
    const u32 copy = copied.request.newId;
    CHECK(copy == 33560316);
    const map::Map after = parsedAfter(tower.session);
    CHECK(entityField(tower.session.bytes(), after, copy, 3080) ==
          entityField(tower.bytes, tower.before, kTowerLight, 3080));
    CHECK(entitiesKept(tower.bytes, tower.before, tower.session.bytes(), after) == 1042);
    // the scene follows the copy without a build: one light more, where the
    // original sheds its own and with its colour and fall off
    REQUIRE(render::updateMapScene(tower.scene, after, render::MapEntityChange::Added, copy, kTowerLight));
    CHECK(tower.scene.lights.size() == lights + 1);
    const render::MapPointLight* made = sceneLight(tower.scene, copy);
    REQUIRE(made != nullptr);
    CHECK(made->light.position == look.position);
    CHECK(made->light.color == look.color);
    CHECK(made->light.attenuation == look.attenuation);
    CHECK(hasMarker(tower.scene, copy));
}

TEST_CASE("a light of the tower moved keeps its block and the scene light goes with it", "[lab][edit][light][game]")
{
    TowerLights tower = towerLights(gameRootOrSkip());
    const size_t lights = tower.scene.lights.size();
    const render::MapPointLight* source = sceneLight(tower.scene, kTowerLight);
    REQUIRE(source != nullptr);
    const render::ScenePointLight look = source->light;
    const map::Entity* standing = entityOf(tower.before, kTowerLight);
    REQUIRE(standing != nullptr);
    std::ignore = applied(tower.session, *lab::parseEditRequest("entity=33555612 position 245.5, 26.6, 160.25"));
    const map::Map after = parsedAfter(tower.session);
    const map::Entity* moved = entityOf(after, kTowerLight);
    REQUIRE(moved != nullptr);
    CHECK(moved->position.x == 245.5f);
    CHECK(moved->position.z == 160.25f);
    CHECK(entityField(tower.session.bytes(), after, kTowerLight, 3080) ==
          entityField(tower.bytes, tower.before, kTowerLight, 3080));
    CHECK(entitiesKept(tower.bytes, tower.before, tower.session.bytes(), after) == 1041);
    REQUIRE(render::updateMapScene(tower.scene, after, render::MapEntityChange::Moved, kTowerLight));
    CHECK(tower.scene.lights.size() == lights);
    const render::MapPointLight* light = sceneLight(tower.scene, kTowerLight);
    REQUIRE(light != nullptr);
    // the light stands above the entity by the offset of its block, as before
    CHECK(light->light.position.x == 245.5f);
    CHECK(light->light.position.z == 160.25f);
    CHECK(light->light.position.y - moved->position.y == look.position.y - standing->position.y);
    CHECK(light->light.color == look.color);
    // and so does its marker
    CHECK(markerAt(tower.scene, kTowerLight) == light->light.position);
}

TEST_CASE("a light of the tower removed is gone from the file and from the scene", "[lab][edit][light][game]")
{
    TowerLights tower = towerLights(gameRootOrSkip());
    const size_t lights = tower.scene.lights.size();
    std::ignore = applied(tower.session, *lab::parseEditRequest("remove entity=33555612"));
    const map::Map after = parsedAfter(tower.session);
    CHECK(entityOf(after, kTowerLight) == nullptr);
    size_t entities = 0;
    for (const map::EntityGroup& group : after.groups) {
        entities += group.entities.size();
    }
    CHECK(entities == 1041);
    REQUIRE(render::updateMapScene(tower.scene, after, render::MapEntityChange::Removed, kTowerLight));
    CHECK(tower.scene.lights.size() == lights - 1);
    CHECK(sceneLight(tower.scene, kTowerLight) == nullptr);
    CHECK_FALSE(hasMarker(tower.scene, kTowerLight));
}

namespace {

/// One field of the light block of kTowerLight set by its walk in the
/// session of `tower`, the scene brought up to the file as a move of the
/// entity: the entity as the file holds it after.
map::Entity setLightField(TowerLights& tower, const std::string& walk, const std::string& value)
{
    const lab::SessionEdit edit =
        applied(tower.session, *lab::parseEditRequest("entity=33555612 " + walk + " " + value));
    CHECK(edit.request.field == walk);
    const map::Map after = parsedAfter(tower.session);
    REQUIRE(render::updateMapScene(tower.scene, after, render::MapEntityChange::Moved, kTowerLight));
    const map::Entity* entity = entityOf(after, kTowerLight);
    REQUIRE(entity != nullptr);
    REQUIRE(entity->hasLight);
    // the light of the scene is the one the file gives, and so is its marker
    const render::MapPointLight* light = sceneLight(tower.scene, kTowerLight);
    REQUIRE(light != nullptr);
    const render::ScenePointLight look = render::pointLightLook(*entity);
    CHECK(light->light.position == look.position);
    CHECK(light->light.color == look.color);
    CHECK(light->light.attenuation == look.attenuation);
    CHECK(markerAt(tower.scene, kTowerLight) == look.position);
    return *entity;
}

} // namespace

TEST_CASE("each field of the light block of a light of the tower is set by its walk and read back",
          "[lab][edit][light][game]")
{
    TowerLights tower = towerLights(gameRootOrSkip());
    const map::Entity* standing = entityOf(tower.before, kTowerLight);
    REQUIRE(standing != nullptr);
    const render::MapPointLight* shed = sceneLight(tower.scene, kTowerLight);
    REQUIRE(shed != nullptr);
    const render::ScenePointLight before = shed->light;
    // the falloff, the effect and the offset set below are not the ones the
    // light stands with
    REQUIRE(standing->light.quadratic);
    REQUIRE(standing->light.effect == map::LightEffect::None);
    REQUIRE(standing->light.offset.y != 5.0f);
    // the colour, red in the low byte, as #RRGGBB
    map::Entity lit = setLightField(tower, "3080/3024", "#00FF00");
    CHECK(lit.light.color == 0x00FF00u);
    CHECK(sceneLight(tower.scene, kTowerLight)->light.color != before.color);
    lit = setLightField(tower, "3080/3027", "40");
    CHECK(lit.light.radius == 40.0f);
    CHECK(sceneLight(tower.scene, kTowerLight)->light.attenuation != before.attenuation);
    lit = setLightField(tower, "3080/3023", "0");
    CHECK_FALSE(lit.light.quadratic);
    lit = setLightField(tower, "3080/3020", "2");
    CHECK(lit.light.effect == map::LightEffect::Fade);
    lit = setLightField(tower, "3080/3025", "0,5,0");
    CHECK(lit.light.offset.y == 5.0f);
    CHECK(sceneLight(tower.scene, kTowerLight)->light.position.y == standing->position.y + 5.0f);
    // the fields set in place: the file keeps its size, every other entity its bytes
    CHECK(tower.session.bytes().size() == tower.bytes.size());
    CHECK(entitiesKept(tower.bytes, tower.before, tower.session.bytes(), parsedAfter(tower.session)) == 1041);
    CHECK(tower.scene.lights.size() == 102);
}

TEST_CASE("a field of the light block that a light of the tower lacks is not put in", "[lab][edit][light][game]")
{
    TowerLights tower = towerLights(gameRootOrSkip());
    // 33555935 keeps no offset: one of the 19 lights of the installation
    // whose block leaves 3025 out
    constexpr u32 kBareLight = 33555935;
    const std::map<u32, Bytes> block = blockFields(entityField(tower.bytes, tower.before, kBareLight, 3080));
    REQUIRE(block.contains(3027));
    REQUIRE_FALSE(block.contains(3025));
    Result<lab::SessionEdit> offset = tower.session.apply(*lab::parseEditRequest("entity=33555935 3080/3025 0,5,0"));
    REQUIRE_FALSE(offset);
    CHECK(offset.error().message.find("3080/3025 lies below the record's own list") != std::string::npos);
    CHECK(tower.session.bytes().size() == tower.bytes.size());
    // a field the same block holds is set as on any light
    const lab::SessionEdit radius = applied(tower.session, *lab::parseEditRequest("entity=33555935 3080/3027 30"));
    CHECK(radius.request.field == "3080/3027");
    CHECK(tower.session.bytes().size() == tower.bytes.size());
    const map::Map after = parsedAfter(tower.session);
    const map::Entity* bare = entityOf(after, kBareLight);
    REQUIRE(bare != nullptr);
    CHECK(bare->light.radius == 30.0f);
}
