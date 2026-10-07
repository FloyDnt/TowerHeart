// The video exporter: a numbered PNG sequence with a wave file of the sound
// track, and the MP4 where the build carries encoders for one. The pictures
// are read back by the library that did not write them; the sound track by the
// wave reader. Every case that decodes needs a file of the game, so they are
// [game] cases and skipped unless TH_GAME_ROOT is set; the [.sweep] ones write
// the shortest clip, the silent one and then every frame of every clip whole,
// and are left out of a plain run. Encoding a picture costs some sixty times
// what decoding it does, so the plain run decodes those two clips and leaves
// the writing of a whole sequence to the sweep.

#include <th/audio/audio.hpp>
#include <th/core/file.hpp>
#include <th/export/export_job.hpp>
#include <th/export/video_exporter.hpp>
#include <th/project/catalog.hpp>
#include <th/video/video.hpp>

#include <stb_image.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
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
    std::error_code error;
    std::filesystem::remove_all(dir, error);
    std::filesystem::create_directories(dir);
    return dir;
}

/// Clearing up after a case must not fail it: the next run starts by clearing
/// the folder anyway, and a file the platform still holds open is nothing the
/// case under test did wrong.
void removeTree(const std::filesystem::path& dir)
{
    std::error_code error;
    std::filesystem::remove_all(dir, error);
}

/// The clip of the installation with the fewest frames, and the one with the
/// most; the short one is exported whole, the long one only in part.
constexpr const char* kShortest = "Title_Publisher.bik"; // 150 frames, 48 kHz stereo
constexpr const char* kLongest = "Attract.bik";          // 1 178 frames, 44.1 kHz mono
constexpr const char* kSilent = "Loading_Loop.bik";      // the one file without an audio track

/// The video assets of the catalog, keyed by file name.
std::vector<AssetRef> videoAssets(const project::Catalog& catalog)
{
    std::vector<AssetRef> out;
    for (const project::AssetEntry& entry : catalog.assets()) {
        if (entry.kind == AssetKind::Video) {
            out.push_back(catalog.refOf(entry));
        }
    }
    return out;
}

/// The asset of that file name, or an empty optional. A copy rather than a
/// pointer on purpose: a pointer into the vector the caller built inline would
/// outlive it.
std::optional<AssetRef> named(const std::vector<AssetRef>& assets, std::string_view file)
{
    const auto found = std::find_if(assets.begin(), assets.end(),
                                    [&](const AssetRef& asset) { return file::toUtf8(asset.file.filename()) == file; });
    return found == assets.end() ? std::nullopt : std::optional<AssetRef>(*found);
}

/// Runs one video asset through the exporter on the caller's thread, with the
/// target the plan would give it.
Result<ExportReport> exportVideos(const std::vector<AssetRef>& assets, const std::filesystem::path& out,
                                  const std::string& format, const project::Catalog& catalog,
                                  const std::filesystem::path& root, const CancelToken* cancel = nullptr,
                                  const ProgressCallback& progress = {})
{
    ExportRequest request;
    request.assets = assets;
    request.options.outputDir = out;
    request.options.videoFormat = format;
    ExporterRegistry registry;
    registry.add(std::make_unique<VideoExporter>());
    ExportContext context;
    context.gameRoot = root;
    context.catalog = &catalog;
    return exportAssets(request, registry, context, progress, cancel);
}

/// Size of a PNG file as the library that did not write it reads it.
bool pngSize(const std::filesystem::path& path, int& width, int& height)
{
    const Result<Bytes> bytes = file::readAll(path);
    if (!bytes) {
        return false;
    }
    int channels = 0;
    return stbi_info_from_memory(bytes->data(), static_cast<int>(bytes->size()), &width, &height, &channels) == 1;
}

std::vector<std::filesystem::path> filesWithExtension(const std::filesystem::path& dir, std::string_view extension)
{
    std::vector<std::filesystem::path> out;
    if (!std::filesystem::exists(dir)) {
        return out;
    }
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(dir)) {
        if (entry.is_regular_file() && file::extension(entry.path()) == extension) {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_CASE("the frames of a sequence are named in playing order", "[video][export]")
{
    // four digits at the least, so the shortest clip of the game (150 frames)
    // and the longest (1 178) are named the same way
    CHECK(frameIndexDigits(0) == 4);
    CHECK(frameIndexDigits(1) == 4);
    CHECK(frameIndexDigits(150) == 4);
    CHECK(frameIndexDigits(1178) == 4);
    CHECK(frameIndexDigits(10000) == 4);
    CHECK(frameIndexDigits(10001) == 5);
    CHECK(frameIndexDigits(1000001) == 7);

    CHECK(frameFileName("Attract", 0, 4) == "Attract_0000.png");
    CHECK(frameFileName("Attract", 7, 4) == "Attract_0007.png");
    CHECK(frameFileName("Attract", 1177, 4) == "Attract_1177.png");
    // an index wider than the padding keeps its digits rather than losing them
    CHECK(frameFileName("Attract", 12345, 4) == "Attract_12345.png");

    // sorted by name is sorted by frame, which is the whole point of the zeros
    std::vector<std::string> names;
    for (u32 index = 0; index < 20; ++index) {
        names.push_back(frameFileName("clip", index, frameIndexDigits(20)));
    }
    std::vector<std::string> sorted = names;
    std::sort(sorted.begin(), sorted.end());
    CHECK(sorted == names);
}

TEST_CASE("the video exporter takes the video and leaves the rest", "[video][export]")
{
    const VideoExporter exporter;
    CHECK(exporter.accepts(AssetKind::Video));
    CHECK_FALSE(exporter.accepts(AssetKind::Texture));
    CHECK_FALSE(exporter.accepts(AssetKind::Sound));
    CHECK_FALSE(exporter.accepts(AssetKind::Speech));
    CHECK(exporter.name() == "video");
}

TEST_CASE("the shortest clip decodes into the frames and the sound its sequence is made of", "[video][export][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("video decoding is not built into this binary");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(root / "Video" / kShortest);
    REQUIRE(decoder);
    const video::VideoInfo& info = (*decoder)->info();
    CHECK(info.frameCount == 150);
    CHECK(info.audioSampleRate == 48000);
    CHECK(info.audioChannels == 2);
    CHECK(frameIndexDigits(info.frameCount) == 4);

    video::VideoFrame frame;
    u32 frames = 0;
    u64 audioFrames = 0;
    size_t wrongSize = 0;
    for (;;) {
        const Result<bool> more = (*decoder)->next(frame);
        REQUIRE(more);
        if (!*more) {
            break;
        }
        wrongSize += frame.rgba.size() == static_cast<size_t>(1280) * 720 * 4 ? 0 : 1;
        audioFrames += frame.audioFrameCount(info.audioChannels);
        ++frames;
    }
    // one picture per frame of the header, all of 1280 x 720
    CHECK(frames == 150);
    CHECK(wrongSize == 0);
    // and 5.0 seconds of sound, give or take the packet the file ends on
    const double seconds = static_cast<double>(audioFrames) / info.audioSampleRate;
    CHECK(seconds > 4.9);
    CHECK(seconds < 5.2);
}

TEST_CASE("the one clip without a sound track hands out pictures and no sound", "[video][export][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("video decoding is not built into this binary");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(root / "Video" / kSilent);
    REQUIRE(decoder);
    const video::VideoInfo& info = (*decoder)->info();
    CHECK(info.audioTracks == 0);
    CHECK(info.audioChannels == 0);

    // the exporter writes its wave file only when some frame carried sound,
    // and none of these does
    video::VideoFrame frame;
    u32 frames = 0;
    size_t withSound = 0;
    for (;;) {
        const Result<bool> more = (*decoder)->next(frame);
        REQUIRE(more);
        if (!*more) {
            break;
        }
        withSound += frame.audio.empty() ? 0 : 1;
        ++frames;
    }
    CHECK(frames == 240);
    CHECK(withSound == 0);
}

TEST_CASE("the shortest clip goes out as every one of its frames", "[.sweep][video][export][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("video decoding is not built into this binary");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> videos = videoAssets(*catalog);
    REQUIRE(videos.size() == 17);
    const std::optional<AssetRef> clip = named(videos, kShortest);
    REQUIRE(clip.has_value());

    const std::filesystem::path out = makeOutputDir("th_video_sequence");
    const Result<ExportReport> report = exportVideos({*clip}, out, "png-sequence", *catalog, root);
    REQUIRE(report);
    CHECK(report->totals.failed == 0);
    CHECK_FALSE(report->cancelled);

    const std::vector<std::filesystem::path> pictures = filesWithExtension(out, "png");
    CHECK(pictures.size() == 150); // the frame count of the header
    // 150 pictures and the sound track beside them
    CHECK(report->totals.files == 151);
    for (u32 index = 0; index < pictures.size(); ++index) {
        INFO(file::toUtf8(pictures[index]));
        CHECK(file::toUtf8(pictures[index].filename()) == frameFileName("Title_Publisher", index, 4));
    }
    int width = 0;
    int height = 0;
    REQUIRE(pngSize(pictures.front(), width, height));
    CHECK(width == 1280);
    CHECK(height == 720);
    REQUIRE(pngSize(pictures.back(), width, height));
    CHECK(width == 1280);
    CHECK(height == 720);

    const std::vector<std::filesystem::path> track = filesWithExtension(out, "wav");
    REQUIRE(track.size() == 1);
    CHECK(file::toUtf8(track[0].filename()) == "Title_Publisher.wav");
    const Result<Bytes> bytes = file::readAll(track[0]);
    REQUIRE(bytes);
    const Result<audio::AudioClip> sound = audio::decodeWav(ByteSpan(*bytes), "track");
    REQUIRE(sound);
    CHECK(sound->sampleRate == 48000);
    CHECK(sound->channels == 2);
    // 150 frames at 30.00003 per second is 5.0 seconds of sound, give or take
    // the packet the file ends on
    CHECK(sound->durationSeconds() > 4.9);
    CHECK(sound->durationSeconds() < 5.2);

    removeTree(out);
}

TEST_CASE("the one clip without a sound track says so instead of writing silence", "[.sweep][video][export][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("video decoding is not built into this binary");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> videos = videoAssets(*catalog);
    const std::optional<AssetRef> clip = named(videos, kSilent);
    REQUIRE(clip.has_value());

    const std::filesystem::path out = makeOutputDir("th_video_silent");
    const Result<ExportReport> report = exportVideos({*clip}, out, "png-sequence", *catalog, root);
    REQUIRE(report);
    CHECK(report->totals.failed == 0);
    CHECK(filesWithExtension(out, "png").size() == 240);
    CHECK(filesWithExtension(out, "wav").empty());
    REQUIRE(report->entries.size() == 1);
    REQUIRE(report->entries[0].warnings.size() == 1);
    CHECK(report->entries[0].warnings[0].find("no audio track") != std::string::npos);
    removeTree(out);
}

TEST_CASE("a run stopped in the middle of a clip keeps the frames it wrote", "[video][export][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("video decoding is not built into this binary");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> videos = videoAssets(*catalog);
    const std::optional<AssetRef> clip = named(videos, kLongest);
    REQUIRE(clip.has_value());

    const std::filesystem::path out = makeOutputDir("th_video_cancel");
    // the token is flagged once the sixtieth frame has been reported, the way
    // a user pressing the cancel button would
    CancelToken cancel;
    size_t frames = 0;
    // the pipeline puts the name of the asset in front of what the exporter
    // reports, so the frames are counted by what follows it
    const ProgressCallback watching = [&](const JobProgress& progress) {
        if (progress.message.find(": frame ") != std::string::npos) {
            ++frames;
            if (frames >= 60) {
                cancel.cancel();
            }
        }
    };
    const Result<ExportReport> report = exportVideos({*clip}, out, "png-sequence", *catalog, root, &cancel, watching);
    REQUIRE(report);
    CHECK(report->cancelled);
    REQUIRE(report->entries.size() == 1);
    CHECK(report->entries[0].status == ExportStatus::Failed);
    CHECK(report->entries[0].message == kCancelledMessage);

    const std::vector<std::filesystem::path> pictures = filesWithExtension(out, "png");
    // far short of the 1 178 frames the whole clip has, and the sound track
    // never got written at all
    CHECK(pictures.size() == 60);
    CHECK(filesWithExtension(out, "wav").empty());
    for (u32 index = 0; index < pictures.size(); ++index) {
        CHECK(file::toUtf8(pictures[index].filename()) == frameFileName("Attract", index, 4));
    }
    removeTree(out);
}

TEST_CASE("an MP4 is written where this build carries the encoders, refused where not", "[video][export][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("video decoding is not built into this binary");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> videos = videoAssets(*catalog);
    const std::optional<AssetRef> clip = named(videos, kShortest);
    REQUIRE(clip.has_value());

    const std::filesystem::path out = makeOutputDir("th_video_mp4");
    const Result<ExportReport> report = exportVideos({*clip}, out, "mp4", *catalog, root);
    REQUIRE(report);
    REQUIRE(report->entries.size() == 1);

    const video::MediaSupport support = video::mediaSupport();
    if (!support.mp4) {
        // no encoder in this build: the report says so and names what is
        // missing rather than leaving a file nobody could play
        CHECK(report->entries[0].status == ExportStatus::Failed);
        CHECK(report->entries[0].message.find("not built into this binary") != std::string::npos);
        removeTree(out);
        return;
    }
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.files == 1);
    const std::vector<std::filesystem::path> written = filesWithExtension(out, "mp4");
    REQUIRE(written.size() == 1);

    // and the file reads back as what was asked for: every frame, the same
    // size, and a sound track
    {
        Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(written[0]);
        REQUIRE(decoder);
        const video::VideoInfo& info = (*decoder)->info();
        CHECK(info.width == 1280);
        CHECK(info.height == 720);
        CHECK(info.frameCount == 150);
        CHECK(info.audioTracks == 1);
        CHECK(info.audioSampleRate == 48000);
        CHECK(info.audioChannels == 2);
    } // the decoder holds the file open, and Windows keeps it until it lets go
    removeTree(out);
}

TEST_CASE("every frame of every clip goes out as a picture", "[.sweep][video][export][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("video decoding is not built into this binary");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);
    const std::vector<AssetRef> videos = videoAssets(*catalog);
    REQUIRE(videos.size() == 17);

    const std::filesystem::path out = makeOutputDir("th_video_sweep");
    const auto started = std::chrono::steady_clock::now();
    const Result<ExportReport> report = exportVideos(videos, out, "png-sequence", *catalog, root);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    REQUIRE(report);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.ok == 17);
    INFO("the sweep took " << seconds << " seconds");
    // the 7 762 frames of the inventory, and a sound track for 16 of the 17
    CHECK(filesWithExtension(out, "png").size() == 7762);
    CHECK(filesWithExtension(out, "wav").size() == 16);
    CHECK(report->totals.files == 7762 + 16);
    removeTree(out);
}
