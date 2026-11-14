#include "frame_times.hpp"

#include <algorithm>

namespace th::app {

std::optional<FrameTimes::Window> FrameTimes::paint(double nowMs, bool animatedThrough)
{
    const std::optional<double> last = m_lastPaintMs;
    m_lastPaintMs = nowMs;
    if (!last || !animatedThrough) {
        // the view stood still before this paint: what it waited is no frame
        m_sumMs = 0.0;
        m_maxMs = 0.0;
        m_frames = 0;
        return std::nullopt;
    }
    const double frameMs = std::max(nowMs - *last, 0.0);
    m_sumMs += frameMs;
    m_maxMs = std::max(m_maxMs, frameMs);
    ++m_frames;
    if (m_sumMs < kWindowMs) {
        return std::nullopt;
    }
    const Window window{m_sumMs / m_frames, m_maxMs, m_frames};
    m_sumMs = 0.0;
    m_maxMs = 0.0;
    m_frames = 0;
    return window;
}

void FrameTimes::reset()
{
    m_lastPaintMs.reset();
    m_sumMs = 0.0;
    m_maxMs = 0.0;
    m_frames = 0;
}

} // namespace th::app
