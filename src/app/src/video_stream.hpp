#pragma once

#include <th/core/types.hpp>

#include <cstddef>
#include <deque>
#include <mutex>
#include <vector>

namespace th::app {

/// One decoded picture waiting for its turn on screen: RGBA8, top row first,
/// as the decoder hands it over.
struct VideoFrameSlot
{
    u32 index = 0;
    double timeSeconds = 0;
    Bytes rgba;
};

/// Pictures the decoding thread has run ahead with. Bounded, because a frame
/// of 1280 x 720 in RGBA is 3.5 MB and the decoder outruns playback many
/// times over; the thread waits on a full queue instead of filling memory.
/// Buffers of frames that were shown or dropped come back as spares, so a
/// running player allocates nothing per frame.
class FrameQueue
{
public:
    explicit FrameQueue(size_t capacity) : m_capacity(capacity ? capacity : 1) {}

    [[nodiscard]] size_t capacity() const { return m_capacity; }
    [[nodiscard]] size_t size() const;
    [[nodiscard]] bool empty() const { return size() == 0; }
    [[nodiscard]] bool full() const;

    /// Adds a frame at the back; false when the queue is full, which is the
    /// signal to the decoding thread to wait.
    bool push(VideoFrameSlot&& frame);
    /// Takes the oldest frame; false when the queue is empty.
    bool pop(VideoFrameSlot& out);

    /// Pictures whose time has come at `seconds`; see framesDue().
    [[nodiscard]] size_t dueCount(double seconds) const;

    /// Drops every frame, keeping the buffers as spares. What a seek does.
    void clear();

    /// A buffer to decode into, empty when no spare is kept. It is the right
    /// size already, so the decoder's resize costs nothing.
    [[nodiscard]] Bytes takeSpare();
    /// Hands a buffer back for the next frame to be decoded into.
    void recycle(Bytes&& buffer);

private:
    mutable std::mutex m_mutex;
    std::deque<VideoFrameSlot> m_frames;
    std::vector<Bytes> m_spares;
    size_t m_capacity;
};

/// How many of the queued pictures the clock at `seconds` has reached, over
/// their times in order. The player shows the last of them and drops the rest:
/// a clock that jumped forward is caught up with in one step instead of
/// playing the pictures in between at once. Zero means the picture on screen
/// is still the right one.
[[nodiscard]] size_t framesDue(const double* times, size_t count, double seconds);

/// Samples decoded ahead of the audio device, interleaved 16 bit as the audio
/// clips of the tool carry them. Bink hands the sound over in packets that
/// cover several pictures - 885 of the 1 178 frames of the attract video carry
/// samples and the rest carry none - so the player buffers them itself rather
/// than playing a frame's worth at a time.
///
/// The count of frames handed to the device is the player's clock, which is
/// why nothing here silently loses or repeats a frame: silence written into a
/// gap is counted the same as a sample, because the device plays it for just
/// as long.
class AudioRing
{
public:
    /// Empties the buffer and takes the format of the track. `retainFrames`
    /// is how far back giveBack() can reach.
    void reset(u16 channels, u32 sampleRate, u64 retainFrames);

    void push(const std::vector<i16>& samples);

    /// Fills `out` with `frames` frames, writing silence where the buffer has
    /// run dry, and returns how many frames of it were real samples. Called on
    /// the thread the device pulls from.
    u64 read(i16* out, u64 frames);

    /// Drops frames without playing them and counts them as handed out, so
    /// the clock moves with them. Stepping the picture forward uses this to
    /// take the sound along.
    u64 skip(u64 frames);

    /// Takes back frames the device was given but never played, as far as the
    /// retained history reaches, and returns how many. A pause drops what the
    /// device still holds, and this is what puts them back in front of the
    /// read cursor so the sound goes on where it was cut off.
    u64 giveBack(u64 frames);

    void clear();

    [[nodiscard]] u16 channels() const { return m_channels; }
    [[nodiscard]] u32 sampleRate() const { return m_sampleRate; }
    /// Frames waiting to be played.
    [[nodiscard]] u64 availableFrames() const;
    /// Frames handed to the device since the last clear, silence included.
    [[nodiscard]] u64 handedFrames() const;
    /// Frames of silence written into gaps since the last clear.
    [[nodiscard]] u64 underrunFrames() const;

private:
    void compact();

    mutable std::mutex m_mutex;
    std::vector<i16> m_data;
    size_t m_read = 0; // samples of m_data already handed out
    u16 m_channels = 0;
    u32 m_sampleRate = 0;
    u64 m_retain = 0;
    u64 m_handed = 0;
    u64 m_underrun = 0;
};

/// Where the sound has reached, in seconds of the file: the position the
/// buffer was filled from plus what the device has actually played, which is
/// what it was handed less what it still holds. This is the master clock of
/// the player whenever the file has a track, and 16 of the 17 in the game do.
[[nodiscard]] double audioClockSeconds(double baseSeconds, u64 handedFrames, u64 pendingFrames, u32 sampleRate);

/// Picture a position in seconds lands on, and the other way round. Bink
/// stores the frame rate as a fraction and none of the files is at exactly
/// thirty, so the rate is carried as a double rather than rounded.
[[nodiscard]] u32 frameIndexOfSeconds(double seconds, double fps, u32 frameCount);
[[nodiscard]] double secondsOfFrameIndex(u32 index, double fps);

} // namespace th::app
