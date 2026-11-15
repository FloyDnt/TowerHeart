// Reduction of a clip to the columns the sound document draws, the mapping
// between a position in frames, in seconds and in columns, and the loop
// boundaries the transport walks. All of it is plain arithmetic over an
// AudioClip, so the player is left with nothing but the audio device, which no
// test touches: there is no sound card on the machine that runs these.
#include "test_env.hpp"

#include <th/audio/audio.hpp>
#include <th/container/pack.hpp>
#include <th/core/content_root.hpp>
#include <th/core/file.hpp>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>
#include <waveform.hpp>

using namespace th;
using namespace th::test;
using app::clipOver;
using app::columnOfFrame;
using app::frameOfColumn;
using app::frameOfSeconds;
using app::OutputRelease;
using app::playRange;
using app::reduceWaveform;
using app::secondsOfFrame;
using app::SoundReader;
using app::Waveform;
using app::wrapCrossfade;

namespace {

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

/// Biggest step between neighbouring frames of one channel over `count`
/// frames from `first`. A click is exactly that: one step far larger than the
/// ones around it.
i32 biggestStep(const std::vector<i16>& frames, size_t first, size_t count)
{
    i32 largest = 0;
    for (size_t frame = first + 1; frame < first + count; ++frame) {
        largest = std::max(largest, std::abs(static_cast<i32>(frames[frame]) - static_cast<i32>(frames[frame - 1])));
    }
    return largest;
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

TEST_CASE("a clip is over when the output has played what the reader handed out", "[waveform]")
{
    const audio::AudioClip clip = makeClip({1, 2, 3, 4, 5, 6}, 1);
    std::vector<i16> out(16, 0);

    SECTION("the reader ran out while the output still holds frames: not yet")
    {
        SoundReader reader(&clip, false);
        CHECK(reader.read(out.data(), 16) == 6);
        REQUIRE(reader.finished());
        CHECK_FALSE(clipOver(reader.finished(), 6, false));
        CHECK_FALSE(clipOver(reader.finished(), 1, false)); // a frame still in the device
    }

    SECTION("the output ran dry after the reader ran out: over")
    {
        SoundReader reader(&clip, false);
        CHECK(reader.read(out.data(), 16) == 6);
        CHECK(clipOver(reader.finished(), 0, false));
    }

    SECTION("an output that ran dry while the reader has more is an underrun, not the end")
    {
        SoundReader reader(&clip, false);
        CHECK(reader.read(out.data(), 3) == 3);
        CHECK_FALSE(clipOver(reader.finished(), 0, false));
    }

    SECTION("a looping reader never ends; only a lost output does")
    {
        SoundReader reader(&clip, true);
        for (int pass = 0; pass < 8; ++pass) {
            CHECK(reader.read(out.data(), 16) == 16);
        }
        CHECK_FALSE(reader.finished());
        CHECK_FALSE(clipOver(reader.finished(), 0, false));
        CHECK(clipOver(reader.finished(), 0, true));
    }
}

TEST_CASE("the output of a finished clip is let go a fixed time after the end", "[waveform]")
{
    OutputRelease release(200);
    CHECK_FALSE(release.due(1000, 1)); // never armed

    SECTION("due once the delay passed, with nothing started since")
    {
        release.arm(1000, 1);
        CHECK_FALSE(release.due(1000, 1));
        CHECK_FALSE(release.due(1199, 1));
        CHECK(release.waitMs(1150) == 50);
        CHECK(release.due(1200, 1));
        CHECK(release.due(5000, 1));
        CHECK(release.waitMs(1200) == 0);
    }

    SECTION("a start after the end is a new output the release never closes")
    {
        release.arm(1000, 1);
        CHECK_FALSE(release.due(1100, 2)); // Play again at the end
        CHECK_FALSE(release.due(1300, 2)); // the next step of Play all, 50 to 150 ms on
        CHECK_FALSE(release.due(9000, 2));
    }

    SECTION("a stop or a seek disarms it")
    {
        release.arm(1000, 1);
        release.disarm();
        CHECK_FALSE(release.armed());
        CHECK_FALSE(release.due(1300, 1));
        CHECK(release.waitMs(1100) == 0);
    }

    SECTION("armed again at a later end, the delay counts from that end")
    {
        release.arm(1000, 1);
        release.arm(1500, 2);
        CHECK_FALSE(release.due(1600, 2));
        CHECK(release.due(1700, 2));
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

TEST_CASE("the wrap of a loop is crossfaded instead of stepped across", "[waveform]")
{
    // a ramp: neighbouring frames are one apart, so any step over one is the
    // seam and nothing else. The loop is the first half, the second half is
    // what the clip goes on with and what the fade mixes in.
    std::vector<i16> ramp(9600);
    for (size_t frame = 0; frame < ramp.size(); ++frame) {
        ramp[frame] = static_cast<i16>(frame);
    }
    audio::AudioClip clip = makeClip(ramp, 1, 48000);
    clip.loop = audio::AudioLoop{0, 4799};

    SoundReader reader(&clip, true);
    REQUIRE(reader.range().end == 4800);
    REQUIRE(reader.crossfadeFrames() == 288); // 6 ms at 48 kHz

    std::vector<i16> out(9600, 0);
    REQUIRE(reader.read(out.data(), 9600) == 9600);

    // the first pass is the clip untouched: the fade belongs to the wrap
    CHECK(std::vector<i16>(out.begin(), out.begin() + 4800) ==
          std::vector<i16>(clip.samples.begin(), clip.samples.begin() + 4800));
    // and the second pass ends in the clip untouched as well
    CHECK(std::vector<i16>(out.begin() + 4800 + 288, out.end()) ==
          std::vector<i16>(clip.samples.begin() + 288, clip.samples.begin() + 4800));

    // the raw seam steps by the whole loop, the faded one by a fraction of it
    const i32 raw = std::abs(static_cast<i32>(clip.samples[0]) - static_cast<i32>(clip.samples[4799]));
    CHECK(raw == 4799);
    const i32 faded = biggestStep(out, 4700, 500); // across the seam and out of the fade
    CHECK(faded <= 20);                            // the step spread over 288 frames
    CHECK(faded * 100 < raw);
}

TEST_CASE("the crossfade leaves the count of frames and the position alone", "[waveform]")
{
    std::vector<i16> ramp(400);
    for (size_t frame = 0; frame < ramp.size(); ++frame) {
        ramp[frame] = static_cast<i16>(frame * 8);
    }
    audio::AudioClip clip = makeClip(ramp, 1, 48000);
    clip.loop = audio::AudioLoop{0, 199};

    SoundReader reader(&clip, true);
    REQUIRE(reader.crossfadeFrames() == 50); // a quarter of the loop, not 6 ms
    std::vector<i16> out(1000, 0);
    // three laps and a bit, handed out in uneven chunks that cut the fade
    CHECK(reader.read(out.data(), 30) == 30);
    CHECK(reader.position() == 30);
    CHECK(reader.read(out.data(), 190) == 190);
    CHECK(reader.position() == 20);
    CHECK(reader.read(out.data(), 600) == 600);
    CHECK(reader.position() == 20);
    CHECK_FALSE(reader.finished());

    SECTION("a seek drops the fade of a seam that is not played next")
    {
        SoundReader plain(&clip, true);
        std::vector<i16> lap(200, 0);
        CHECK(plain.read(lap.data(), 200) == 200);
        plain.seek(0); // the wrap the fade was for did not happen
        std::vector<i16> head(50, 0);
        CHECK(plain.read(head.data(), 50) == 50);
        CHECK(head == std::vector<i16>(clip.samples.begin(), clip.samples.begin() + 50));
    }
}

TEST_CASE("a clip the fade has nothing to work with is handed out as it is", "[waveform]")
{
    const audio::AudioClip whole = makeClip({1, 2, 3, 4, 5, 6, 7, 8}, 1, 48000);

    SECTION("no loop points: repeating the clip has nothing past its end")
    {
        SoundReader reader(&whole, true);
        CHECK(reader.crossfadeFrames() == 0);
        std::vector<i16> out(16, 0);
        CHECK(reader.read(out.data(), 16) == 16);
        CHECK(out == std::vector<i16>{1, 2, 3, 4, 5, 6, 7, 8, 1, 2, 3, 4, 5, 6, 7, 8});
    }

    SECTION("loop points that reach the end of the clip, as 59 of the 68 do")
    {
        audio::AudioClip clip = whole;
        clip.loop = audio::AudioLoop{0, 7};
        SoundReader reader(&clip, true);
        CHECK(reader.crossfadeFrames() == 0);
        std::vector<i16> out(12, 0);
        CHECK(reader.read(out.data(), 12) == 12);
        CHECK(out == std::vector<i16>{1, 2, 3, 4, 5, 6, 7, 8, 1, 2, 3, 4});
    }

    SECTION("the switch off: the clip ends where it ends, fade or no fade")
    {
        audio::AudioClip clip = whole;
        clip.loop = audio::AudioLoop{0, 3};
        SoundReader reader(&clip, false);
        CHECK(reader.crossfadeFrames() == 0);
        CHECK(wrapCrossfade(clip, playRange(clip, true), true) == 1); // a quarter of four frames
        std::vector<i16> out(10, 0);
        CHECK(reader.read(out.data(), 10) == 8);
        CHECK(out == std::vector<i16>{1, 2, 3, 4, 5, 6, 7, 8, 0, 0});
    }
}

TEST_CASE("the loop of the game that clicks is smoothed at the seam", "[game]")
{
    const std::filesystem::path root = gameRoot();
    if (root.empty() || !std::filesystem::exists(root)) {
        SUCCEED("TH_GAME_ROOT is not set");
        return;
    }
    // the only loop of the game that is a real subrange of its clip, and the
    // one the seam is heard on: the loop points are not brought to zero
    const std::filesystem::path packFile = root / "Resources" / "Character Overseer.prp";
    if (!std::filesystem::exists(packFile)) {
        SUCCEED("the overseer pack is not in this installation");
        return;
    }
    const Result<container::Pack> pack = container::Pack::open(packFile);
    REQUIRE(pack);
    const container::AssetRecord* record = pack->findRecord("[OVERSEER]SFX\\40");
    REQUIRE(record != nullptr);
    const Result<audio::SoundEffect> effect = audio::soundEffectData(*pack, *record);
    REQUIRE(effect);
    CHECK(effect->name == "FieldLoopDying");
    const Result<audio::AudioClip> clip = audio::decode(effect->data, effect->name);
    REQUIRE(clip);
    REQUIRE(clip->frameCount() == 179755);
    REQUIRE(clip->sampleRate == 44100);
    REQUIRE(clip->loop);
    CHECK(clip->loop->start == 0);
    CHECK(clip->loop->end == 97253);

    // the data of the seam: the last frame of the loop against its first
    CHECK(clip->samples[97253] == 15997);
    CHECK(clip->samples[0] == 1506);
    const i32 rawSeam = 15997 - 1506;
    CHECK(rawSeam == 14491);
    // against what the material steps by on its own, twenty frames either side
    const i32 material = std::max(biggestStep(clip->samples, 97234, 20), biggestStep(clip->samples, 0, 20));
    CHECK(material == 2043);

    SoundReader reader(&*clip, true);
    REQUIRE(reader.range().end == 97254);
    REQUIRE(reader.crossfadeFrames() == 265); // 6 ms at 44.1 kHz

    std::vector<i16> out(97254 + 300, 0);
    REQUIRE(reader.read(out.data(), out.size()) == out.size());
    CHECK(out[97253] == 15997); // up to the wrap the loop is handed out as it is
    const i32 seam = std::abs(static_cast<i32>(out[97254]) - static_cast<i32>(out[97253]));
    CHECK(seam == 604); // a step of the kind the material makes, not a click
    CHECK(seam < material);
    CHECK(seam * 20 < rawSeam);
    // and the fade leaves nothing steeper than the two sides have themselves
    const i32 steepest = std::max(biggestStep(clip->samples, 0, 265), biggestStep(clip->samples, 96989, 265));
    CHECK(biggestStep(out, 97253, 267) <= steepest);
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
