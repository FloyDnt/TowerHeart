// Boundaries of the video player: the queue the decoding thread fills, the
// picture the sound clock picks out of it and the buffer that holds samples
// arriving in packets. All of it is plain arithmetic over timestamps and
// samples, so no test here opens a file or a sound device; the [game] case at
// the end is the one that puts a real decoder behind the same queue.

#include <th/video/video.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <vector>
#include <video_stream.hpp>

using namespace th;
using app::audioClockSeconds;
using app::AudioRing;
using app::frameIndexOfSeconds;
using app::FrameQueue;
using app::framesDue;
using app::secondsOfFrameIndex;
using app::VideoFrameSlot;
using Catch::Approx;

namespace {

std::filesystem::path gameRoot()
{
    const char* env = std::getenv("TH_GAME_ROOT");
    return env ? std::filesystem::path(env) : std::filesystem::path();
}

/// A picture of the size the player would hand about, filled with one value so
/// that a test can tell one buffer from another.
VideoFrameSlot makeSlot(u32 index, double seconds, size_t bytes = 8, u8 fill = 0)
{
    VideoFrameSlot slot;
    slot.index = index;
    slot.timeSeconds = seconds;
    slot.rgba.assign(bytes, fill);
    return slot;
}

/// Samples counting up from `first`, so the order they come back in is visible.
std::vector<i16> ramp(i16 first, size_t count)
{
    std::vector<i16> samples(count);
    for (size_t i = 0; i < count; ++i) {
        samples[i] = static_cast<i16>(first + static_cast<i16>(i));
    }
    return samples;
}

} // namespace

TEST_CASE("the frame queue holds what the decoder runs ahead by", "[video]")
{
    FrameQueue queue(3);
    CHECK(queue.capacity() == 3);
    CHECK(queue.empty());
    CHECK_FALSE(queue.full());

    for (u32 i = 0; i < 3; ++i) {
        REQUIRE(queue.push(makeSlot(i, i / 30.0)));
    }
    CHECK(queue.size() == 3);
    CHECK(queue.full());
    // a full queue is what stops the decoding thread; it does not grow
    CHECK_FALSE(queue.push(makeSlot(3, 0.1)));
    CHECK(queue.size() == 3);

    VideoFrameSlot slot;
    REQUIRE(queue.pop(slot));
    CHECK(slot.index == 0);
    REQUIRE(queue.pop(slot));
    CHECK(slot.index == 1);
    REQUIRE(queue.pop(slot));
    CHECK(slot.index == 2);
    CHECK_FALSE(queue.pop(slot));
    CHECK(queue.empty());
}

TEST_CASE("buffers of frames that are gone are decoded into again", "[video]")
{
    FrameQueue queue(2);
    CHECK(queue.takeSpare().empty()); // nothing has been through yet

    REQUIRE(queue.push(makeSlot(0, 0.0, 64)));
    REQUIRE(queue.push(makeSlot(1, 0.1, 64)));
    queue.clear(); // what a seek does
    CHECK(queue.empty());

    const Bytes first = queue.takeSpare();
    CHECK(first.size() == 64);
    CHECK(queue.takeSpare().size() == 64);
    CHECK(queue.takeSpare().empty());

    // and a picture that was shown comes back the same way
    queue.recycle(Bytes(64, 0));
    CHECK(queue.takeSpare().size() == 64);
}

TEST_CASE("the picture is picked by the clock, not by the count of ticks", "[video]")
{
    // thirty a second, as the videos of the game run
    const std::vector<double> times{0.0, 1 / 30.0, 2 / 30.0, 3 / 30.0, 4 / 30.0};

    CHECK(framesDue(times.data(), times.size(), -0.001) == 0);
    CHECK(framesDue(times.data(), times.size(), 0.0) == 1);
    CHECK(framesDue(times.data(), times.size(), 0.02) == 1);
    CHECK(framesDue(times.data(), times.size(), 1 / 30.0) == 2);
    // a clock that jumped forward takes the pictures in between with it, so
    // the player drops them in one step instead of racing through them
    CHECK(framesDue(times.data(), times.size(), 0.1) == 4);
    CHECK(framesDue(times.data(), times.size(), 10.0) == times.size());
    CHECK(framesDue(nullptr, 0, 1.0) == 0);
}

TEST_CASE("the queue answers the same question over the frames it holds", "[video]")
{
    FrameQueue queue(4);
    for (u32 i = 0; i < 4; ++i) {
        REQUIRE(queue.push(makeSlot(i, i / 30.0)));
    }
    CHECK(queue.dueCount(-1.0) == 0);
    CHECK(queue.dueCount(0.0) == 1);
    CHECK(queue.dueCount(2 / 30.0) == 3);
    CHECK(queue.dueCount(1.0) == 4);

    VideoFrameSlot slot;
    REQUIRE(queue.pop(slot));
    // the head walked on, and so did the answer
    CHECK(queue.dueCount(0.0) == 0);
    CHECK(queue.dueCount(2 / 30.0) == 2);
}

TEST_CASE("the sound clock counts what the device played, not what it was given", "[video]")
{
    // 44 100 Hz, the rate of ten of the seventeen videos
    CHECK(audioClockSeconds(0.0, 0, 0, 44100) == Approx(0.0));
    CHECK(audioClockSeconds(0.0, 44100, 0, 44100) == Approx(1.0));
    // what the device still holds is not heard yet
    CHECK(audioClockSeconds(0.0, 44100, 4410, 44100) == Approx(0.9));
    // and a seek moves the whole clock, it does not restart it
    CHECK(audioClockSeconds(20.0, 22050, 0, 44100) == Approx(20.5));
    CHECK(audioClockSeconds(20.0, 0, 1000, 44100) == Approx(20.0)); // never runs backwards
    CHECK(audioClockSeconds(3.0, 1000, 0, 0) == Approx(3.0));       // no track, no clock
}

TEST_CASE("a position in seconds and a picture are the same thing", "[video]")
{
    // the attract video: 1 178 pictures at 30.00003 a second
    constexpr double fps = 30.00003;
    CHECK(frameIndexOfSeconds(0.0, fps, 1178) == 0);
    CHECK(frameIndexOfSeconds(-5.0, fps, 1178) == 0);
    CHECK(frameIndexOfSeconds(1.0, fps, 1178) == 30);
    CHECK(frameIndexOfSeconds(20.0, fps, 1178) == 600);
    CHECK(frameIndexOfSeconds(1000.0, fps, 1178) == 1177); // clamped to the file
    CHECK(frameIndexOfSeconds(1.0, 0.0, 1178) == 0);       // nothing to count with
    CHECK(frameIndexOfSeconds(1.0, fps, 0) == 0);

    CHECK(secondsOfFrameIndex(600, fps) == Approx(19.99998).epsilon(1e-6));
    CHECK(secondsOfFrameIndex(0, fps) == Approx(0.0));
    CHECK(secondsOfFrameIndex(10, 0.0) == Approx(0.0));
}

TEST_CASE("the sound buffer takes packets and hands out device fulls", "[video]")
{
    AudioRing ring;
    ring.reset(1, 44100, 44100);
    CHECK(ring.channels() == 1);
    CHECK(ring.sampleRate() == 44100);
    CHECK(ring.availableFrames() == 0);

    // a Bink packet covers several pictures, and the pictures in between carry
    // none at all: what the buffer takes has nothing to do with what it gives
    ring.push(ramp(1, 100));
    ring.push({});
    ring.push(ramp(101, 50));
    CHECK(ring.availableFrames() == 150);

    std::vector<i16> out(64);
    CHECK(ring.read(out.data(), 64) == 64);
    CHECK(out.front() == 1);
    CHECK(out.back() == 64);
    CHECK(ring.availableFrames() == 86);
    CHECK(ring.handedFrames() == 64);
    CHECK(ring.underrunFrames() == 0);

    // the rest, and past it: the gap is silence and the device plays it for
    // just as long, so the clock counts it
    out.assign(100, -1);
    CHECK(ring.read(out.data(), 100) == 86);
    CHECK(out[85] == 150);
    CHECK(out[86] == 0);
    CHECK(out[99] == 0);
    CHECK(ring.availableFrames() == 0);
    CHECK(ring.handedFrames() == 164);
    CHECK(ring.underrunFrames() == 14);
}

TEST_CASE("stereo frames are counted as frames, not as samples", "[video]")
{
    AudioRing ring;
    ring.reset(2, 48000, 48000);
    ring.push(ramp(1, 20)); // ten frames of two channels
    CHECK(ring.availableFrames() == 10);

    std::vector<i16> out(8);
    CHECK(ring.read(out.data(), 4) == 4);
    CHECK(out[0] == 1);
    CHECK(out[7] == 8);
    CHECK(ring.availableFrames() == 6);
    CHECK(ring.handedFrames() == 4);
}

TEST_CASE("a pause puts back what the device never played", "[video]")
{
    AudioRing ring;
    ring.reset(1, 1000, 1000);
    ring.push(ramp(1, 500));

    std::vector<i16> out(300);
    CHECK(ring.read(out.data(), 300) == 300);
    CHECK(ring.handedFrames() == 300);

    // the device held a hundred of them when the transport was stopped
    CHECK(ring.giveBack(100) == 100);
    CHECK(ring.handedFrames() == 200);
    CHECK(ring.availableFrames() == 300);
    CHECK(ring.read(out.data(), 10) == 10);
    CHECK(out.front() == 201); // and the sound goes on where it was cut off

    // never further back than the buffer kept
    AudioRing small;
    small.reset(1, 1000, 0);
    small.push(ramp(1, 10));
    CHECK(small.read(out.data(), 10) == 10);
    CHECK(small.giveBack(1000) == 10);
}

TEST_CASE("stepping a picture forward takes the sound with it", "[video]")
{
    AudioRing ring;
    ring.reset(1, 30000, 30000);
    ring.push(ramp(1, 3000));

    // one picture of a thirty a second video is a thousand frames of sound
    CHECK(ring.skip(1000) == 1000);
    CHECK(ring.handedFrames() == 1000);
    CHECK(audioClockSeconds(0.0, ring.handedFrames(), 0, ring.sampleRate()) == Approx(1 / 30.0));

    std::vector<i16> out(4);
    CHECK(ring.read(out.data(), 4) == 4);
    CHECK(out.front() == 1001);

    // and stepping past what is buffered is a gap like any other
    CHECK(ring.skip(5000) == 1996);
    CHECK(ring.underrunFrames() == 3004);
    CHECK(ring.handedFrames() == 6004); // the four frames read in between count too
}

TEST_CASE("clearing the sound buffer starts the clock over", "[video]")
{
    AudioRing ring;
    ring.reset(1, 1000, 1000);
    ring.push(ramp(1, 100));
    std::vector<i16> out(100);
    CHECK(ring.read(out.data(), 100) == 100);
    CHECK(ring.handedFrames() == 100);

    ring.clear(); // what a seek does before the file is walked to its target
    CHECK(ring.availableFrames() == 0);
    CHECK(ring.handedFrames() == 0);
    CHECK(ring.underrunFrames() == 0);
    CHECK(ring.channels() == 1); // the format of the track stays
    CHECK(ring.sampleRate() == 1000);
}

TEST_CASE("a long run of the sound buffer does not grow without end", "[video]")
{
    AudioRing ring;
    ring.reset(2, 48000, 48000);
    std::vector<i16> out(2048);
    // a minute of stereo at 48 kHz, in the packets and pulls of a real run
    for (int i = 0; i < 3000; ++i) {
        ring.push(ramp(static_cast<i16>(i), 2048));
        CHECK(ring.read(out.data(), 1024) == 1024);
    }
    CHECK(ring.handedFrames() == 3072000);
    CHECK(ring.underrunFrames() == 0);
    CHECK(ring.availableFrames() == 0);
}

TEST_CASE("the first pictures of the attract video go through the queue in order", "[game][video]")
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
    REQUIRE(info.audioSampleRate == 44100);
    REQUIRE(info.audioChannels == 1);

    FrameQueue queue(10);
    AudioRing ring;
    ring.reset(info.audioChannels, info.audioSampleRate, info.audioSampleRate);

    // the player's worker thread, run here by hand: decode while there is room
    video::VideoFrame frame;
    double base = 0;
    bool baseSet = false;
    u32 decoded = 0;
    std::vector<double> times;
    while (!queue.full()) {
        const Result<bool> more = (*decoder)->next(frame);
        REQUIRE(more);
        REQUIRE(*more);
        if (!frame.audio.empty() && !baseSet) {
            base = frame.audioStartSeconds;
            baseSet = true;
        }
        ring.push(frame.audio);
        VideoFrameSlot slot;
        slot.index = frame.index;
        slot.timeSeconds = frame.timeSeconds;
        slot.rgba = std::move(frame.rgba);
        frame.rgba = queue.takeSpare();
        REQUIRE(queue.push(std::move(slot)));
        times.push_back(frame.timeSeconds);
        ++decoded;
    }
    CHECK(decoded == 10);
    CHECK(queue.size() == 10);
    // the sound of the file begins where the picture does, and the first
    // pictures already carry more than a tenth of a second of it
    CHECK(baseSet);
    CHECK(base == Approx(0.0).margin(1e-6));
    CHECK(ring.availableFrames() > 0);

    // the times come in order and a picture apart, and nothing is repeated
    for (size_t i = 1; i < times.size(); ++i) {
        INFO("picture " << i);
        CHECK(times[i] > times[i - 1]);
        CHECK(times[i] - times[i - 1] == Approx(1 / info.fps).epsilon(1e-6));
    }

    // the sound clock walks the queue from front to back, one picture at a
    // time and never more than one behind
    u32 shown = 0;
    for (u64 handed = 0; handed <= ring.availableFrames(); handed += info.audioSampleRate / 240) {
        const double clock = audioClockSeconds(base, handed, 0, info.audioSampleRate);
        const size_t due = queue.dueCount(clock);
        for (size_t i = 0; i < due; ++i) {
            VideoFrameSlot slot;
            REQUIRE(queue.pop(slot));
            CHECK(slot.index == shown);
            CHECK(slot.rgba.size() == static_cast<size_t>(info.width) * info.height * 4);
            queue.recycle(std::move(slot.rgba));
            ++shown;
        }
    }
    CHECK(shown > 0);
    CHECK(shown == 10 - queue.size());
}
