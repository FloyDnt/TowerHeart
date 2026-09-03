// Reduction of a clip to the columns the sound document draws, the mapping
// between a position in frames, in seconds and in columns, and the loop
// boundaries the transport walks. All of it is plain arithmetic over an
// AudioClip, so the player is left with nothing but the audio device, which no
// test touches: there is no sound card on the machine that runs these.
#include <th/audio/audio.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>
#include <waveform.hpp>

using namespace th;
using app::columnOfFrame;
using app::frameOfColumn;
using app::frameOfSeconds;
using app::playRange;
using app::reduceWaveform;
using app::secondsOfFrame;
using app::SoundReader;
using app::Waveform;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// Clip of the given interleaved samples; the sample rate is only used by the
/// position mapping, so a round number keeps the expectations readable.
audio::AudioClip makeClip(std::vector<i16> samples, u16 channels, u32 sampleRate = 1000)
{
    audio::AudioClip clip;
    clip.codec = audio::Codec::Pcm16;
    clip.channels = channels;
    clip.sampleRate = sampleRate;
    clip.samples = std::move(samples);
    return clip;
}

} // namespace

TEST_CASE("the waveform keeps the extremes of every column", "[waveform]")
{
    // eight frames into four columns: two frames each
    const audio::AudioClip clip = makeClip({10, -10, 300, -5, 0, 0, -400, 7}, 1);
    const Waveform peaks = reduceWaveform(clip, 4);
    REQUIRE(peaks.channels == 1);
    REQUIRE(peaks.columns == 4);
    const app::WaveformColumn* row = peaks.row(0);
    REQUIRE(row != nullptr);
    CHECK(row[0].low == -10);
    CHECK(row[0].high == 10);
    CHECK(row[1].low == -5);
    CHECK(row[1].high == 300);
    CHECK(row[2].low == 0);
    CHECK(row[2].high == 0);
    CHECK(row[3].low == -400);
    CHECK(row[3].high == 7);
    CHECK(peaks.row(1) == nullptr);
}

TEST_CASE("the waveform reduces one row per channel", "[waveform]")
{
    // four stereo frames: left rises, right falls
    const audio::AudioClip clip = makeClip({100, -100, 200, -200, 300, -300, 400, -400}, 2);
    const Waveform peaks = reduceWaveform(clip, 2);
    REQUIRE(peaks.channels == 2);
    REQUIRE(peaks.columns == 2);
    CHECK(peaks.row(0)[0].low == 100);
    CHECK(peaks.row(0)[0].high == 200);
    CHECK(peaks.row(0)[1].low == 300);
    CHECK(peaks.row(0)[1].high == 400);
    CHECK(peaks.row(1)[0].low == -200);
    CHECK(peaks.row(1)[0].high == -100);
    CHECK(peaks.row(1)[1].low == -400);
    CHECK(peaks.row(1)[1].high == -300);
}

TEST_CASE("a width that does not divide the clip still covers every frame", "[waveform]")
{
    // ten frames into three columns: 3, 3 and 4 frames, and nothing left over
    const audio::AudioClip clip = makeClip({1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, 1);
    const Waveform peaks = reduceWaveform(clip, 3);
    REQUIRE(peaks.columns == 3);
    CHECK(peaks.row(0)[0].low == 1);
    CHECK(peaks.row(0)[0].high == 3);
    CHECK(peaks.row(0)[1].low == 4);
    CHECK(peaks.row(0)[1].high == 6);
    CHECK(peaks.row(0)[2].low == 7);
    CHECK(peaks.row(0)[2].high == 10);
}

TEST_CASE("more columns than frames repeats a frame instead of leaving gaps", "[waveform]")
{
    const audio::AudioClip clip = makeClip({5, -5, 9}, 1);
    const Waveform peaks = reduceWaveform(clip, 7);
    REQUIRE(peaks.columns == 7);
    for (u32 column = 0; column < peaks.columns; ++column) {
        const i16 expected = clip.samples[frameOfColumn(column, 7, 3)];
        CHECK(peaks.row(0)[column].low == expected);
        CHECK(peaks.row(0)[column].high == expected);
    }
}

TEST_CASE("an empty clip or a zero width reduces to nothing", "[waveform]")
{
    CHECK(reduceWaveform(makeClip({}, 1), 10).empty());
    CHECK(reduceWaveform(makeClip({1, 2}, 1), 0).empty());
    CHECK(reduceWaveform(makeClip({1, 2}, 0), 10).empty());
}

TEST_CASE("a position is the same in frames, in seconds and in columns", "[waveform]")
{
    CHECK(frameOfSeconds(0.0, 48000, 96000) == 0);
    CHECK(frameOfSeconds(1.0, 48000, 96000) == 48000);
    CHECK(frameOfSeconds(0.5, 24000, 96000) == 12000);
    // past the end lands on the last frame, never outside the clip
    CHECK(frameOfSeconds(10.0, 48000, 96000) == 95999);
    CHECK(frameOfSeconds(-1.0, 48000, 96000) == 0);
    CHECK(frameOfSeconds(1.0, 0, 96000) == 0);

    CHECK(secondsOfFrame(48000, 48000) == 1.0);
    CHECK(secondsOfFrame(0, 48000) == 0.0);
    CHECK(secondsOfFrame(100, 0) == 0.0);

    // a click on a column and the cursor of the frame it named agree
    for (const u32 column : {0u, 1u, 37u, 499u}) {
        CHECK(columnOfFrame(frameOfColumn(column, 500, 96000), 500, 96000) == column);
    }
    CHECK(frameOfColumn(0, 500, 96000) == 0);
    CHECK(frameOfColumn(500, 500, 96000) == 96000);
    CHECK(columnOfFrame(96000, 500, 96000) == 499); // clamped into the view
    CHECK(columnOfFrame(0, 0, 96000) == 0);
}

TEST_CASE("the loop switch decides which frames are played", "[waveform]")
{
    audio::AudioClip clip = makeClip({1, 2, 3, 4, 5, 6, 7, 8}, 1);

    SECTION("no loop points: the whole clip either way")
    {
        CHECK(playRange(clip, false).begin == 0);
        CHECK(playRange(clip, false).end == 8);
        CHECK(playRange(clip, true).begin == 0);
        CHECK(playRange(clip, true).end == 8);
    }

    SECTION("loop points: only with the switch on, and the end is inclusive")
    {
        clip.loop = audio::AudioLoop{2, 5};
        CHECK(playRange(clip, false).begin == 0);
        CHECK(playRange(clip, false).end == 8);
        const app::FrameRange range = playRange(clip, true);
        CHECK(range.begin == 2);
        CHECK(range.end == 6); // frame 5 is played, so the range ends after it
        CHECK(range.length() == 4);
    }

    SECTION("a loop over the whole clip ends one frame before the count")
    {
        clip.loop = audio::AudioLoop{0, 7};
        CHECK(playRange(clip, true).begin == 0);
        CHECK(playRange(clip, true).end == 8);
    }

    SECTION("loop points that make no range fall back to the whole clip")
    {
        clip.loop = audio::AudioLoop{5, 2};
        CHECK(playRange(clip, true).begin == 0);
        CHECK(playRange(clip, true).end == 8);
    }

    SECTION("an empty clip has nothing to play")
    {
        CHECK(playRange(makeClip({}, 1), true).length() == 0);
    }
}

TEST_CASE("the reader walks the clip and wraps at the loop end", "[waveform]")
{
    audio::AudioClip clip = makeClip({1, 2, 3, 4, 5, 6}, 1);
    clip.loop = audio::AudioLoop{1, 3}; // frames 1, 2 and 3

    SECTION("looping starts in the loop and repeats it")
    {
        SoundReader reader(&clip, true);
        CHECK(reader.position() == 1);
        std::vector<i16> out(8, 0);
        CHECK(reader.read(out.data(), 8) == 8);
        CHECK(out == std::vector<i16>{2, 3, 4, 2, 3, 4, 2, 3});
        CHECK(reader.position() == 3);
        CHECK_FALSE(reader.finished());
    }

    SECTION("without looping it plays the whole clip once and stops")
    {
        SoundReader reader(&clip, false);
        CHECK(reader.position() == 0);
        std::vector<i16> out(8, 0);
        CHECK(reader.read(out.data(), 8) == 6);
        CHECK(out == std::vector<i16>{1, 2, 3, 4, 5, 6, 0, 0});
        CHECK(reader.position() == 6);
        CHECK(reader.finished());
        CHECK(reader.read(out.data(), 8) == 0);
    }

    SECTION("a seek is clamped into the range the switch left")
    {
        SoundReader reader(&clip, true);
        reader.seek(0);
        CHECK(reader.position() == 1); // before the loop
        reader.seek(100);
        CHECK(reader.position() == 3); // past its last frame
        reader.setLooping(false);
        reader.seek(5);
        CHECK(reader.position() == 5);
    }

    SECTION("switching the loop on around a position outside it rewinds to it")
    {
        SoundReader reader(&clip, false);
        reader.seek(5);
        reader.setLooping(true);
        CHECK(reader.position() == 1);
        reader.setLooping(false);
        CHECK(reader.position() == 1); // the whole clip covers it, so it stays
    }

    SECTION("a reader without a clip hands out nothing")
    {
        SoundReader reader;
        std::vector<i16> out(4, 0);
        CHECK(reader.read(out.data(), 4) == 0);
        CHECK(reader.finished());
    }
}

TEST_CASE("the reader keeps the channels interleaved", "[waveform]")
{
    const audio::AudioClip clip = makeClip({1, -1, 2, -2, 3, -3}, 2);
    SoundReader reader(&clip, false);
    std::vector<i16> out(8, 0);
    CHECK(reader.read(out.data(), 2) == 2);
    CHECK(out == std::vector<i16>{1, -1, 2, -2, 0, 0, 0, 0});
    CHECK(reader.position() == 2);
}

TEST_CASE("a sound of the game reduces to peaks that are not flat", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    // the jump of the fire beetle: a short one shot, IMA ADPCM at 48 kHz
    const std::filesystem::path packFile = root / "Resources" / "Character Beetle.prp";
    if (!std::filesystem::exists(packFile)) {
        SUCCEED("the beetle pack is not in this installation");
        return;
    }
    const Result<container::Pack> pack = container::Pack::open(packFile);
    REQUIRE(pack);
    const container::AssetRecord* record = pack->findRecord("[FIRE_BEETLE]SFX\\0");
    REQUIRE(record != nullptr);
    const Result<audio::SoundEffect> effect = audio::soundEffectData(*pack, *record);
    REQUIRE(effect);
    CHECK(effect->name == "beet_hop01");
    const Result<audio::AudioClip> clip = audio::decode(effect->data, effect->name);
    REQUIRE(clip);
    CHECK(clip->frameCount() == 3082);

    const Waveform peaks = reduceWaveform(*clip, 600);
    REQUIRE(peaks.columns == 600);
    REQUIRE(peaks.channels == 1);
    size_t loud = 0;
    i16 highest = 0;
    for (u32 column = 0; column < peaks.columns; ++column) {
        const app::WaveformColumn& bar = peaks.row(0)[column];
        CHECK(bar.low <= bar.high);
        if (bar.high > 1000 || bar.low < -1000) {
            ++loud;
        }
        highest = std::max(highest, bar.high);
    }
    // a hop is audible over most of its length, not a spike in a flat line
    CHECK(loud > 200);
    CHECK(highest > 8000);
    CHECK(reduceWaveform(*clip, 3).columns == 3); // and a narrow window still fits
}
