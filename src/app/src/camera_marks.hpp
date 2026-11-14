#pragma once

#include <th/core/types.hpp>

#include <span>
#include <vector>

// The marks the viewport draws for the cameras of a map (item 102) while the
// view stands in one of them. Free of Qt, so the viewport and the tests run
// the same code.
namespace th::app {

/// What the viewport draws of the cameras of the map: the frames round the
/// cameras of the picked cutscene body and which marker is left out. The eye
/// stands inside the camera it stands in, so the marker and the frame of that
/// one would fill the view; they stay out whatever the panels pick, until the
/// view leaves the camera (a fly step, a look, a framing, a preset, another
/// camera, another map).
struct CameraMarks
{
    std::vector<u32> frames; // in the order of the body
    u32 hiddenMarker = 0;    // 0: every marker is drawn
};

/// The marks for the cameras of the picked body (`bodyCameras`, empty when
/// none is picked or a shot plays) while the view stands in `standingCamera`
/// (0: in none).
[[nodiscard]] CameraMarks cameraMarks(std::span<const u32> bodyCameras, u32 standingCamera);

} // namespace th::app
