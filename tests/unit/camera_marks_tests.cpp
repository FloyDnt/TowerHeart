// The marks the viewport draws for the cameras of a map while the view
// stands in one of them. No window.

#include "camera_marks.hpp"

#include <catch2/catch_test_macros.hpp>
#include <vector>

using namespace th;
using namespace th::app;

TEST_CASE("the camera the view stands in keeps its marker and its frame out", "[app][cutscene]")
{
    // a body of four cameras picked in the Cutscenes panel; the view stands in
    // the third, the camera of the event clicked
    const std::vector<u32> body{268436321, 268436322, 268436325, 268436326};
    const u32 stoodIn = 268436325;

    // a click on the event: the view stands in its camera, the other three are framed
    CameraMarks marks = cameraMarks(body, stoodIn);
    CHECK(marks.frames == std::vector<u32>{268436321, 268436322, 268436326});
    CHECK(marks.hiddenMarker == stoodIn);

    // a click on the body row moves no eye: its frame and its marker stay out
    marks = cameraMarks(body, stoodIn);
    CHECK(marks.hiddenMarker == stoodIn);
    CHECK(marks.frames.size() == 3);

    // a shot that plays frames nothing; the camera stood in stays hidden
    marks = cameraMarks({}, stoodIn);
    CHECK(marks.frames.empty());
    CHECK(marks.hiddenMarker == stoodIn);

    // the view left it (a fly step, a look, a framing): every frame and marker
    marks = cameraMarks(body, 0);
    CHECK(marks.frames == body);
    CHECK(marks.hiddenMarker == 0);

    // a camera of another body: its marker out, the frames of the body all in
    marks = cameraMarks(body, 268436400);
    CHECK(marks.frames == body);
    CHECK(marks.hiddenMarker == 268436400);
}

TEST_CASE("the view leaves a camera once its eye is out of the mark and comes back only by standing in it",
          "[app][cutscene]")
{
    StandingCamera standing;
    CHECK(standing.camera() == 0);
    standing.standIn(268436325);
    // a pick of a panel, a look, a step that stays inside the mark: still in it
    CHECK_FALSE(standing.eyeMoved(true));
    CHECK(standing.camera() == 268436325);
    // the first position outside the mark: the view leaves the camera, once
    CHECK(standing.eyeMoved(false));
    CHECK(standing.camera() == 0);
    CHECK_FALSE(standing.eyeMoved(false));
    // out stays out when the eye comes back into the mark
    CHECK_FALSE(standing.eyeMoved(true));
    CHECK(standing.camera() == 0);
    // standing in it is the one way back; a framing or a preset leaves at once
    standing.standIn(268436325);
    CHECK(standing.camera() == 268436325);
    standing.leave();
    CHECK(standing.camera() == 0);
}
