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
/// view leaves the camera (StandingCamera).
struct CameraMarks
{
    std::vector<u32> frames; // in the order of the body
    u32 hiddenMarker = 0;    // 0: every marker is drawn
};

/// The marks for the cameras of the picked body (`bodyCameras`, empty when
/// none is picked or a shot plays) while the view stands in `standingCamera`
/// (0: in none).
[[nodiscard]] CameraMarks cameraMarks(std::span<const u32> bodyCameras, u32 standingCamera);

/// The camera the view stands in. The view goes into a camera by standIn()
/// alone; it stays there while the eye stays inside the mark of that camera
/// (render::eyeInsideMark()), whatever a pick of a panel, a look or a step
/// inside the mark does, and leaves it once the eye is out: out stays out,
/// wherever the eye goes after, until the next standIn().
class StandingCamera
{
public:
    void standIn(u32 cameraId) { m_camera = cameraId; }
    void leave() { m_camera = 0; }
    /// The eye moved; `insideMark` says it is still inside the mark of the
    /// camera stood in. True when the view left the camera with this move.
    bool eyeMoved(bool insideMark);
    /// The camera the view stands in, 0 for none.
    [[nodiscard]] u32 camera() const { return m_camera; }

private:
    u32 m_camera = 0;
};

} // namespace th::app
