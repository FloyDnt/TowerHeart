// The Bink videos of the installation: the container header, which needs no
// decoder, and the FFmpeg decoder of task 8.5. The [game] cases are skipped
// unless TH_GAME_ROOT points at the game folder, and the decoding ones also
// unless the binary was built with TH_WITH_FFMPEG.

#include <th/core/byte_writer.hpp>
#include <th/core/file.hpp>
#include <th/video/video.hpp>

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace th;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// The .bik files of an installation, sorted by name.
std::vector<std::filesystem::path> videoFiles(const std::filesystem::path& root)
{
    std::vector<std::filesystem::path> files;
    const std::filesystem::path folder = root / "Video";
    if (!std::filesystem::is_directory(folder)) {
        return files;
    }
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(folder)) {
        if (entry.is_regular_file() && file::extension(entry.path()) == "bik") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

/// Spread of one colour channel over a picture, as the mean of the squared
/// distance from the mean. Zero says every pixel of the channel is the same.
double variance(const Bytes& rgba, size_t channel)
{
    if (rgba.size() < 4) {
        return 0.0;
    }
    const size_t pixels = rgba.size() / 4;
    double sum = 0;
    for (size_t i = 0; i < pixels; ++i) {
        sum += rgba[i * 4 + channel];
    }
    const double mean = sum / static_cast<double>(pixels);
    double spread = 0;
    for (size_t i = 0; i < pixels; ++i) {
        const double d = rgba[i * 4 + channel] - mean;
        spread += d * d;
    }
    return spread / static_cast<double>(pixels);
}

/// True when every pixel of the picture carries a solid alpha byte.
bool fullyOpaque(const Bytes& rgba)
{
    for (size_t i = 3; i < rgba.size(); i += 4) {
        if (rgba[i] != 255) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("a Bink header is read field by field", "[video]")
{
    ByteWriter w;
    w.u8v('B');
    w.u8v('I');
    w.u8v('K');
    w.u8v('i');
    w.u32v(1000); // file size without the first eight bytes
    w.u32v(120);  // frames
    w.u32v(4096); // largest frame
    w.u32v(120);  // frames again
    w.u32v(640);
    w.u32v(480);
    w.u32v(25); // fps numerator
    w.u32v(1);  // fps denominator
    w.u32v(0);  // video flags
    w.u32v(2);  // audio tracks

    const Result<video::VideoInfo> info = video::probeBink(w.buffer());
    REQUIRE(info);
    CHECK(info->codec == "binki");
    CHECK(info->width == 640);
    CHECK(info->height == 480);
    CHECK(info->frameCount == 120);
    CHECK(info->fps == Approx(25.0));
    CHECK(info->durationSeconds == Approx(4.8));
    CHECK(info->audioTracks == 2);
    // the audio fields need a decoder, so the header alone leaves them empty
    CHECK(info->audioSampleRate == 0);
    CHECK(info->audioChannels == 0);

    Bytes truncated(w.buffer().begin(), w.buffer().begin() + 40);
    CHECK_FALSE(video::probeBink(truncated));
    Bytes alien(64, 0);
    CHECK_FALSE(video::probeBink(alien));
}

TEST_CASE("opening a video that is not there fails with a message", "[video]")
{
    const Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(std::filesystem::path("no-such-file.bik"));
    CHECK_FALSE(decoder);
    CHECK_FALSE(decoder.error().message.empty());
}

TEST_CASE("the header of every video of the installation reads", "[video][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<std::filesystem::path> files = videoFiles(root);
    REQUIRE(files.size() == 17);

    u64 frames = 0;
    u64 bytes = 0;
    double seconds = 0;
    std::set<std::string> sizes;
    std::set<std::string> codecs;
    std::set<u32> tracks;
    size_t withAudio = 0;
    size_t at30fps = 0;
    for (const std::filesystem::path& path : files) {
        const Result<Bytes> head = file::readHead(path, 64);
        INFO(file::toUtf8(path));
        REQUIRE(head);
        const Result<video::VideoInfo> info = video::probeBink(*head);
        REQUIRE(info);
        CHECK(info->width > 0);
        CHECK(info->height > 0);
        CHECK(info->frameCount > 0);
        frames += info->frameCount;
        bytes += std::filesystem::file_size(path);
        seconds += info->durationSeconds;
        sizes.insert(std::to_string(info->width) + "x" + std::to_string(info->height));
        codecs.insert(info->codec);
        tracks.insert(info->audioTracks);
        withAudio += info->audioTracks != 0 ? 1 : 0;
        // the rate is stored as a fraction, and 10 000 000 / 333 333 misses a
        // round thirty by three hundred-thousandths
        at30fps += info->fps == Approx(30.00003).epsilon(1e-9) ? 1 : 0;
    }
    CHECK(frames == 7762);
    CHECK(bytes == 235353628);
    CHECK(seconds == Approx(260.1700113).epsilon(1e-9));
    CHECK(sizes == std::set<std::string>{"1280x720"});
    CHECK(codecs == std::set<std::string>{"binki"});
    CHECK(tracks == std::set<u32>{0, 1});
    CHECK(withAudio == 16); // only the loading loop is silent
    CHECK(at30fps == 15);   // the rest run at 29.97 and at 25

    const Result<Bytes> odd = file::readHead(root / "Video" / "New_Game.bik", 64);
    REQUIRE(odd);
    const Result<video::VideoInfo> oddInfo = video::probeBink(*odd);
    REQUIRE(oddInfo);
    CHECK(oddInfo->fps == Approx(29.97008985).epsilon(1e-9));
    CHECK(oddInfo->frameCount == 1109);
}

TEST_CASE("every video of the installation opens and hands out its first frame", "[video][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("this binary was built without TH_WITH_FFMPEG");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::vector<std::filesystem::path> files = videoFiles(root);
    REQUIRE(files.size() == 17);

    std::set<std::string> audioCodecs;
    std::map<u32, size_t> rates;
    std::map<u16, size_t> channels;
    size_t silent = 0;
    size_t firstFrames = 0;
    for (const std::filesystem::path& path : files) {
        INFO(file::toUtf8(path));
        Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
        REQUIRE(decoder);
        const video::VideoInfo& info = (*decoder)->info();
        CHECK(info.codec == "binki");
        CHECK(info.width == 1280);
        CHECK(info.height == 720);
        CHECK(info.frameCount > 0);
        if (info.audioTracks == 0) {
            ++silent;
        } else {
            audioCodecs.insert(info.audioCodec);
            ++rates[info.audioSampleRate];
            ++channels[info.audioChannels];
        }
        video::VideoFrame frame;
        const Result<bool> more = (*decoder)->next(frame);
        REQUIRE(more);
        CHECK(*more);
        firstFrames += frame.rgba.size() == static_cast<size_t>(info.width) * info.height * 4 ? 1 : 0;
    }
    CHECK(firstFrames == 17);
    CHECK(silent == 1);
    CHECK(audioCodecs == std::set<std::string>{"binkaudio_dct"});
    CHECK(rates == std::map<u32, size_t>{{44100, 10}, {48000, 6}});
    CHECK(channels == std::map<u16, size_t>{{1, 1}, {2, 15}});
}

TEST_CASE("the attract mode video decodes every one of its frames", "[video][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("this binary was built without TH_WITH_FFMPEG");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path path = root / "Video" / "Attract.bik";
    REQUIRE(std::filesystem::is_regular_file(path));

    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
    REQUIRE(decoder);
    const video::VideoInfo& info = (*decoder)->info();
    CHECK(info.codec == "binki");
    CHECK(info.width == 1280);
    CHECK(info.height == 720);
    CHECK(info.fps == Approx(30.00003).epsilon(1e-9));
    CHECK(info.frameCount == 1178);
    CHECK(info.durationSeconds == Approx(39.2666274).epsilon(1e-8));
    CHECK(info.audioTracks == 1);
    CHECK(info.audioCodec == "binkaudio_dct");
    CHECK(info.audioSampleRate == 44100);
    CHECK(info.audioChannels == 1);

    const size_t expectedBytes = static_cast<size_t>(info.width) * info.height * 4;
    video::VideoFrame frame;
    u64 decoded = 0;
    u64 audioFrames = 0;
    size_t wrongSize = 0;
    size_t wrongIndex = 0;
    size_t framesWithAudio = 0;
    for (;;) {
        const Result<bool> more = (*decoder)->next(frame);
        REQUIRE(more);
        if (!*more) {
            break;
        }
        if (frame.rgba.size() != expectedBytes) {
            ++wrongSize;
        }
        if (frame.index != decoded) {
            ++wrongIndex;
        }
        if (!frame.audio.empty()) {
            ++framesWithAudio;
        }
        audioFrames += frame.audioFrameCount(info.audioChannels);
        ++decoded;
    }
    CHECK(decoded == 1178);
    CHECK(wrongSize == 0);
    CHECK(wrongIndex == 0);
    // the audio does not arrive with every picture: a Bink audio packet covers
    // several frames, and 293 of the 1 178 are handed over without one
    CHECK(framesWithAudio == 885);
    CHECK(audioFrames == 1731840);
    CHECK(static_cast<double>(audioFrames) / info.audioSampleRate == Approx(39.2707483).epsilon(1e-8));

    // and the same decoder starts over
    REQUIRE((*decoder)->rewind());
    const Result<bool> again = (*decoder)->next(frame);
    REQUIRE(again);
    CHECK(*again);
    CHECK(frame.index == 0);
}

TEST_CASE("the first frames of a cutscene are pictures, not a flat colour", "[video][game]")
{
    if (!video::videoSupportAvailable()) {
        SKIP("this binary was built without TH_WITH_FFMPEG");
    }
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const std::filesystem::path path = root / "Video" / "Ending_Jester.bik";
    REQUIRE(std::filesystem::is_regular_file(path));

    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
    REQUIRE(decoder);
    const video::VideoInfo& info = (*decoder)->info();
    CHECK(info.width == 1280);
    CHECK(info.height == 720);
    CHECK(info.frameCount == 560);

    video::VideoFrame frame;
    Bytes first;
    size_t decoded = 0;
    size_t withDetail = 0;
    size_t flat = 0;
    size_t opaque = 0;
    size_t rightSize = 0;
    while (decoded < 24) {
        const Result<bool> more = (*decoder)->next(frame);
        REQUIRE(more);
        if (!*more) {
            break;
        }
        if (decoded == 0) {
            first = frame.rgba;
        }
        const bool detailed =
            variance(frame.rgba, 0) > 0.0 && variance(frame.rgba, 1) > 0.0 && variance(frame.rgba, 2) > 0.0;
        withDetail += detailed ? 1 : 0;
        flat += detailed ? 0 : 1;
        opaque += fullyOpaque(frame.rgba) ? 1 : 0;
        rightSize += frame.rgba.size() == static_cast<size_t>(info.width) * info.height * 4 ? 1 : 0;
        ++decoded;
    }
    CHECK(decoded == 24);
    CHECK(rightSize == 24);
    CHECK(opaque == 24); // these files carry no alpha, so every pixel is solid
    // the cutscene opens on one frame of black and fades in from there
    CHECK(flat == 1);
    CHECK(withDetail == 23);
    CHECK(variance(first, 0) == 0.0);
    CHECK(frame.rgba != first);
}
