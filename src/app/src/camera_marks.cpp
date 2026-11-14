#include "camera_marks.hpp"

namespace th::app {

CameraMarks cameraMarks(std::span<const u32> bodyCameras, u32 standingCamera)
{
    CameraMarks marks;
    marks.hiddenMarker = standingCamera;
    marks.frames.reserve(bodyCameras.size());
    for (const u32 id : bodyCameras) {
        if (id != standingCamera || standingCamera == 0) {
            marks.frames.push_back(id);
        }
    }
    return marks;
}

bool StandingCamera::eyeMoved(bool insideMark)
{
    if (m_camera == 0 || insideMark) {
        return false;
    }
    m_camera = 0;
    return true;
}

} // namespace th::app
