// The measure of the encoder over every texture of the installation: the top
// level decoded, encoded again into its own format, decoded again, and the
// error against the first decoding as PSNR per format; and the mean the stored
// chains were made with, the bytes as they are or the light they stand for.
// Sweeps: they read every texture of the game and take minutes. With
// TH_TEXTURE_SHOTS set to a folder, the five worst of each block format are
// written there, the stored picture beside the one encoded again.

#include "test_env.hpp"

#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/image/encode.hpp>
#include <th/image/loader.hpp>
#include <th/image/png.hpp>

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace th;
using namespace th::test;

namespace {

struct Worst
{
    double psnr = 0.0;
    std::string name; // "<pack> <chunk>"
    image::Rgba8Picture before;
    image::Rgba8Picture after;
};

struct FormatMeasure
{
    std::vector<double> psnr;
    std::vector<Worst> worst; // the five lowest, lowest first
    size_t exact = 0;
    size_t alphaFlips = 0; // DXT1: texels whose being there changed
};

struct Measure
{
    std::map<image::PixelFormat, FormatMeasure> formats;
    std::vector<std::string> failures;
};

double psnrOf(const Bytes& a, const Bytes& b, u32 channels)
{
    double sum = 0.0;
    size_t count = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        if (i % 4 < channels) {
            const double d = static_cast<double>(a[i]) - b[i];
            sum += d * d;
            ++count;
        }
    }
    return sum == 0.0 ? INFINITY : 10.0 * std::log10(255.0 * 255.0 * static_cast<double>(count) / sum);
}

void keepWorst(FormatMeasure& measure, Worst worst)
{
    // a texture copied into several packs is one texture
    const std::string chunk = worst.name.substr(worst.name.rfind(' ') + 1);
    for (const Worst& kept : measure.worst) {
        if (kept.psnr == worst.psnr && kept.name.substr(kept.name.rfind(' ') + 1) == chunk) {
            return;
        }
    }
    const auto at = std::find_if(measure.worst.begin(), measure.worst.end(),
                                 [&](const Worst& kept) { return worst.psnr < kept.psnr; });
    if (at == measure.worst.end() && measure.worst.size() >= 5) {
        return;
    }
    measure.worst.insert(at, std::move(worst));
    if (measure.worst.size() > 5) {
        measure.worst.pop_back();
    }
}

size_t alphaFlips(const Bytes& a, const Bytes& b)
{
    size_t flips = 0;
    for (size_t i = 3; i < a.size(); i += 4) {
        flips += (a[i] < image::kPunchThroughAlpha) != (b[i] < image::kPunchThroughAlpha) ? 1 : 0;
    }
    return flips;
}

/// One texture decoded, encoded again into its format, decoded again.
void measureTexture(const image::Image& stored, const std::string& name, FormatMeasure& out)
{
    Result<image::Rgba8Picture> before = image::topPicture(stored);
    if (!before) {
        return;
    }
    const bool punch = stored.format == image::PixelFormat::Bc1 &&
                       std::any_of(stored.levels.begin(), stored.levels.end(),
                                   [](const image::MipLevel& level) { return image::usesPunchThrough(level); });
    Result<Bytes> level =
        image::encodeLevel(*before, stored.format, punch ? image::Bc1Alpha::PunchThrough : image::Bc1Alpha::Opaque);
    image::Image again;
    again.format = stored.format;
    again.levels.push_back(image::MipLevel{before->width, before->height, level ? *level : Bytes()});
    Result<Bytes> decoded = image::toRgba8(again, 0);
    if (!level || !decoded) {
        return;
    }
    const u32 channels = stored.format == image::PixelFormat::Bc1 || stored.format == image::PixelFormat::Bgr8 ? 3 : 4;
    const double psnr = psnrOf(before->pixels, *decoded, channels);
    out.psnr.push_back(psnr);
    out.exact += *decoded == before->pixels ? 1 : 0;
    out.alphaFlips += punch ? alphaFlips(before->pixels, *decoded) : 0;
    if (image::isCompressed(stored.format)) {
        keepWorst(out, Worst{psnr, name, *before, image::Rgba8Picture{before->width, before->height, *decoded}});
    }
}

void measurePack(const ContentFile& pack, Measure& measure, std::mutex& lock)
{
    Result<container::Pack> opened = container::Pack::open(pack.path);
    if (!opened) {
        const std::lock_guard<std::mutex> guard(lock);
        measure.failures.push_back(file::toUtf8(pack.relative));
        return;
    }
    std::map<image::PixelFormat, FormatMeasure> own;
    for (const container::AssetRecord& record : opened->assetRecords()) {
        if (record.record.flag != image::recordClass::kTexture) {
            continue;
        }
        Result<image::Image> stored = image::loadTexture(record, opened->bytes());
        if (stored) {
            measureTexture(*stored, file::toUtf8(pack.relative.filename()) + " " + record.chunk, own[stored->format]);
        }
    }
    const std::lock_guard<std::mutex> guard(lock);
    for (auto& [format, part] : own) {
        FormatMeasure& all = measure.formats[format];
        all.psnr.insert(all.psnr.end(), part.psnr.begin(), part.psnr.end());
        all.exact += part.exact;
        all.alphaFlips += part.alphaFlips;
        for (Worst& worst : part.worst) {
            keepWorst(all, std::move(worst));
        }
    }
}

/// The packs of the installation read by as many threads as the machine has.
template <class PerPack>
void eachPack(const std::filesystem::path& root, PerPack perPack)
{
    std::vector<ContentFile> packs;
    for (const ContentFile& f : ContentRoot(root).scan()) {
        if (f.kind == ContentKind::ResourcePack) {
            packs.push_back(f);
        }
    }
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency()); ++t) {
        threads.emplace_back([&]() {
            for (size_t i = next++; i < packs.size(); i = next++) {
                perPack(packs[i]);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
}

/// The stored picture and the one encoded again side by side, four texels apart.
void writeWorst(const std::filesystem::path& folder, const std::string& format, size_t rank, const Worst& worst)
{
    const u32 width = worst.before.width * 2 + 4;
    const u32 height = worst.before.height;
    Bytes pixels(static_cast<size_t>(width) * height * 4, 0);
    for (u32 y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(worst.before.width) * 4;
        std::copy_n(worst.before.pixels.begin() + static_cast<std::ptrdiff_t>(y * row), row,
                    pixels.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(y) * width * 4));
        std::copy_n(worst.after.pixels.begin() + static_cast<std::ptrdiff_t>(y * row), row,
                    pixels.begin() +
                        static_cast<std::ptrdiff_t>((static_cast<size_t>(y) * width + worst.before.width + 4) * 4));
    }
    for (size_t i = 3; i < pixels.size(); i += 4) {
        pixels[i] = 255; // the colour is what is compared; the alpha is measured apart
    }
    Result<Bytes> png = image::encodePng(width, height, pixels);
    REQUIRE(png);
    const std::string name = file::safeFileName(str::format("{} {} {}", format, rank + 1, worst.name)) + ".png";
    REQUIRE(file::writeAll(folder / file::fromUtf8(name), *png));
}

void report(const std::map<image::PixelFormat, FormatMeasure>& formats, const std::filesystem::path& shots)
{
    for (const auto& [format, measure] : formats) {
        std::vector<double> sorted = measure.psnr;
        std::sort(sorted.begin(), sorted.end());
        const double least = sorted.empty() ? 0.0 : sorted.front();
        const double median = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
        WARN(image::pixelFormatName(format)
             << ": textures " << sorted.size() << ", exact " << measure.exact << ", PSNR least " << least
             << " dB, median " << median << " dB, punch-through texels flipped " << measure.alphaFlips);
        for (size_t i = 0; i < measure.worst.size(); ++i) {
            WARN("  worst " << i + 1 << ": " << measure.worst[i].psnr << " dB " << measure.worst[i].name << " "
                            << measure.worst[i].before.width << "x" << measure.worst[i].before.height);
            if (!shots.empty()) {
                writeWorst(shots, image::pixelFormatName(format), i, measure.worst[i]);
            }
        }
    }
}

std::filesystem::path shotsFolder()
{
    const char* folder = std::getenv("TH_TEXTURE_SHOTS");
    if (folder == nullptr) {
        return {};
    }
    std::filesystem::create_directories(file::fromUtf8(folder));
    return file::fromUtf8(folder);
}

// The mean of the stored chains -------------------------------------------

double toLinear(u8 value)
{
    const double c = value / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

u8 toSrgb(double linear)
{
    const double c = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
    return static_cast<u8>(std::clamp(std::lround(c * 255.0), 0L, 255L));
}

/// The level halved by the mean of the light the colour bytes stand for
/// (sRGB), the alpha by the mean of its bytes.
image::Rgba8Picture halveInLight(const image::Rgba8Picture& picture)
{
    image::Rgba8Picture out = image::halvePicture(picture);
    const u32 spanX = picture.width > 1 ? 2 : 1;
    const u32 spanY = picture.height > 1 ? 2 : 1;
    for (u32 y = 0; y < out.height; ++y) {
        for (u32 x = 0; x < out.width; ++x) {
            for (u32 c = 0; c < 3; ++c) {
                double sum = 0.0;
                for (u32 dy = 0; dy < spanY; ++dy) {
                    for (u32 dx = 0; dx < spanX; ++dx) {
                        sum += toLinear(
                            picture.pixels[(static_cast<size_t>(y * spanY + dy) * picture.width + x * spanX + dx) * 4 +
                                           c]);
                    }
                }
                out.pixels[(static_cast<size_t>(y) * out.width + x) * 4 + c] = toSrgb(sum / (spanX * spanY));
            }
        }
    }
    return out;
}

double colourError(const Bytes& a, const Bytes& b)
{
    double sum = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        if (i % 4 < 3) {
            const double d = static_cast<double>(a[i]) - b[i];
            sum += d * d;
        }
    }
    return sum;
}

struct MeanCensus
{
    double bytesError = 0.0;
    double lightError = 0.0;
    size_t samples = 0; // colour channels compared
    size_t bytesNearer = 0;
    size_t lightNearer = 0;
    size_t plainLevels = 0;  // levels below the top of the uncompressed chains
    size_t plainCut = 0;     // equal to the stored level: the level above halved, the mean cut down (the library)
    size_t plainRounded = 0; // the same, the mean rounded to the nearest
    size_t plainFromTop = 0; // the top level averaged over the square the texel covers, cut down

    void add(const MeanCensus& other)
    {
        bytesError += other.bytesError;
        lightError += other.lightError;
        samples += other.samples;
        bytesNearer += other.bytesNearer;
        lightNearer += other.lightNearer;
        plainLevels += other.plainLevels;
        plainCut += other.plainCut;
        plainRounded += other.plainRounded;
        plainFromTop += other.plainFromTop;
    }
};

/// The mean of the `side` x `side` texels of `picture` a texel of a level
/// `side` times smaller covers (fewer at an edge of one texel), cut down or
/// rounded.
image::Rgba8Picture averaged(const image::Rgba8Picture& picture, u32 side, bool rounded)
{
    const u32 spanX = std::min(side, picture.width);
    const u32 spanY = std::min(side, picture.height);
    const u32 count = spanX * spanY;
    image::Rgba8Picture out{std::max(1u, picture.width / side), std::max(1u, picture.height / side), {}};
    out.pixels.resize(static_cast<size_t>(out.width) * out.height * 4);
    for (size_t i = 0; i < out.pixels.size(); ++i) {
        const u32 x = static_cast<u32>((i / 4) % out.width);
        const u32 y = static_cast<u32>((i / 4) / out.width);
        u32 sum = 0;
        for (u32 dy = 0; dy < spanY; ++dy) {
            for (u32 dx = 0; dx < spanX; ++dx) {
                sum +=
                    picture.pixels[(static_cast<size_t>(y * spanY + dy) * picture.width + x * spanX + dx) * 4 + i % 4];
            }
        }
        out.pixels[i] = static_cast<u8>(rounded ? (sum + count / 2) / count : sum / count);
    }
    return out;
}

/// Level `i` of an uncompressed chain against the level above it halved, and
/// against the top level averaged.
void meanOfPlainLevel(const image::Image& stored, size_t i, MeanCensus& census)
{
    Result<Bytes> upper = image::toRgba8(stored, i - 1);
    Result<Bytes> stand = image::toRgba8(stored, i);
    if (!upper || !stand) {
        return;
    }
    const image::Rgba8Picture above{stored.levels[i - 1].width, stored.levels[i - 1].height, *upper};
    const Bytes& level = *stand;
    ++census.plainLevels;
    census.plainCut += image::halvePicture(above).pixels == level ? 1 : 0;
    census.plainRounded += averaged(above, 2, true).pixels == level ? 1 : 0;
    Result<Bytes> top = image::toRgba8(stored, 0);
    const image::Rgba8Picture picture{stored.width, stored.height, top ? *top : Bytes()};
    census.plainFromTop += top && averaged(picture, 1u << i, false).pixels == level ? 1 : 0;
}

void meanOfChain(const image::Image& stored, MeanCensus& census)
{
    double bytes = 0.0;
    double light = 0.0;
    for (size_t i = 1; i < stored.levels.size(); ++i) {
        Result<Bytes> above = image::toRgba8(stored, i - 1);
        Result<Bytes> level = image::toRgba8(stored, i);
        if (!above || !level) {
            return;
        }
        const image::Rgba8Picture picture{stored.levels[i - 1].width, stored.levels[i - 1].height, *above};
        bytes += colourError(image::halvePicture(picture).pixels, *level);
        light += colourError(halveInLight(picture).pixels, *level);
        census.samples += level->size() / 4 * 3;
        if (!image::isCompressed(stored.format)) {
            meanOfPlainLevel(stored, i, census);
        }
    }
    census.bytesError += bytes;
    census.lightError += light;
    census.bytesNearer += bytes < light ? 1 : 0;
    census.lightNearer += light < bytes ? 1 : 0;
}

} // namespace

TEST_CASE("the encoder measured over every texture of the installation", "[texture][game][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    const auto start = std::chrono::steady_clock::now();
    Measure measure;
    std::mutex lock;
    eachPack(root, [&](const ContentFile& pack) { measurePack(pack, measure, lock); });
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    WARN("the run: " << seconds << " s on " << std::thread::hardware_concurrency() << " threads");
    CHECK(measure.failures.empty());
    report(measure.formats, shotsFolder());
    size_t textures = 0;
    for (const auto& [format, part] : measure.formats) {
        textures += part.psnr.size();
    }
    CHECK(textures == 6893);
    CHECK(measure.formats[image::PixelFormat::Bgr8].exact == 11);
    CHECK(measure.formats[image::PixelFormat::Bgra8].exact == 22);
}

TEST_CASE("the stored chains measured against a mean of the bytes and a mean of the light", "[texture][game][.sweep]")
{
    const std::filesystem::path root = gameRootOrSkip();
    MeanCensus census;
    std::mutex lock;
    eachPack(root, [&](const ContentFile& pack) {
        Result<container::Pack> opened = container::Pack::open(pack.path);
        MeanCensus own;
        for (const container::AssetRecord& record :
             opened ? opened->assetRecords() : std::vector<container::AssetRecord>{}) {
            Result<image::Image> stored = record.record.flag == image::recordClass::kTexture
                                              ? image::loadTexture(record, opened->bytes())
                                              : Result<image::Image>(Error("not a texture"));
            if (stored && stored->levels.size() > 1) {
                meanOfChain(*stored, own);
            }
        }
        const std::lock_guard<std::mutex> guard(lock);
        census.add(own);
    });
    const auto rms = [&](double error) { return std::sqrt(error / static_cast<double>(census.samples)); };
    WARN("chains nearer the mean of the bytes "
         << census.bytesNearer << ", nearer the mean of the light " << census.lightNearer
         << "; error per channel, bytes " << rms(census.bytesError) << ", light " << rms(census.lightError)
         << "; plain levels " << census.plainLevels << ", equal halved and cut " << census.plainCut
         << ", halved and rounded " << census.plainRounded << ", averaged from the top and cut "
         << census.plainFromTop);
    CHECK(census.bytesNearer > census.lightNearer);
    CHECK(census.plainCut > census.plainRounded);
}
