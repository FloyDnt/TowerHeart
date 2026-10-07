#include "geometry_builders.hpp"

#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/geometry/loader.hpp>
#include <th/project/animation_index.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace th;

namespace {

test::TrackOptions trackOf(std::string bone)
{
    test::TrackOptions track;
    track.bone = std::move(bone);
    track.positions = {{0, 0.0f, 0.0f, 0.0f}};
    track.rotations = {{0, 0, 0, false}};
    return track;
}

Bytes clipRecord(std::string chunk, std::string name, const std::vector<std::string>& bones)
{
    test::AnimationOptions options;
    options.chunk = std::move(chunk);
    options.name = std::move(name);
    for (const std::string& bone : bones) {
        options.tracks.push_back(trackOf(bone));
    }
    return test::animationRecord(options);
}

/// A skeleton of that many bones with those names; only the names matter to
/// the index.
geometry::Skeleton namedSkeleton(const std::vector<std::string>& names)
{
    geometry::Skeleton skeleton;
    for (const std::string& name : names) {
        geometry::Bone bone;
        bone.name = name;
        skeleton.bones.push_back(bone);
    }
    return skeleton;
}

std::filesystem::path makeRoot(const std::string& name)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Resources");
    std::filesystem::create_directories(root / "Maps");
    return root;
}

/// The four clips of the synthetic pack: one fully on skeleton A, one mostly
/// on A, one tiny, one fully on skeleton B.
Bytes clipsPack()
{
    return test::packOf({clipRecord("[TEST]ANIM\\0", "walk", {"Bone0", "Bone1", "Bone2", "Bone3", "Bone4"}),
                         clipRecord("[TEST]ANIM\\1", "reach", {"Bone0", "Bone1", "Bone2", "Elsewhere"}),
                         clipRecord("[TEST]ANIM\\2", "blink", {"Bone0", "Bone1"}),
                         clipRecord("[TEST]ANIM\\3", "crawl", {"Alien0", "Alien1", "Alien2"})},
                        "Clips");
}

project::Catalog catalogOf(const std::filesystem::path& root)
{
    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    return std::move(*catalog);
}

/// Every field the index cache round-trips, collapsed into few assertions so
/// the installation wide case stays cheap to run.
void checkSameIndex(const project::AnimationIndex& a, const project::AnimationIndex& b)
{
    REQUIRE(a.files() == b.files());
    REQUIRE(a.boneNames() == b.boneNames());
    REQUIRE(a.recordCount() == b.recordCount());
    REQUIRE(a.clips().size() == b.clips().size());
    std::string firstClip;
    for (size_t i = 0; i < a.clips().size() && firstClip.empty(); ++i) {
        const project::AnimationSignature& x = a.clips()[i];
        const project::AnimationSignature& y = b.clips()[i];
        if (x.chunk != y.chunk || x.name != y.name || x.file != y.file || x.tracks != y.tracks) {
            firstClip = x.chunk;
        }
    }
    INFO("clip " << firstClip);
    CHECK(firstClip.empty());
}

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// The skeleton of one model record of the installation, found by pack file
/// name and chunk so the test does not depend on catalog order.
geometry::Skeleton skeletonOf(const project::Catalog& catalog, project::PackCache& packs, const std::string& fileName,
                              const std::string& chunk)
{
    for (const project::AssetEntry& entry : catalog.assets()) {
        if (entry.kind == AssetKind::Model && entry.chunk == chunk && entry.file.filename() == fileName) {
            Result<std::shared_ptr<const container::Pack>> pack = packs.open(entry.file);
            REQUIRE(pack);
            const geometry::GeometryLoader loader(**pack);
            Result<geometry::Skeleton> skeleton = loader.loadSkeleton(chunk);
            REQUIRE(skeleton);
            return std::move(*skeleton);
        }
    }
    FAIL("no model " << chunk << " in " << fileName);
    return {};
}

} // namespace

TEST_CASE("a clip scores by the share of its tracks that find a bone", "[animations]")
{
    const std::filesystem::path root = makeRoot("th_anim_index_score");
    REQUIRE(file::writeAll(root / "Resources" / "Clips.prp", clipsPack()));
    const project::Catalog catalog = catalogOf(root);
    project::PackCache packs;

    Result<project::AnimationIndex> index = project::AnimationIndex::build(catalog, packs);
    REQUIRE(index);
    CHECK(index->files().size() == 1);
    CHECK(index->recordCount() == 4);
    CHECK(index->clips().size() == 4);

    const geometry::Skeleton a = namedSkeleton({"Bone0", "Bone1", "Bone2", "Bone3", "Bone4"});
    const geometry::Skeleton b = namedSkeleton({"Alien0", "Alien1", "Alien2"});

    // the walk drives every bone of A; the reach loses its one foreign track;
    // the blink is full but too small to say anything; the crawl fits B alone
    const std::vector<project::AnimationMatch> onA = index->match(a);
    REQUIRE(onA.size() == 2);
    CHECK(index->clips()[onA[0].clip].chunk == "[TEST]ANIM\\0");
    CHECK(onA[0].share == 1.0f);
    CHECK(onA[0].matched == 5);
    CHECK(onA[0].tracks == 5);
    CHECK(index->clips()[onA[1].clip].chunk == "[TEST]ANIM\\1");
    CHECK(onA[1].matched == 3);
    CHECK(onA[1].tracks == 4);
    CHECK(onA[1].share == 0.75f);

    const std::vector<project::AnimationMatch> onB = index->match(b);
    REQUIRE(onB.size() == 1);
    CHECK(index->clips()[onB[0].clip].chunk == "[TEST]ANIM\\3");
    CHECK(onB[0].share == 1.0f);

    // without the floor and the threshold everything scores, ties in chunk order
    const std::vector<project::AnimationMatch> all = index->match(a, 0.0f, 0, index->clips().size());
    REQUIRE(all.size() == 4);
    CHECK(index->clips()[all[0].clip].chunk == "[TEST]ANIM\\0");
    CHECK(index->clips()[all[1].clip].chunk == "[TEST]ANIM\\2");
    CHECK(index->clips()[all[2].clip].chunk == "[TEST]ANIM\\1");
    CHECK(index->clips()[all[3].clip].chunk == "[TEST]ANIM\\3");
    CHECK(all[3].share == 0.0f);

    const std::vector<project::AnimationMatch> capped = index->match(a, 0.0f, 0, 1);
    REQUIRE(capped.size() == 1);
    CHECK(index->clips()[capped[0].clip].chunk == "[TEST]ANIM\\0");

    std::filesystem::remove_all(root);
}

TEST_CASE("the animation index cache is written once and reused on the next build", "[animations]")
{
    const std::filesystem::path root = makeRoot("th_anim_index_cache");
    const std::filesystem::path packFile = root / "Resources" / "Clips.prp";
    REQUIRE(file::writeAll(packFile, clipsPack()));
    const std::filesystem::path cacheFile = root / "cache" / "animations.bin";
    project::PackCache packs;

    const project::Catalog catalog = catalogOf(root);
    Result<project::AnimationIndex> cold = project::AnimationIndex::buildCached(catalog, packs, cacheFile);
    REQUIRE(cold);
    CHECK_FALSE(cold->cacheStats().loaded);
    CHECK(cold->cacheStats().scanned == 1);
    CHECK(cold->cacheStats().reused == 0);
    CHECK(std::filesystem::exists(cacheFile));

    Result<project::AnimationIndex> warm = project::AnimationIndex::buildCached(catalog, packs, cacheFile);
    REQUIRE(warm);
    CHECK(warm->cacheStats().loaded);
    CHECK(warm->cacheStats().reused == 1);
    CHECK(warm->cacheStats().scanned == 0);
    checkSameIndex(*cold, *warm);

    // the same numbers as a build that never saw a cache
    Result<project::AnimationIndex> plain = project::AnimationIndex::build(catalog, packs);
    REQUIRE(plain);
    checkSameIndex(*plain, *warm);

    // a rewritten pack is read again and the cache carries the new records
    Bytes wider = test::packOf({clipRecord("[TEST]ANIM\\0", "walk", {"Bone0", "Bone1", "Bone2", "Bone3", "Bone4"}),
                                clipRecord("[TEST]ANIM\\7", "roll", {"Bone0", "Bone1", "Bone2"})},
                               "Clips");
    // the cache holds the pack as a mapping of its file, which cannot be
    // rewritten while it is held; dropping the cache lets the file go
    packs.clear();
    REQUIRE(file::writeAll(packFile, wider));
    const project::Catalog changed = catalogOf(root);
    Result<project::AnimationIndex> updated = project::AnimationIndex::buildCached(changed, packs, cacheFile);
    REQUIRE(updated);
    CHECK(updated->cacheStats().scanned == 1);
    CHECK(updated->recordCount() == 2);
    Result<project::AnimationIndex> again = project::AnimationIndex::buildCached(changed, packs, cacheFile);
    REQUIRE(again);
    CHECK(again->cacheStats().reused == 1);
    checkSameIndex(*updated, *again);

    std::filesystem::remove_all(root);
}

TEST_CASE("a damaged animation index cache falls back to a full pass", "[animations]")
{
    const std::filesystem::path root = makeRoot("th_anim_index_damaged");
    REQUIRE(file::writeAll(root / "Resources" / "Clips.prp", clipsPack()));
    const std::filesystem::path cacheFile = root / "cache" / "animations.bin";
    project::PackCache packs;

    const project::Catalog catalog = catalogOf(root);
    Result<project::AnimationIndex> cold = project::AnimationIndex::buildCached(catalog, packs, cacheFile);
    REQUIRE(cold);

    const u64 full = std::filesystem::file_size(cacheFile);
    for (const u64 cut : {u64{0}, u64{3}, u64{9}, full / 2, full - 1}) {
        Result<Bytes> raw = file::readAll(cacheFile);
        REQUIRE(raw);
        raw->resize(static_cast<size_t>(cut));
        REQUIRE(file::writeAll(cacheFile, *raw));

        INFO("truncated to " << cut << " of " << full << " bytes");
        Result<project::AnimationIndex> rebuilt = project::AnimationIndex::buildCached(catalog, packs, cacheFile);
        REQUIRE(rebuilt);
        CHECK_FALSE(rebuilt->cacheStats().loaded);
        CHECK(rebuilt->cacheStats().scanned == 1);
        checkSameIndex(*cold, *rebuilt);
    }

    // a cache written by another layout version is discarded, not misread
    {
        Result<Bytes> raw = file::readAll(cacheFile);
        REQUIRE(raw);
        REQUIRE(raw->size() > 8);
        (*raw)[4] = static_cast<u8>(project::kAnimationIndexCacheVersion + 1);
        REQUIRE(file::writeAll(cacheFile, *raw));

        Result<project::AnimationIndex> rebuilt = project::AnimationIndex::buildCached(catalog, packs, cacheFile);
        REQUIRE(rebuilt);
        CHECK_FALSE(rebuilt->cacheStats().loaded);
        checkSameIndex(*cold, *rebuilt);
    }

    std::filesystem::remove_all(root);
}

TEST_CASE("shared animations of the installation match the plan skeletons", "[animations][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path cacheFile =
        std::filesystem::temp_directory_path() / "th_anim_index_game" / "animations.bin";
    std::filesystem::remove_all(cacheFile.parent_path());

    Result<project::Catalog> catalog = project::Catalog::build(ContentRoot(root));
    REQUIRE(catalog);
    project::PackCache packs;

    const auto coldStart = std::chrono::steady_clock::now();
    Result<project::AnimationIndex> cold = project::AnimationIndex::buildCached(*catalog, packs, cacheFile);
    const auto coldMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - coldStart).count();
    REQUIRE(cold);
    CHECK_FALSE(cold->cacheStats().loaded);

    // 2 848 records in 118 files boil down to 1 867 distinct chunks; the
    // shared human set is a namespace of 75
    CHECK(cold->files().size() == 118);
    CHECK(cold->cacheStats().scanned == 118);
    CHECK(cold->recordCount() == 2'848);
    CHECK(cold->clips().size() == 1'867);
    const auto isHuman = [&](const project::AnimationSignature& clip) {
        return clip.chunk.rfind("[HUMAN_STANDARD]", 0) == 0;
    };
    CHECK(std::count_if(cold->clips().begin(), cold->clips().end(), isHuman) == 75);

    const auto warmStart = std::chrono::steady_clock::now();
    Result<project::AnimationIndex> warm = project::AnimationIndex::buildCached(*catalog, packs, cacheFile);
    const auto warmMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - warmStart).count();
    REQUIRE(warm);
    CHECK(warm->cacheStats().loaded);
    CHECK(warm->cacheStats().scanned == 0);
    CHECK(warm->cacheStats().reused == 118);
    checkSameIndex(*cold, *warm);
    INFO("cold " << coldMs << " ms, warm " << warmMs << " ms");
    WARN("animation index: cold " << coldMs << " ms, warm " << warmMs << " ms");
    CHECK(warmMs <= coldMs);
    CHECK(warmMs < 1000);

    const project::AnimationIndex& index = *warm;
    const geometry::Skeleton peasant = skeletonOf(*catalog, packs, "Character Peasant.prp", "[PEASANT]OBJ\\0");
    const geometry::Skeleton beetle = skeletonOf(*catalog, packs, "Character Beetle.prp", "[FIRE_BEETLE]OBJ\\10");
    const geometry::Skeleton sheep = skeletonOf(*catalog, packs, "Character Sheep Desert.prp", "[SHEEP_BLACK]OBJ\\0");
    CHECK(peasant.bones.size() == 35);
    CHECK(beetle.bones.size() == 43);
    CHECK(sheep.bones.size() == 25);

    // the human skeleton pulls the human standard set and its relatives
    const auto matchStart = std::chrono::steady_clock::now();
    const std::vector<project::AnimationMatch> onPeasant = index.match(peasant);
    const auto matchUs =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - matchStart).count();
    WARN("scoring the peasant skeleton took " << matchUs << " us");
    CHECK(matchUs < 50'000);
    REQUIRE(onPeasant.size() == 227);
    CHECK(onPeasant.size() < project::kMatchLimit);
    CHECK(onPeasant.front().share == 1.0f);
    size_t humanOnPeasant = 0;
    f32 minHumanShare = 1.0f;
    for (const project::AnimationMatch& matched : onPeasant) {
        if (isHuman(index.clips()[matched.clip])) {
            ++humanOnPeasant;
            minHumanShare = std::min(minHumanShare, matched.share);
        }
    }
    CHECK(humanOnPeasant == 72);
    CHECK(minHumanShare > 0.771f); // Death2_slave, 27 of its 35 tracks
    CHECK(minHumanShare < 0.772f);

    // the whole beetle list is its own pack; the best human clip reaches
    // 1 of 9 tracks, far under the bar even before the floor
    const std::vector<project::AnimationMatch> onBeetle = index.match(beetle);
    REQUIRE(onBeetle.size() == 14);
    for (const project::AnimationMatch& matched : onBeetle) {
        CHECK(index.clips()[matched.clip].chunk.rfind("[FIRE_BEETLE]", 0) == 0);
    }
    const std::vector<project::AnimationMatch> looseBeetle = index.match(beetle, 0.0f, 0, index.clips().size());
    f32 maxHumanOnBeetle = 0.0f;
    for (const project::AnimationMatch& matched : looseBeetle) {
        if (isHuman(index.clips()[matched.clip])) {
            maxHumanOnBeetle = std::max(maxHumanOnBeetle, matched.share);
        }
    }
    CHECK(maxHumanOnBeetle > 0.111f);
    CHECK(maxHumanOnBeetle < 0.112f);
    CHECK(maxHumanOnBeetle < project::kMatchMinShare);

    // the sheep keeps its own set on top of a handful of borderline bipeds
    const std::vector<project::AnimationMatch> onSheep = index.match(sheep);
    REQUIRE(onSheep.size() == 31);
    size_t sheepOwn = 0;
    for (const project::AnimationMatch& matched : onSheep) {
        const std::string& chunk = index.clips()[matched.clip].chunk;
        if (chunk.rfind("[SHEEP]", 0) == 0 || chunk.rfind("[SHEEP_BLACK]", 0) == 0) {
            ++sheepOwn;
            CHECK(matched.share == 1.0f);
        }
    }
    CHECK(sheepOwn == 24);
    CHECK(onSheep[23].share == 1.0f);
    CHECK(onSheep[24].share < 1.0f);

    // the index counts exactly what bind() drives: the top human clip binds
    // every one of its 34 tracks to a peasant bone
    const project::AnimationSignature* fiddler = nullptr;
    for (const project::AnimationSignature& clip : index.clips()) {
        if (clip.chunk == "[HUMAN_STANDARD]ANIM\\95") {
            fiddler = &clip;
            break;
        }
    }
    REQUIRE(fiddler != nullptr);
    CHECK(fiddler->name == "fiddlerrunning");
    Result<std::shared_ptr<const container::Pack>> pack = packs.open(index.files()[fiddler->file]);
    REQUIRE(pack);
    const geometry::GeometryLoader loader(**pack);
    Result<geometry::Animation> clip = loader.loadAnimation(fiddler->chunk);
    REQUIRE(clip);
    const std::vector<int> bound = geometry::bind(*clip, peasant);
    CHECK(bound.size() == 34);
    CHECK(std::count_if(bound.begin(), bound.end(), [](int bone) { return bone >= 0; }) == 34);

    std::filesystem::remove_all(cacheFile.parent_path());
}
