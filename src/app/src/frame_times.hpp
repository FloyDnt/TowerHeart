#pragma once

#include <optional>

// The frame text of the status bar: the mean and the longest frame of one
// window of painting. Free of Qt, so the viewport and the tests run the same
// arithmetic.
namespace th::app {

/// The frames of the viewport, read off the paints. A gap between two paints
/// is a frame only while the view animates through it: the frame timer ran
/// from the paint before to this one, in one run (a flight, a clip, a
/// cutscene). The first paint after a pause (a key let go and pressed again,
/// a paint a click asked for) starts the window anew, so a pause is never a
/// frame and never the longest one.
class FrameTimes
{
public:
    /// Painting this long makes one reading.
    static constexpr double kWindowMs = 1000.0;

    /// One reading: the mean and the longest frame of a window.
    struct Window
    {
        double meanMs = 0.0;
        double maxMs = 0.0;
        unsigned frames = 0;
    };

    /// A paint at `nowMs` of a steady clock; `animatedThrough` says the view
    /// animated without a break since the paint before. The window this
    /// paint completes, if it does.
    std::optional<Window> paint(double nowMs, bool animatedThrough);

    /// The window under way is forgotten: another document is shown.
    void reset();

private:
    std::optional<double> m_lastPaintMs;
    double m_sumMs = 0.0;
    double m_maxMs = 0.0;
    unsigned m_frames = 0;
};

} // namespace th::app
