#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <functional>
#include <memory>

namespace th::app {

/// The audio device the player writes frames to. It is the only place the
/// multimedia module is used, so the player, the document and the tests stay
/// free of it; a build without the module links the stub, which reports that
/// playback is not in the binary instead of pretending to play.
class SoundOutput
{
public:
    /// Fills `out` with at most `frames` interleaved frames and returns how
    /// many it wrote; fewer than asked ends the stream. Called on the thread
    /// the device pulls from, not on the UI thread.
    using Pull = std::function<u64(i16* out, u64 frames)>;

    SoundOutput();
    ~SoundOutput();
    SoundOutput(const SoundOutput&) = delete;
    SoundOutput& operator=(const SoundOutput&) = delete;

    /// True when this build can play at all.
    [[nodiscard]] static bool available();

    /// Opens the default device for that format and starts pulling frames.
    /// A device already open is closed first.
    [[nodiscard]] Status start(u32 sampleRate, u16 channels, Pull pull);
    void stop();

    /// Holds the frames back without dropping the device, so the position
    /// stays where it is.
    void suspend();
    void resume();

    /// 0..1 as the slider reads it, applied to the device right away and kept
    /// for the next start(). The device is given the amplitude that fraction
    /// sounds like, not the fraction itself.
    void setVolume(float volume);

    /// Frames the sink has taken but not written into the device yet.
    [[nodiscard]] u64 pendingFrames() const;

    /// Frames handed out that have not been heard yet: those the sink still
    /// buffers and those it gave the device ahead of the wall clock. The sink
    /// empties its buffer into the device tens of milliseconds before the
    /// device plays the last of it, and a stop drops what the device holds.
    /// The wall clock counts from the start, so the estimate leaves out the
    /// time the device took to begin playing and any time the stream stood
    /// still: it runs early by those, never late.
    [[nodiscard]] u64 heldFrames() const;

    /// The device is gone: it ran to the end of the stream, or it was lost.
    /// A device that merely has nothing to play this instant is not stopped.
    [[nodiscard]] bool stopped() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace th::app
