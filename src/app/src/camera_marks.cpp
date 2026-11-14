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

} // namespace th::app
