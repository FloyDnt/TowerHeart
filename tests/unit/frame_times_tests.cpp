// The frame text of the status bar read off the paints of the viewport. No
// window.

#include "frame_times.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <vector>

using namespace th::app;
using Catch::Approx;

namespace {

/// Paints every `stepMs` from `startMs` for `count` paints while the view
/// animates through them, the first one after a pause; the readings they
/// complete.
std::vector<FrameTimes::Window> flight(FrameTimes& times, double startMs, double stepMs, int count)
{
    std::vector<FrameTimes::Window> readings;
    for (int i = 0; i < count; ++i) {
        if (const std::optional<FrameTimes::Window> window = times.paint(startMs + stepMs * i, i > 0)) {
            readings.push_back(*window);
        }
    }
    return readings;
}

} // namespace

TEST_CASE("the gaps between paints of an animating view are frames", "[app][frames]")
{
    FrameTimes times;
    // sixty paints 17 ms apart: 59 frames, the window full after 59 of them
    const std::vector<FrameTimes::Window> readings = flight(times, 1000.0, 17.0, 60);
    REQUIRE(readings.size() == 1);
    CHECK(readings[0].frames == 59);
    CHECK(readings[0].meanMs == Approx(17.0));
    CHECK(readings[0].maxMs == Approx(17.0));
    // the paint after the window starts the next one
    CHECK_FALSE(times.paint(1000.0 + 17.0 * 60, true));
}

TEST_CASE("a pause between two flights is no frame and never the longest", "[app][frames]")
{
    FrameTimes times;
    // a hold of 400 ms, a pause of 300 ms with the key let go, a hold of 2 s:
    // the 316 ms between the last paint of the first hold and the first of
    // the second are no frame, and the readings hold 16 ms frames alone
    CHECK(flight(times, 0.0, 16.0, 26).empty());
    std::vector<FrameTimes::Window> readings = flight(times, 716.0, 16.0, 130);
    REQUIRE(readings.size() == 2);
    for (const FrameTimes::Window& window : readings) {
        CHECK(window.maxMs == Approx(16.0));
        CHECK(window.meanMs == Approx(16.0));
    }
    // a paint a click asked for between two holds starts the window anew too
    times.reset();
    CHECK(flight(times, 0.0, 16.0, 40).empty());
    CHECK_FALSE(times.paint(1200.0, false));
    readings = flight(times, 1300.0, 20.0, 60);
    REQUIRE(readings.size() == 1);
    CHECK(readings[0].maxMs == Approx(20.0));
}

TEST_CASE("a window of a second gives the mean and the longest frame", "[app][frames]")
{
    FrameTimes times;
    CHECK_FALSE(times.paint(0.0, false));
    // frames of 10, 20, 30, ... ms while the view animates: 10 + ... + 140 =
    // 1050 ms fills the window after fourteen frames
    double now = 0.0;
    std::optional<FrameTimes::Window> window;
    for (int i = 1; i <= 14; ++i) {
        now += 10.0 * i;
        window = times.paint(now, true);
        if (i < 14) {
            CHECK_FALSE(window);
        }
    }
    REQUIRE(window);
    CHECK(window->frames == 14);
    CHECK(window->meanMs == Approx(1050.0 / 14.0));
    CHECK(window->maxMs == Approx(140.0));
    // a long frame of an animating view is a frame: a stall shows as such
    CHECK_FALSE(times.paint(now + 600.0, true));
    const std::optional<FrameTimes::Window> stalled = times.paint(now + 1100.0, true);
    REQUIRE(stalled);
    CHECK(stalled->maxMs == Approx(600.0));
    CHECK(stalled->frames == 2);
}
