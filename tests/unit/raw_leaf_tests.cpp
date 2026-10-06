// The large raw leaves of the environment packs, walked to the full depth of
// the structure: every leaf of four kilobytes or more is a stream of a mesh,
// a texture level, a sound, an animation track or a bone table, or the XML
// text item 28 keeps. No pack of the game stores a baked light map; the
// terrain light map the shader names is a render target the game builds per
// frame from the point lights of the map. The [game] case walks the pack of
// one map, the [.sweep] case every environment pack of the installation.

#include "gl_fixture.hpp"

#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

using Flag = std::array<u8, 4>;

/// Where a large leaf was found: the class of the nearest record and the
/// field path inside it, or the id of the top item and the path when no
/// record encloses it.
struct LeafKey
{
    bool inRecord = false;
    Flag flag{};
    u32 item = 0;
    std::string path;

    bool operator<(const LeafKey& other) const
    {
        return std::tie(inRecord, flag, item, path) < std::tie(other.inRecord, other.flag, other.item, other.path);
    }
};

struct Census
{
    std::map<LeafKey, size_t> leaves;
    size_t total = 0;
};

constexpr u64 kLargeLeaf = 4096;

/// A list whose shape could not be the bytes of a texture or a vertex stream
/// read as one: ids unique, the first element right behind the header, the
/// offsets strictly increasing.
bool strictList(ByteSpan file, Span span, container::List& out)
{
    std::optional<container::List> list = container::parseList(file, span);
    if (!list || list->empty()) {
        return false;
    }
    std::vector<const container::Entry*> order;
    std::set<u32> ids;
    for (const container::Entry& entry : list->entries) {
        if (!ids.insert(entry.id).second) {
            return false;
        }
        order.push_back(&entry);
    }
    std::sort(order.begin(), order.end(),
              [](const container::Entry* a, const container::Entry* b) { return a->offset() < b->offset(); });
    if (order.front()->offset() != list->dataBase) {
        return false;
    }
    for (size_t i = 1; i < order.size(); ++i) {
        if (order[i]->offset() <= order[i - 1]->offset()) {
            return false;
        }
    }
    out = std::move(*list);
    return true;
}

/// Class bytes the records of the game carry.
bool recordFlag(const Flag& flag)
{
    constexpr u8 kTags[] = {0, 1, 65, 70, 113, 115, 161};
    return std::find(std::begin(kTags), std::end(kTags), flag[2]) != std::end(kTags) && (flag[3] == 0 || flag[3] == 4);
}

void walk(ByteSpan file, Span span, LeafKey key, Census& census)
{
    if (span.size() > 5) {
        Flag flag{file[static_cast<size_t>(span.offset)], file[static_cast<size_t>(span.offset) + 1],
                  file[static_cast<size_t>(span.offset) + 2], file[static_cast<size_t>(span.offset) + 3]};
        container::List inner;
        if (recordFlag(flag) && strictList(file, Span{span.offset + 4, span.end}, inner)) {
            for (const container::Entry& entry : inner.entries) {
                LeafKey child;
                child.inRecord = true;
                child.flag = flag;
                child.item = key.item;
                child.path = std::to_string(entry.id);
                walk(file, entry.data, child, census);
            }
            return;
        }
    }
    container::List list;
    if (strictList(file, span, list)) {
        for (const container::Entry& entry : list.entries) {
            LeafKey child = key;
            child.path = key.path.empty() ? std::to_string(entry.id) : key.path + "/" + std::to_string(entry.id);
            walk(file, entry.data, child, census);
        }
        return;
    }
    if (span.size() >= kLargeLeaf) {
        ++census.leaves[key];
        ++census.total;
    }
}

Result<Census> censusOf(const std::filesystem::path& pack)
{
    Result<Bytes> bytes = file::readAll(pack);
    if (!bytes) {
        return bytes.error();
    }
    const ByteSpan file(*bytes);
    std::optional<container::List> top =
        container::parseList(file, Span{container::PackHeader::kSize, file.size() - 16});
    if (!top) {
        return Error("the top list of " + pack.filename().string() + " does not parse");
    }
    Census census;
    for (const container::Entry& entry : top->entries) {
        LeafKey key;
        key.item = entry.id;
        walk(file, entry.data, key, census);
    }
    return census;
}

/// The streams a large leaf is allowed to be.
bool knownStream(const LeafKey& key)
{
    if (!key.inRecord) {
        // the XML text of item 28, the editor's export of the pack
        return key.item == 28 && key.path == "12";
    }
    const Flag& f = key.flag;
    const bool mesh = f == Flag{53, 0, 65, 0};
    const bool mipLevel = f == Flag{36, 0, 65, 0};
    const bool sound = f == Flag{0, 0, 161, 0};
    const bool track = f == Flag{7, 0, 65, 0};
    const bool bones = f == Flag{75, 0, 65, 0} && key.path == "33/22";
    return mesh || mipLevel || sound || track || bones;
}

std::string describe(const LeafKey& key)
{
    std::string out = "item " + std::to_string(key.item) + " ";
    if (key.inRecord) {
        out += "class (" + std::to_string(key.flag[0]) + "," + std::to_string(key.flag[1]) + "," +
               std::to_string(key.flag[2]) + "," + std::to_string(key.flag[3]) + ") ";
    }
    return out + "path " + key.path;
}

void checkEnvironmentPack(const std::filesystem::path& pack, size_t& streams)
{
    const Result<Census> census = censusOf(pack);
    REQUIRE(census);
    for (const auto& [key, count] : census->leaves) {
        INFO(pack.filename().string() << ": " << describe(key) << " x" << count);
        CHECK(knownStream(key));
        streams += count;
    }
}

} // namespace

TEST_CASE("a large raw leaf of the environment pack of SlaveCamp is a known stream", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t streams = 0;
    checkEnvironmentPack(root / "Resources/Env Halfling - Work Camp.prp", streams);
    CHECK(streams > 100);
}

TEST_CASE("every large raw leaf of every environment pack is a known stream", "[.sweep][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    size_t packs = 0;
    size_t streams = 0;
    for (const ContentFile& content : ContentRoot(root).scan()) {
        if (content.kind != ContentKind::ResourcePack || content.path.filename().string().rfind("Env ", 0) != 0) {
            continue;
        }
        ++packs;
        checkEnvironmentPack(content.path, streams);
    }
    CHECK(packs == 29);
    CHECK(streams > 8000);
}
