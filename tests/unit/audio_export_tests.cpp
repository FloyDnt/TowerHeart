// The wave writer of th_audio and the sound exporter over it. What the writer
// produces is read back by the reader's library, not by itself, so a file that
// comes back is a file a stranger can open; the stored way out is held against
// the bytes of the record. The [game] cases run over the installation and are
// skipped unless TH_GAME_ROOT is set; the [.sweep] one writes every sound
// record there is and is left out of a plain run.

#include "game_sample.hpp"

#include <th/audio/audio.hpp>
#include <th/container/list.hpp>
#include <th/container/pack.hpp>
#include <th/core/byte_writer.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/sound_exporter.hpp>
#include <th/project/catalog.hpp>
#include <th/project/pack_cache.hpp>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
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
/// the folder anyway.
void removeTree(const std::filesystem::path& dir)
{
    std::error_code error;
    std::filesystem::remove_all(dir, error);
}

/// The pipeline hands an exporter a callback that is always callable.
const ProgressCallback kQuiet = [](const JobProgress&) {};

/// Samples that differ in every frame and use both ends of the range, so a
/// channel or a frame out of place shows up as a mismatch.
std::vector<i16> ramp(u64 frames, u16 channels)
{
    std::vector<i16> out(static_cast<size_t>(frames) * channels);
    for (u64 frame = 0; frame < frames; ++frame) {
        for (u16 channel = 0; channel < channels; ++channel) {
            const auto value = static_cast<i32>(frame * 37 + channel * 1013) % 65536 - 32768;
            out[static_cast<size_t>(frame) * channels + channel] = static_cast<i16>(value);
        }
    }
    return out;
}

audio::AudioClip makeClip(u32 sampleRate, u16 channels, u64 frames)
{
    audio::AudioClip clip;
    clip.name = "clip";
    clip.codec = audio::Codec::Pcm16;
    clip.sampleRate = sampleRate;
    clip.channels = channels;
    clip.samples = ramp(frames, channels);
    return clip;
}

// ---------------------------------------------------------------- pack builder

constexpr std::array<u8, 4> kSoundFlag{0, 0, 161, 0};

void putChunk(ByteWriter& out, std::string_view tag, ByteSpan data)
{
    out.bytes(tag.data(), 4);
    out.u32v(static_cast<u32>(data.size()));
    out.bytes(data);
}

Bytes riffWave(ByteSpan chunks)
{
    ByteWriter w;
    w.bytes("RIFF", 4);
    w.u32v(static_cast<u32>(4 + chunks.size()));
    w.bytes("WAVE", 4);
    w.bytes(chunks);
    return w.take();
}

Bytes pcmFormat(u16 channels, u32 rate)
{
    ByteWriter w;
    w.u16v(1); // PCM
    w.u16v(channels);
    w.u32v(rate);
    w.u32v(rate * channels * 2u);
    w.u16v(static_cast<u16>(channels * 2));
    w.u16v(16);
    return w.take();
}

/// A wave file the exporter can be handed: 8 kHz mono PCM, and a "LIST" chunk
/// after the samples the way the sound editors of the game left one, so that
/// storing it byte for byte is visibly not the same as decoding it.
Bytes waveWithTrailer(const std::vector<i16>& samples)
{
    ByteWriter chunks;
    putChunk(chunks, "fmt ", ByteSpan(pcmFormat(1, 8000)));
    putChunk(chunks, "data", ByteSpan(reinterpret_cast<const u8*>(samples.data()), samples.size() * sizeof(i16)));
    ByteWriter trailer;
    trailer.bytes("INFOISFT", 8);
    putChunk(chunks, "LIST", ByteSpan(trailer.buffer()));
    return riffWave(ByteSpan(chunks.buffer()));
}

/// A record laid out the way the packs store a sound: the class flag, the
/// chunk, the name, the source file name, the end marker, then the payload
/// list { 30 size, 31 file }.
Bytes soundRecord(std::string_view chunk, std::string_view name, std::string_view source, ByteSpan file)
{
    ByteWriter size;
    size.i32v(static_cast<i32>(file.size()));
    ByteWriter marker;
    marker.i32v(-1);

    ListBuilder payload;
    payload.add(audio::soundField::kPayloadSize, ByteSpan(size.buffer())).add(audio::soundField::kPayloadData, file);

    ListBuilder fields;
    fields.add(audio::soundField::kChunk, chunk)
        .add(audio::soundField::kName, name)
        .add(audio::soundField::kSourceName, source)
        .add(audio::soundField::kMarker, ByteSpan(marker.buffer()));
    fields.addList(audio::soundField::kPayload, payload);

    ByteWriter w;
    w.bytes(kSoundFlag.data(), kSoundFlag.size());
    w.bytes(fields.build());
    return w.take();
}

/// 176 byte header + top list { 26 -> { 1 -> records } }, as in a real pack.
Bytes packOf(const std::vector<Bytes>& records)
{
    ListBuilder list;
    for (size_t i = 0; i < records.size(); ++i) {
        list.add(static_cast<u32>(i), ByteSpan(records[i]));
    }
    ListBuilder item;
    item.addList(1, list);
    ListBuilder top;
    top.addList(container::packItem::kRecords, item);

    ByteWriter w;
    w.fixedString("RPK", 4);
    w.u16v(6);  // version
    w.u16v(70); // tag
    w.u32v(1);  // pack id
    w.u32v(0);  // payload size, unused here
    w.fixedString("Sound Pack", container::PackHeader::kTitleSize);
    w.bytes(top.build());
    return w.take();
}

AssetRef makeAsset(AssetKind kind, const std::filesystem::path& file, std::string chunk, std::string name)
{
    AssetRef ref;
    ref.kind = kind;
    ref.file = file;
    ref.chunk = std::move(chunk);
    ref.name = std::move(name);
    return ref;
}

/// One asset through the exporter, its target taken from the plan the way a
/// run takes it.
Result<ExportOutput> exportOne(SoundExporter& exporter, const AssetRef& asset, const ExportOptions& options,
                               const ExportContext& context, const std::filesystem::path& out)
{
    ExportRequest request;
    request.assets = {asset};
    request.options = options;
    request.options.outputDir = out;
    const ExportPlan plan = planExport(request, context);
    REQUIRE(plan.entries.size() == 1);
    return exporter.run(asset, plan.entries[0].target, request.options, context, kQuiet, CancelToken{});
}

/// Every regular file under a folder, sorted, so a count and an order can be
/// checked at once.
std::vector<std::filesystem::path> filesUnder(const std::filesystem::path& dir)
{
    std::vector<std::filesystem::path> out;
    if (!std::filesystem::exists(dir)) {
        return out;
    }
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(dir)) {
        if (entry.is_regular_file()) {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_CASE("a written wave file decodes back to the samples it was given", "[audio][export]")
{
    for (const u16 channels : {u16{1}, u16{2}}) {
        const audio::AudioClip clip = makeClip(44100, channels, 1000);
        const Result<Bytes> wave = audio::encodeWav(clip);
        REQUIRE(wave);
        // the reader is a different library from the writer
        const Result<audio::AudioClip> back = audio::decodeWav(ByteSpan(*wave), "back");
        REQUIRE(back);
        CHECK(back->sampleRate == clip.sampleRate);
        CHECK(back->channels == channels);
        CHECK(back->codec == audio::Codec::Pcm16);
        CHECK(back->frameCount() == 1000);
        CHECK(back->samples == clip.samples);
        CHECK_FALSE(back->loop.has_value());
    }
}

TEST_CASE("the loop points of a clip survive the wave file", "[audio][export]")
{
    audio::AudioClip clip = makeClip(48000, 1, 500);
    // the right end is the last frame that plays, as the records of the game
    // mean it
    clip.loop = audio::AudioLoop{0, 499};
    const Result<Bytes> whole = audio::encodeWav(clip);
    REQUIRE(whole);
    const Result<audio::AudioClip> back = audio::decodeWav(ByteSpan(*whole), "back");
    REQUIRE(back);
    REQUIRE(back->loop.has_value());
    CHECK(back->loop->start == 0);
    CHECK(back->loop->end == 499);
    CHECK(back->samples == clip.samples);

    clip.loop = audio::AudioLoop{120, 300};
    const Result<Bytes> part = audio::encodeWav(clip);
    REQUIRE(part);
    const Result<audio::AudioClip> partBack = audio::decodeWav(ByteSpan(*part), "back");
    REQUIRE(partBack);
    REQUIRE(partBack->loop.has_value());
    CHECK(partBack->loop->start == 120);
    CHECK(partBack->loop->end == 300);

    // a loop the clip cannot hold is refused instead of written as nonsense
    clip.loop = audio::AudioLoop{0, 500};
    CHECK_FALSE(audio::encodeWav(clip));
    clip.loop = audio::AudioLoop{300, 120};
    CHECK_FALSE(audio::encodeWav(clip));
}

TEST_CASE("the writer refuses a clip it cannot describe", "[audio][export]")
{
    audio::AudioClip clip = makeClip(44100, 2, 10);
    clip.sampleRate = 0;
    CHECK_FALSE(audio::encodeWav(clip));

    clip = makeClip(44100, 2, 10);
    clip.samples.pop_back(); // half a frame
    CHECK_FALSE(audio::encodeWav(clip));
}

TEST_CASE("the stored way out writes the payload of the record byte for byte", "[audio][export]")
{
    const std::filesystem::path dir = makeOutputDir("th_sound_stored");
    const std::vector<i16> samples = ramp(64, 1);
    const Bytes wave = waveWithTrailer(samples);
    const Bytes pack = packOf({soundRecord("[TEST]SFX\\0", "beep", "beep.wav", ByteSpan(wave))});
    const std::filesystem::path packFile = dir / "Sounds.prp";
    REQUIRE(file::writeAll(packFile, ByteSpan(pack)));

    SoundExporter exporter;
    const AssetRef asset = makeAsset(AssetKind::Sound, packFile, "[TEST]SFX\\0", "beep");
    ExportContext context;
    ExportOptions options;
    options.audioFormat = "stored";

    const std::filesystem::path out = dir / "out";
    const Result<ExportOutput> stored = exportOne(exporter, asset, options, context, out);
    REQUIRE(stored);
    REQUIRE(stored->written.size() == 1);
    // the record names the sound, not the chunk, and the extension comes from
    // the first bytes of the payload
    CHECK(file::toUtf8(stored->written[0].filename()) == "beep.wav");
    const Result<Bytes> written = file::readAll(stored->written[0]);
    REQUIRE(written);
    CHECK(*written == wave);

    // and the decoded way out keeps the samples but not the trailer the sound
    // editor left in the file
    options.audioFormat = "wav";
    const Result<ExportOutput> decoded = exportOne(exporter, asset, options, context, dir / "decoded");
    REQUIRE(decoded);
    REQUIRE(decoded->written.size() == 1);
    const Result<Bytes> decodedBytes = file::readAll(decoded->written[0]);
    REQUIRE(decodedBytes);
    CHECK(decodedBytes->size() < wave.size());
    const Result<audio::AudioClip> back = audio::decodeWav(ByteSpan(*decodedBytes), "back");
    REQUIRE(back);
    CHECK(back->samples == samples);

    removeTree(dir);
}

TEST_CASE("the sound exporter takes the sounds and leaves the rest", "[audio][export]")
{
    const SoundExporter exporter;
    CHECK(exporter.accepts(AssetKind::Sound));
    CHECK(exporter.accepts(AssetKind::Voice));
    CHECK(exporter.accepts(AssetKind::Speech));
    CHECK_FALSE(exporter.accepts(AssetKind::Texture));
    CHECK_FALSE(exporter.accepts(AssetKind::Video));
    CHECK_FALSE(exporter.accepts(AssetKind::Model));
    CHECK_FALSE(exporter.accepts(AssetKind::Unknown));

    // and a format it does not know is an error, not a silent default
    const std::filesystem::path dir = makeOutputDir("th_sound_format");
    const Bytes pack = packOf({soundRecord("[TEST]SFX\\0", "beep", "beep.wav", ByteSpan(waveWithTrailer(ramp(8, 1))))});
    const std::filesystem::path packFile = dir / "Sounds.prp";
    REQUIRE(file::writeAll(packFile, ByteSpan(pack)));
    SoundExporter running;
    ExportOptions options;
    options.audioFormat = "ogg";
    const ExportContext context;
    CHECK_FALSE(exportOne(running, makeAsset(AssetKind::Sound, packFile, "[TEST]SFX\\0", "beep"), options, context,
                          dir / "out"));
    removeTree(dir);
}

namespace {

/// What the wave files of an export add up to.
struct WaveTotals
{
    u64 frames = 0;
    size_t loops = 0;
    std::map<u32, size_t> rates;
};

/// Writes `assets` as wave files, one per record, and reads every file back:
/// whatever the record stored, ADPCM and MP3 among it, comes out as 16 bit PCM.
WaveTotals checkWaveExport(const project::Catalog& catalog, const std::filesystem::path& root,
                           const std::vector<AssetRef>& assets, const std::string& outName)
{
    const std::filesystem::path out = makeOutputDir(outName);
    ExportRequest request;
    request.assets = assets;
    request.options.outputDir = out;
    request.options.audioFormat = "wav";
    ExporterRegistry registry;
    registry.add(std::make_unique<SoundExporter>());
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &catalog;

    WaveTotals totals;
    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.skipped == 0);
    CHECK(report->totals.ok == assets.size());
    // one file per record: records that share a display name with another of
    // their own pack took a collision suffix in the plan
    CHECK(report->totals.files == assets.size());

    for (const ExportEntry& entry : report->entries) {
        REQUIRE(entry.files.size() == 1);
        const Result<Bytes> bytes = file::readAll(out / file::fromUtf8(entry.files[0]));
        REQUIRE(bytes);
        const Result<audio::AudioClip> clip = audio::decodeWav(ByteSpan(*bytes), entry.files[0]);
        REQUIRE(clip);
        CHECK(clip->codec == audio::Codec::Pcm16);
        totals.frames += clip->frameCount();
        ++totals.rates[clip->sampleRate];
        totals.loops += clip->loop.has_value() ? 1 : 0;
    }
    removeTree(out);
    return totals;
}

} // namespace

TEST_CASE("twenty sound records of every kind go out as wave files", "[audio][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    // twenty sound effects and twenty voice lines spread over their packs,
    // and the two records that hold an MP3
    std::vector<AssetRef> assets = thtest::spreadSample(
        *catalog,
        [](const project::AssetEntry& entry) {
            return entry.kind == AssetKind::Sound || entry.kind == AssetKind::Voice;
        },
        [](const project::AssetEntry& entry) { return std::string(assetKindName(entry.kind)); }, 20);
    REQUIRE(assets.size() == 40);
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (entry.kind == AssetKind::Sound && (entry.name == "mumbling" || entry.name == "mumblingBG")) {
            assets.push_back(catalog->refOf(entry));
        }
    }
    REQUIRE(assets.size() == 42);

    const WaveTotals totals = checkWaveExport(*catalog, root, assets, "th_sound_sample");
    // the frames the decoders hand over for these 42, and the three rates
    // among them; none of them loops
    CHECK(totals.frames == 6987409);
    CHECK(totals.loops == 0);
    CHECK(totals.rates == std::map<u32, size_t>{{24000, 21}, {44100, 4}, {48000, 17}});
}

TEST_CASE("every sound record of the installation goes out as a wave file", "[.sweep][audio][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (entry.kind == AssetKind::Sound || entry.kind == AssetKind::Voice) {
            assets.push_back(catalog->refOf(entry));
        }
    }
    // 5 788 sound effects and 727 voice lines of the five voice packs
    REQUIRE(assets.size() == 6515);

    const WaveTotals totals = checkWaveExport(*catalog, root, assets, "th_sound_all");
    // the frames the decoders handed over in task 8.2: 371 603 127 of PCM
    // (the voice packs among them), 103 955 765 of IMA ADPCM and 588 672 of
    // the two records with an MP3 inside
    CHECK(totals.frames == 476147564);
    // and the 68 sampler chunks that name a loop, the 13 empty ones naming none
    CHECK(totals.loops == 68);
    CHECK(totals.rates.at(48000) == 4209);
    CHECK(totals.rates.at(24000) == 2208);
}

TEST_CASE("every dialogue file goes out as the copy the stored way promises", "[audio][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (entry.kind == AssetKind::Speech) {
            assets.push_back(catalog->refOf(entry));
        }
    }
    REQUIRE(assets.size() == 1964); // only ENGLISH is installed

    const std::filesystem::path out = makeOutputDir("th_speech_stored");
    ExportRequest request;
    request.assets = assets;
    request.options.outputDir = out;
    request.options.audioFormat = "stored";
    ExporterRegistry registry;
    registry.add(std::make_unique<SoundExporter>());
    ExportContext context;
    context.gameRoot = root;
    context.catalog = &*catalog;

    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    CHECK(report->totals.ok == 1964);
    CHECK(report->totals.failed == 0);
    CHECK(report->totals.files == 1964);

    u64 bytes = 0;
    for (const ExportEntry& entry : report->entries) {
        REQUIRE(entry.files.size() == 1);
        const std::filesystem::path written = out / file::fromUtf8(entry.files[0]);
        const std::filesystem::path source = root / entry.asset.file;
        INFO(entry.files[0]);
        CHECK(std::filesystem::file_size(written) == std::filesystem::file_size(source));
        const Result<Bytes> a = file::readAll(written);
        const Result<Bytes> b = file::readAll(source);
        REQUIRE(a);
        REQUIRE(b);
        CHECK(*a == *b);
        bytes += a->size();
    }
    CHECK(report->totals.bytes == bytes);
    removeTree(out);
}

TEST_CASE("fifty dialogue files decode into wave files", "[audio][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (entry.kind == AssetKind::Speech) {
            assets.push_back(catalog->refOf(entry));
        }
    }
    REQUIRE(assets.size() >= 50);
    // every fortieth file, so the sample is spread over the scenes
    std::vector<AssetRef> sample;
    for (size_t i = 0; sample.size() < 50 && i < assets.size(); i += 39) {
        sample.push_back(assets[i]);
    }
    REQUIRE(sample.size() == 50);

    const std::filesystem::path out = makeOutputDir("th_speech_wav");
    ExportRequest request;
    request.assets = sample;
    request.options.outputDir = out;
    ExporterRegistry registry;
    registry.add(std::make_unique<SoundExporter>());
    ExportContext context;
    context.gameRoot = root;
    context.catalog = &*catalog;

    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    CHECK(report->totals.ok == 50);
    CHECK(report->totals.failed == 0);
    for (const ExportEntry& entry : report->entries) {
        REQUIRE(entry.files.size() == 1);
        CHECK(str::endsWith(entry.files[0], ".wav"));
        const Result<Bytes> bytes = file::readAll(out / file::fromUtf8(entry.files[0]));
        REQUIRE(bytes);
        const Result<audio::AudioClip> clip = audio::decodeWav(ByteSpan(*bytes), entry.files[0]);
        REQUIRE(clip);
        // all 1 964 files are 48 kHz mono
        CHECK(clip->sampleRate == 48000);
        CHECK(clip->channels == 1);
        CHECK(clip->frameCount() > 0);
    }
    removeTree(out);
}

TEST_CASE("the sounds of one pack land under the names their records carry", "[audio][export][game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty()) {
        SKIP("TH_GAME_ROOT is not set");
    }
    const Result<project::Catalog> catalog = project::Catalog::build(ContentRoot{root});
    REQUIRE(catalog);

    std::vector<AssetRef> assets;
    for (const project::AssetEntry& entry : catalog->assets()) {
        if (entry.kind == AssetKind::Sound && file::toUtf8(entry.file.filename()) == "Character Beetle.prp") {
            assets.push_back(catalog->refOf(entry));
        }
    }
    REQUIRE_FALSE(assets.empty());

    const std::filesystem::path out = makeOutputDir("th_sound_names");
    ExportRequest request;
    request.assets = assets;
    request.options.outputDir = out;
    ExporterRegistry registry;
    registry.add(std::make_unique<SoundExporter>());
    project::PackCache packs;
    ExportContext context;
    context.gameRoot = root;
    context.packs = &packs;
    context.catalog = &*catalog;

    const Result<ExportReport> report = exportAssets(request, registry, context);
    REQUIRE(report);
    CHECK(report->totals.failed == 0);
    const std::vector<std::filesystem::path> written = filesUnder(out / "Character Beetle.prp");
    CHECK(written.size() == assets.size());
    // the chunk of a sound is "[FIRE_BEETLE]SFX\<index>", which names nothing;
    // the display name of the record is what the file is called
    const auto found = std::find_if(written.begin(), written.end(), [](const std::filesystem::path& path) {
        return file::toUtf8(path.filename()) == "beet_hop01.wav";
    });
    CHECK(found != written.end());
    for (const std::filesystem::path& path : written) {
        INFO(file::toUtf8(path));
        CHECK(file::toUtf8(path).find("SFX_") == std::string::npos);
    }
    removeTree(out);
}
