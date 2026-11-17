// The textures of the installation as a texture edit meets them: every record
// written back with its own levels gives its pack byte for byte, the chains a
// picture is halved into have the sizes of the stored ones, and what else in a
// pack goes with the bytes of a texture. The measure of the encoder over every
// texture is a sweep.

#include "test_env.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/image/png.hpp>
#include <th/lab/edit.hpp>
#include <th/lab/texture_edit.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

struct Census
{
    size_t records = 0;
    size_t levels = 0;
    size_t punchThrough = 0;
    size_t paddedRows = 0;
    std::map<std::string, size_t> padding; // the bytes of a padded row, as hex
    std::map<i32, size_t> tails;
    std::map<size_t, std::set<i32>> tailsOfLevels; // hash of the level list -> tails
    std::vector<std::string> shortChains;
    size_t singleLevel = 0;
    size_t tgaNamed = 0;
    size_t tgaSingle = 0;
    /// (width, height, levels) -> the stored level sizes.
    std::map<std::tuple<u32, u32, size_t>, std::vector<std::pair<u32, u32>>> chains;
    size_t slots = 0;
    size_t slotsWithMore = 0;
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

/// Field 1 of a texture record: { 20 -> levels, 21 -> i32 tail }; the tail
/// and the bytes of the level list.
std::pair<i32, ByteSpan> tailAndLevels(ByteSpan file, const container::AssetRecord& record)
{
    const container::Entry* payload = record.record.list.find(1);
    REQUIRE(payload != nullptr);
    const std::optional<container::List> fields = container::parseList(file, *payload);
    REQUIRE(fields);
    const container::Entry* tail = fields->find(21);
    const container::Entry* levels = fields->find(20);
    REQUIRE(tail != nullptr);
    REQUIRE(levels != nullptr);
    return {container::readI32(file, *tail), file.subspan(levels->offset(), levels->size())};
}

void countPadding(ByteSpan file, const lab::TextureTarget& target, Census& census)
{
    if (image::isCompressed(target.format)) {
        return;
    }
    for (const image::StoredLevel& level : target.levels) {
        const u64 pitch = image::storedRowPitch(target.format, level.width);
        const u64 row = image::levelByteSize(target.format, level.width, 1);
        for (u32 y = 0; pitch != row && y < level.height; ++y) {
            ++census.paddedRows;
            std::string hex;
            for (u64 i = row; i < pitch; ++i) {
                const u8 byte = file[static_cast<size_t>(level.pixels.offset + y * pitch + i)];
                hex += "0123456789abcdef"[byte >> 4];
                hex += "0123456789abcdef"[byte & 15];
            }
            ++census.padding[hex];
        }
    }
}

void noteTarget(ByteSpan file, const container::AssetRecord& record, const lab::TextureTarget& target, Census& census)
{
    ++census.records;
    census.levels += target.levels.size();
    census.punchThrough += target.punchThrough ? 1 : 0;
    const auto [tail, levels] = tailAndLevels(file, record);
    ++census.tails[tail];
    census.tailsOfLevels[std::hash<std::string_view>{}(asText(levels))].insert(tail);
    const bool tga = str::endsWith(str::toLower(record.name), ".tga");
    census.tgaNamed += tga ? 1 : 0;
    if (target.levels.size() != fullChain(target.width, target.height)) {
        census.shortChains.push_back(record.chunk + " " + record.name);
        census.singleLevel += target.levels.size() == 1 ? 1 : 0;
        census.tgaSingle += tga && target.levels.size() == 1 ? 1 : 0;
    }
    std::vector<std::pair<u32, u32>> sizes;
    for (const image::StoredLevel& level : target.levels) {
        sizes.emplace_back(level.width, level.height);
    }
    census.chains[{target.width, target.height, target.levels.size()}] = std::move(sizes);
    countPadding(file, target, census);
}

/// Every reference of a material to a texture is a block {20 chunk, 21 name}
/// and holds nothing else.
void countSlots(ByteSpan file, const container::AssetRecord& record, Census& census)
{
    if (record.record.flag[1] != 6 || record.record.flag[2] != 65) {
        return;
    }
    for (const container::Entry& field : record.record.list.entries) {
        const std::optional<container::List> block =
            field.size() > 4 ? container::parseList(file, field) : std::nullopt;
        const container::Entry* chunk = block ? block->find(20) : nullptr;
        if (chunk == nullptr || chunk->size() < 5) {
            continue;
        }
        ++census.slots;
        census.slotsWithMore += block->size() != 2 || !block->has(21) ? 1 : 0;
    }
}

/// The records of one pack written back with their own levels: first blanked
/// (every level written as zeros, which has to change the file), then written
/// with the levels they held, which has to give the file back.
void rewritePack(const ContentFile& pack, Census& census)
{
    Result<container::Pack> opened = container::Pack::open(pack.path);
    REQUIRE(opened);
    const ByteSpan original = opened->bytes();
    Result<lab::EditableFile> file = lab::openEditable(Bytes(original.begin(), original.end()), "prp");
    REQUIRE(file);
    Bytes blank(original.begin(), original.end());
    std::vector<lab::TexturePlan> plans;
    for (const container::AssetRecord& record : opened->assetRecords()) {
        countSlots(original, record, census);
        if (record.record.flag != image::recordClass::kTexture) {
            continue;
        }
        INFO(pack.relative.generic_string() << " " << record.chunk);
        Result<lab::TextureTarget> target = lab::textureTarget(*file, record.chunk);
        REQUIRE(target);
        CHECK(target->record.offset == record.span.offset);
        noteTarget(original, record, *target, census);
        Result<image::Image> stored = image::loadTexture(record, original);
        REQUIRE(stored);
        Result<lab::TexturePlan> plan = lab::planTexture(*target, *stored);
        REQUIRE(plan);
        CHECK(plan->copied);
        lab::TexturePlan zeros = *plan;
        for (Bytes& level : zeros.levels) {
            std::fill(level.begin(), level.end(), u8{0});
        }
        lab::writeTexturePlan(blank, zeros);
        plans.push_back(std::move(*plan));
    }
    if (plans.empty()) {
        return;
    }
    CHECK_FALSE(std::equal(blank.begin(), blank.end(), original.begin(), original.end()));
    for (const lab::TexturePlan& plan : plans) {
        lab::writeTexturePlan(blank, plan);
    }
    INFO(pack.relative.generic_string());
    CHECK(std::equal(blank.begin(), blank.end(), original.begin(), original.end()));
}

/// A picture of every stored size halved into as many levels as the record
/// holds gives the sizes of the stored levels.
size_t checkChains(const Census& census)
{
    for (const auto& [key, sizes] : census.chains) {
        const auto [width, height, count] = key;
        image::Rgba8Picture top{width, height, Bytes(static_cast<size_t>(width) * height * 4, 0x80)};
        const std::vector<image::Rgba8Picture> chain = image::mipChain(std::move(top), count);
        REQUIRE(chain.size() == sizes.size());
        for (size_t i = 0; i < chain.size(); ++i) {
            INFO(width << "x" << height << " level " << i);
            CHECK(chain[i].width == sizes[i].first);
            CHECK(chain[i].height == sizes[i].second);
        }
    }
    return census.chains.size();
}

} // namespace

TEST_CASE("every texture of the installation written back with its own levels gives its pack", "[texture][game]")
{
    const std::filesystem::path root = gameRootOrSkip();
    Census census;
    size_t packs = 0;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == ContentKind::ResourcePack) {
            rewritePack(f, census);
            ++packs;
        }
    }
    size_t mixedTails = 0;
    for (const auto& [hash, tails] : census.tailsOfLevels) {
        mixedTails += tails.size() > 1 ? 1 : 0;
    }
    const size_t sizes = checkChains(census);
    WARN("packs " << packs << ", texture records " << census.records << ", levels " << census.levels
                  << ", DXT1 records using the texel that is not there " << census.punchThrough << ", short chains "
                  << census.shortChains.size() << " (one level " << census.singleLevel << "), named .tga "
                  << census.tgaNamed << " (one level " << census.tgaSingle << "), padded rows " << census.paddedRows
                  << ", level lists stored with more than one tail " << mixedTails << ", chain shapes " << sizes
                  << ", material slots " << census.slots << " (with more than 20, 21: " << census.slotsWithMore << ")");
    for (const auto& [tail, count] : census.tails) {
        WARN("tail " << tail << ": " << count);
    }
    for (const auto& [bytes, count] : census.padding) {
        WARN("padding " << bytes << ": " << count);
    }
    CHECK(census.records == 6893);
    CHECK(census.levels == 64862);
    CHECK(census.shortChains.size() == 56);
    CHECK(census.singleLevel == 54);
    CHECK(census.tgaNamed == 13);
    CHECK(census.tgaSingle == 13);
    CHECK(census.punchThrough == 20);
    CHECK(mixedTails == 17);
    CHECK(census.tails[0] == 6598);
    CHECK(census.tails[1] == 195);
    CHECK(census.tails[4] == 30);
    CHECK(census.tails[0x19001804] == 70);
    CHECK(census.slotsWithMore == 0);
}
