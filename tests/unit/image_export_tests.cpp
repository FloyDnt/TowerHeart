// The image exporter and the writers under it: PNG through the single header
// library, the TGA writer the command line tool shares, and DDS assembled
// around the stored mip chain. A written picture is read back by a different
// library, or by our own DDS loader where the point is that nothing was lost.
// The [game] cases run over a sample of the installation and are skipped
// unless TH_GAME_ROOT is set; the [.sweep] ones write every picture there is
// and the wider sample, and are left out of a plain run.

#include "game_sample.hpp"

#include <th/core/file.hpp>
#include <th/export/export_job.hpp>
#include <th/export/image_exporter.hpp>
#include <th/image/dds.hpp>
#include <th/image/loader.hpp>
#include <th/image/png.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>

#include <stb_image.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace th;
using namespace th::exporter;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

std::filesystem::path makeOutputDir(const std::string& name)
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

/// The pipeline hands an exporter a callback that is always callable.
const ProgressCallback kQuiet = [](const JobProgress&) {};

/// A picture whose texels differ in every channel and in both directions, so a
/// row or a channel out of place shows up as a mismatch.
Bytes gradient(u32 width, u32 height)
{
    Bytes out(static_cast<size_t>(width) * height * 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const size_t at = (static_cast<size_t>(y) * width + x) * 4;
            out[at] = static_cast<u8>(x * 7 + 1);
            out[at + 1] = static_cast<u8>(y * 5 + 2);
            out[at + 2] = static_cast<u8>((x + y) * 3);
            out[at + 3] = static_cast<u8>(255 - (x + y) % 256);
        }
    }
    return out;
}

/// Bytes no format reads as a special case: every block layout takes them, and
/// two runs give the same picture.
Bytes noise(size_t count, u32& seed)
{
    Bytes out(count);
    for (size_t i = 0; i < count; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out[i] = static_cast<u8>(seed >> 16);
    }
    return out;
}

image::SourceFormat sourceOf(image::PixelFormat format)
{
    switch (format) {
    case image::PixelFormat::Bc1: return image::SourceFormat::Dxt1;
    case image::PixelFormat::Bc2: return image::SourceFormat::Dxt3;
    case image::PixelFormat::Bc3: return image::SourceFormat::Dxt5;
    case image::PixelFormat::Bgra8: return image::SourceFormat::Bgra32;
    case image::PixelFormat::Bgr8: return image::SourceFormat::Rgb24;
    default: return image::SourceFormat::Unknown;
    }
}

/// A picture in the shape a texture record holds: a full chain of levels, six
/// chains in a row for a cube map, each level as long as its format asks.
image::Image makePicture(image::PixelFormat format, u32 width, u32 height, u32 mips, bool cube = false)
{
    image::Image picture;
    picture.name = "picture";
    picture.format = format;
    picture.source = sourceOf(format);
    picture.width = width;
    picture.height = height;
    picture.cubeMap = cube;
    u32 seed = 12345u;
    for (u32 face = 0; face < (cube ? 6u : 1u); ++face) {
        u32 w = width;
        u32 h = height;
        for (u32 mip = 0; mip < mips; ++mip) {
            image::MipLevel level;
            level.width = w;
            level.height = h;
            level.data = noise(static_cast<size_t>(image::levelByteSize(format, w, h)), seed);
            picture.levels.push_back(std::move(level));
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
        }
    }
    return picture;
}

/// A PNG file read back by the library that did not write it.
struct ReadPicture
{
    int width = 0;
    int height = 0;
    Bytes rgba;
};

ReadPicture readPng(ByteSpan file)
{
    ReadPicture out;
    int channels = 0;
    stbi_uc* pixels =
        stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &out.width, &out.height, &channels, 4);
    if (pixels == nullptr) {
        return out;
    }
    out.rgba.assign(pixels, pixels + static_cast<size_t>(out.width) * out.height * 4);
    stbi_image_free(pixels);
    return out;
}

ExportRequest makeRequest(std::vector<AssetRef> assets, const std::filesystem::path& outputDir,
                          const std::string& format)
{
    ExportRequest request;
    request.assets = std::move(assets);
    request.options.outputDir = outputDir;
    request.options.textureFormat = format;
    request.layout = ExportLayout::Mirror;
    return request;
}

/// The registry of this task alone: the raw exporter would say nothing about
/// the pictures and only double the count of the files.
ExporterRegistry imageOnly()
{
    ExporterRegistry registry;
    registry.add(std::make_unique<ImageExporter>());
    return registry;
}

size_t countFiles(const std::filesystem::path& dir)
{
    size_t files = 0;
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().filename() != file::fromUtf8(kReportFileName)) {
            ++files;
        }
    }
    return files;
}

/// The picture a texture record holds, read straight from its pack.
Result<image::Image> pictureOf(project::PackCache& packs, const std::filesystem::path& root, const AssetRef& asset)
{
    const Result<std::shared_ptr<const container::Pack>> pack = packs.open(root / asset.file);
    if (!pack) {
        return pack.error();
    }
    const container::AssetRecord* record = (*pack)->findRecord(asset.chunk);
    if (record == nullptr) {
        return Error("no record " + asset.chunk);
    }
    return image::loadTexture(*record, (*pack)->bytes());
}

} // namespace

TEST_CASE("a written PNG comes back texel for texel", "[image][export]")
{
    REQUIRE(image::pngWriterAvailable());
    // sides that are neither square nor even: a writer that guesses the length
    // of a row gets them wrong
    const u32 width = 37;
    const u32 height = 23;
    const Bytes rgba = gradient(width, height);
    const Result<Bytes> file = image::encodePng(width, height, ByteSpan(rgba));
    REQUIRE(file);
    CHECK(file->size() > 8);

    const ReadPicture back = readPng(ByteSpan(*file));
    REQUIRE(back.width == static_cast<int>(width));
    REQUIRE(back.height == static_cast<int>(height));
    CHECK(back.rgba == rgba);
}

TEST_CASE("flipping a picture turns its rows over and changes nothing else", "[image][export]")
{
    const u32 width = 8;
    const u32 height = 5;
    const Bytes rgba = gradient(width, height);
    Bytes flipped = rgba;
    image::flipRgba8(flipped, width, height);

    const Result<Bytes> file = image::encodePng(width, height, ByteSpan(flipped));
    REQUIRE(file);
    const ReadPicture back = readPng(ByteSpan(*file));
    REQUIRE(back.width == static_cast<int>(width));
    REQUIRE(back.height == static_cast<int>(height));

    const size_t row = static_cast<size_t>(width) * 4;
    for (u32 y = 0; y < height; ++y) {
        INFO("row " << y);
        const u8* first = rgba.data() + static_cast<size_t>(height - 1 - y) * row;
        CHECK(std::equal(first, first + row, back.rgba.begin() + static_cast<std::ptrdiff_t>(y * row)));
    }
    // and turning it over twice gives the picture back
    image::flipRgba8(flipped, width, height);
    CHECK(flipped == rgba);
}

TEST_CASE("a written TGA reads back as the picture it was given", "[image][export]")
{
    const u32 width = 12;
    const u32 height = 6;
    const Bytes rgba = gradient(width, height);
    const Result<Bytes> file = image::encodeTga(width, height, ByteSpan(rgba));
    REQUIRE(file);

    const Result<image::Image> back = image::decodeTga(ByteSpan(*file), "written");
    REQUIRE(back);
    CHECK(back->width == width);
    CHECK(back->height == height);
    CHECK(back->format == image::PixelFormat::Bgra8);
    REQUIRE(back->levels.size() == 1);
    const Result<Bytes> texels = image::toRgba8(*back, 0);
    REQUIRE(texels);
    CHECK(*texels == rgba);
}

TEST_CASE("every stored format assembles into a DDS that reads back unchanged", "[image][export]")
{
    // the five codes a texture level record carries: 3, 5, 7, 9 and 11
    const std::vector<image::PixelFormat> formats{image::PixelFormat::Bgr8, image::PixelFormat::Bgra8,
                                                  image::PixelFormat::Bc1, image::PixelFormat::Bc2,
                                                  image::PixelFormat::Bc3};
    for (const image::PixelFormat format : formats) {
        INFO(image::pixelFormatName(format));
        const u32 mips = 4;
        const image::Image picture = makePicture(format, 8, 8, mips);
        const Result<Bytes> file = image::encodeDds(picture);
        REQUIRE(file);
        CHECK(file->size() > 128);
        CHECK(std::string(file->begin(), file->begin() + 4) == "DDS ");

        const Result<image::Image> back = image::decodeDds(ByteSpan(*file), "written");
        REQUIRE(back);
        CHECK(back->format == picture.format);
        CHECK(back->source == picture.source);
        CHECK(back->width == picture.width);
        CHECK(back->height == picture.height);
        CHECK_FALSE(back->cubeMap);
        REQUIRE(back->mipCount() == mips);
        REQUIRE(back->levels.size() == picture.levels.size());

        for (size_t level = 0; level < picture.levels.size(); ++level) {
            INFO("level " << level);
            CHECK(back->levels[level].width == picture.levels[level].width);
            CHECK(back->levels[level].height == picture.levels[level].height);
            // the bytes travelled untouched, and so did the texels they stand for
            CHECK(back->levels[level].data == picture.levels[level].data);
            const Result<Bytes> stored = image::toRgba8(picture, level);
            const Result<Bytes> written = image::toRgba8(*back, level);
            REQUIRE(stored);
            REQUIRE(written);
            CHECK(*stored == *written);
        }
    }
}

TEST_CASE("a cube map keeps its six faces and their order in the DDS", "[image][export]")
{
    const u32 mips = 3;
    const image::Image picture = makePicture(image::PixelFormat::Bc1, 8, 8, mips, true);
    REQUIRE(picture.levels.size() == 6 * mips);
    const Result<Bytes> file = image::encodeDds(picture);
    REQUIRE(file);

    const Result<image::Image> back = image::decodeDds(ByteSpan(*file), "written");
    REQUIRE(back);
    CHECK(back->cubeMap);
    CHECK(back->faces() == 6);
    REQUIRE(back->mipCount() == mips);
    REQUIRE(back->levels.size() == picture.levels.size());
    for (u32 face = 0; face < 6; ++face) {
        for (u32 mip = 0; mip < mips; ++mip) {
            INFO("face " << face << " mip " << mip);
            const image::MipLevel* stored = picture.level(face, mip);
            const image::MipLevel* written = back->level(face, mip);
            REQUIRE(stored != nullptr);
            REQUIRE(written != nullptr);
            CHECK(stored->data == written->data);
        }
    }
}

TEST_CASE("the faces of a cube map are named the way DDS orders them", "[image][export]")
{
    CHECK(std::string(cubeFaceSuffix(0)) == "posx");
    CHECK(std::string(cubeFaceSuffix(1)) == "negx");
    CHECK(std::string(cubeFaceSuffix(2)) == "posy");
    CHECK(std::string(cubeFaceSuffix(3)) == "negy");
    CHECK(std::string(cubeFaceSuffix(4)) == "posz");
    CHECK(std::string(cubeFaceSuffix(5)) == "negz");
}

TEST_CASE("the exporter writes a loose picture in the format it was asked for", "[image][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_image_export_loose");
    const image::Image picture = makePicture(image::PixelFormat::Bgra8, 8, 8, 4);
    const Result<Bytes> stored = image::encodeDds(picture);
    REQUIRE(stored);
    const std::filesystem::path source = dir / "install" / "loose picture.dds";
    REQUIRE(file::ensureDirectory(source.parent_path()));
    REQUIRE(file::writeAll(source, ByteSpan(*stored)));

    AssetRef asset;
    asset.kind = AssetKind::Texture;
    asset.file = source;
    asset.name = "loose picture.dds";
    const ExportContext context;
    const ExportTarget target{dir / "out", "loose picture"};
    ImageExporter exporter;
    ExportOptions options;
    options.outputDir = dir / "out";
    const CancelToken idle;

    SECTION("dds is the file itself, byte for byte")
    {
        options.textureFormat = "dds";
        const Result<ExportOutput> output = exporter.run(asset, target, options, context, kQuiet, idle);
        REQUIRE(output);
        REQUIRE(output->written.size() == 1);
        const Result<Bytes> written = file::readAll(output->written[0]);
        REQUIRE(written);
        CHECK(*written == *stored);
        CHECK(output->bytes == stored->size());
    }

    SECTION("png carries the texels of the level that was asked for")
    {
        options.textureFormat = "png";
        options.textureMip = 1;
        const Result<ExportOutput> output = exporter.run(asset, target, options, context, kQuiet, idle);
        REQUIRE(output);
        REQUIRE(output->written.size() == 1);
        CHECK(file::extension(output->written[0]) == "png");
        const Result<Bytes> written = file::readAll(output->written[0]);
        REQUIRE(written);
        const ReadPicture back = readPng(ByteSpan(*written));
        CHECK(back.width == 4);
        CHECK(back.height == 4);
        const Result<Bytes> texels = image::toRgba8(picture, 1);
        REQUIRE(texels);
        CHECK(back.rgba == *texels);
    }

    SECTION("tga carries the same texels the other way up")
    {
        options.textureFormat = "tga";
        options.flipTextures = true;
        const Result<ExportOutput> output = exporter.run(asset, target, options, context, kQuiet, idle);
        REQUIRE(output);
        REQUIRE(output->written.size() == 1);
        const Result<Bytes> written = file::readAll(output->written[0]);
        REQUIRE(written);
        const Result<image::Image> back = image::decodeTga(ByteSpan(*written), "written");
        REQUIRE(back);
        const Result<Bytes> texels = image::toRgba8(*back, 0);
        REQUIRE(texels);
        const Result<Bytes> top = image::toRgba8(picture, 0);
        REQUIRE(top);
        Bytes expected = *top;
        image::flipRgba8(expected, 8, 8);
        CHECK(*texels == expected);
    }

    SECTION("a format nobody writes and a level nobody stored are refused")
    {
        options.textureFormat = "jpeg";
        CHECK_FALSE(exporter.run(asset, target, options, context, kQuiet, idle));
        options.textureFormat = "png";
        options.textureMip = 9;
        const Result<ExportOutput> output = exporter.run(asset, target, options, context, kQuiet, idle);
        REQUIRE_FALSE(output);
        CHECK(output.error().message.find("no mip level 9") != std::string::npos);
    }

    SECTION("dds says out loud which options it cannot honour")
    {
        options.textureFormat = "dds";
        options.flipTextures = true;
        options.textureMip = 2;
        const Result<ExportOutput> output = exporter.run(asset, target, options, context, kQuiet, idle);
        REQUIRE(output);
        CHECK(output->warnings.size() == 2);
        CHECK(output->written.size() == 1);
    }

    std::filesystem::remove_all(dir);
}

TEST_CASE("the exporter takes the pictures and leaves the rest", "[image][export]")
{
    const ImageExporter exporter;
    CHECK(exporter.accepts(AssetKind::Texture));
    CHECK_FALSE(exporter.accepts(AssetKind::Model));
    CHECK_FALSE(exporter.accepts(AssetKind::Sound));
    CHECK_FALSE(exporter.accepts(AssetKind::Map));

    // and it is the only exporter this build offers for a picture, so a run
    // writes one file per texture and no record dump beside it
    const ExporterRegistry shipped = defaultExporters();
    const std::vector<IExporter*> forTexture = shipped.exportersFor(AssetKind::Texture);
    REQUIRE(forTexture.size() == 1);
    CHECK(forTexture[0]->name() == "image");
    CHECK(shipped.find("image") != nullptr);
}

namespace {

/// Writes `assets` as DDS and checks that each went out as one file: a cube map
/// carries its six faces inside one DDS, so the count of the files is the count
/// of the assets.
void checkDdsExport(const project::Catalog& catalog, const std::filesystem::path& root,
                    const std::vector<AssetRef>& assets, const std::string& outName)
{
    const std::filesystem::path out = makeOutputDir(outName);
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &catalog;
    const ExporterRegistry registry = imageOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "dds"), registry, context);
    REQUIRE(report);
    CHECK(report->totals.assets == assets.size());
    CHECK(report->totals.ok == assets.size());
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.skipped == 0);
    CHECK(report->totals.files == assets.size());
    CHECK(countFiles(out) == assets.size());
    std::filesystem::remove_all(out);
}

} // namespace

TEST_CASE("twenty pictures of every picture class go out as DDS", "[image][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    // the four other record classes and the loose files, twenty of each spread
    // over the files that hold them, and the thirteen cube maps there are
    const std::vector<AssetRef> assets = thtest::spreadSample(
        *catalog, [](const project::AssetEntry& entry) { return entry.kind == AssetKind::Texture; }, thtest::classOf,
        20);
    REQUIRE(assets.size() == 5 * 20 + 13);
    checkDdsExport(*catalog, root, assets, "th_image_export_game_dds");
}

TEST_CASE("every picture of the installation goes out as DDS", "[.sweep][image][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Texture) {
            assets.push_back(catalog->refOf(asset));
        }
    }
    // 7 193 records of the five picture classes and 97 loose files
    REQUIRE(assets.size() == 7290);
    checkDdsExport(*catalog, root, assets, "th_image_export_game_dds_all");
}

namespace {

/// Picks `total` pictures out of `candidates` by the format their levels are
/// stored in, which the catalog does not know: at most `perFormat` of each,
/// taken in turns, plus the first cube map, the only class that leaves more
/// than one file behind and the only one the sample holds.
std::vector<AssetRef> formatSample(project::PackCache& packs, const std::filesystem::path& root,
                                   const std::vector<AssetRef>& candidates, size_t perFormat, size_t total)
{
    std::map<image::SourceFormat, std::vector<AssetRef>> byFormat;
    AssetRef cubeMap;
    for (const AssetRef& ref : candidates) {
        const Result<image::Image> picture = pictureOf(packs, root, ref);
        REQUIRE(picture);
        if (picture->cubeMap) {
            if (cubeMap.chunk.empty()) {
                cubeMap = ref;
            }
            continue;
        }
        std::vector<AssetRef>& bucket = byFormat[picture->source];
        if (bucket.size() < perFormat) {
            bucket.push_back(ref);
        }
    }
    REQUIRE_FALSE(cubeMap.chunk.empty());
    // the five level codes plus the widened 16 bit interface pictures
    CHECK(byFormat.size() == 6);

    std::vector<AssetRef> assets{cubeMap};
    for (size_t round = 0; assets.size() < total; ++round) {
        bool any = false;
        for (const auto& [format, bucket] : byFormat) {
            if (round >= bucket.size() || assets.size() >= total) {
                continue;
            }
            any = true;
            assets.push_back(bucket[round]);
        }
        if (!any) {
            break;
        }
    }
    return assets;
}

/// Writes `assets` as PNG, one file each and six for the cube map among them,
/// and reads every file back in a reader that never saw our code: it holds the
/// level the loader reports.
void checkPngReadBack(const project::Catalog& catalog, const std::filesystem::path& root, project::PackCache& packs,
                      const std::vector<AssetRef>& assets, const std::string& outName)
{
    const size_t files = assets.size() + 5;
    const std::filesystem::path out = makeOutputDir(outName);
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &catalog;
    const ExporterRegistry registry = imageOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "png"), registry, context);
    REQUIRE(report);
    CHECK(report->totals.assets == assets.size());
    CHECK(report->totals.ok == assets.size());
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.files == files);
    CHECK(countFiles(out) == files);

    size_t checked = 0;
    for (const ExportEntry& entry : report->entries) {
        INFO(entry.asset.toString());
        REQUIRE(entry.status == ExportStatus::Ok);
        const Result<image::Image> picture = pictureOf(packs, root, entry.asset);
        REQUIRE(picture);
        REQUIRE(entry.files.size() == picture->faces());
        for (size_t face = 0; face < entry.files.size(); ++face) {
            const Result<Bytes> written = file::readAll(out / file::fromUtf8(entry.files[face]));
            REQUIRE(written);
            const ReadPicture back = readPng(ByteSpan(*written));
            const image::MipLevel* level = picture->level(static_cast<u32>(face), 0);
            REQUIRE(level != nullptr);
            CHECK(back.width == static_cast<int>(level->width));
            CHECK(back.height == static_cast<int>(level->height));
            ++checked;
        }
    }
    CHECK(checked == files);
    std::filesystem::remove_all(out);
}

} // namespace

TEST_CASE("ten pictures of every stored format come back through a reader", "[image][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    // forty records of every picture class, spread over the packs, are read
    // to find up to ten of every stored format among them: one 24 bit picture
    // and eight DXT3 ones turn up, ten of each other format and a cube map
    const std::vector<AssetRef> candidates = thtest::spreadSample(
        *catalog,
        [](const project::AssetEntry& entry) { return entry.kind == AssetKind::Texture && !entry.chunk.empty(); },
        thtest::classOf, 40);
    project::PackCache packs;
    const std::vector<AssetRef> assets = formatSample(packs, root, candidates, 10, 200);
    REQUIRE(assets.size() == 1 + 8 + 4 * 10 + 1);
    checkPngReadBack(*catalog, root, packs, assets, "th_image_export_game_png");
}

TEST_CASE("two hundred pictures of every stored format come back through a reader", "[.sweep][image][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    // every picture record is read to pick forty of each stored format
    std::vector<AssetRef> candidates;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Texture && !asset.chunk.empty()) {
            candidates.push_back(catalog->refOf(asset));
        }
    }
    project::PackCache packs;
    const std::vector<AssetRef> assets = formatSample(packs, root, candidates, 40, 200);
    REQUIRE(assets.size() == 200);
    checkPngReadBack(*catalog, root, packs, assets, "th_image_export_game_png_200");
}

TEST_CASE("every picture of the installation goes out as PNG", "[.sweep][image][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& asset : catalog->assets()) {
        if (asset.kind == AssetKind::Texture) {
            assets.push_back(catalog->refOf(asset));
        }
    }
    REQUIRE(assets.size() == 7290);

    const std::filesystem::path out = makeOutputDir("th_image_export_game_png_all");
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;
    const ExporterRegistry registry = imageOnly();
    const Result<ExportReport> report = exportAssets(makeRequest(assets, out, "png"), registry, context);
    REQUIRE(report);
    CHECK(report->totals.ok == 7290);
    CHECK(report->totals.failed == 0);
    // the thirteen cube maps leave six files each, the rest one
    CHECK(report->totals.files == 7355);
    CHECK(countFiles(out) == 7355);
    std::filesystem::remove_all(out);
}
