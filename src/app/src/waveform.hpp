#pragma once

#include <th/audio/audio.hpp>
#include <th/core/types.hpp>

#include <optional>
#include <vector>

namespace th::app {

/// One column of the drawn waveform: the extremes of the frames it covers.
/// A column is one pixel wide, so the pair is all that survives of them.
struct WaveformColumn
{
    i16 low = 0;
    i16 high = 0;
};

/// Peaks of a clip reduced to a fixed number of columns, one row per channel.
/// Rows are stored one after another, so a row is a contiguous span.
struct Waveform
{
    u16 channels = 0;
    u32 columns = 0;
    std::vector<WaveformColumn> peaks; // channels * columns, channel by channel

    [[nodiscard]] bool empty() const { return peaks.empty(); }
    /// First column of that channel, or null when the channel is out of range.
    [[nodiscard]] const WaveformColumn* row(u16 channel) const
    {
        return channel < channels ? peaks.data() + static_cast<size_t>(channel) * columns : nullptr;
    }
};

/// Reduces the clip to `columns` columns per channel. Column c covers the
/// frames from c * frames / columns to (c + 1) * frames / columns; when there
/// are more columns than frames that range is empty and the column repeats the
/// one frame it starts on, so a short clip stretches instead of leaving gaps.
[[nodiscard]] Waveform reduceWaveform(const audio::AudioClip& clip, u32 columns);

/// Half open range of frames a player walks.
struct FrameRange
{
    u64 begin = 0;
    u64 end = 0; // one past the last frame played

    [[nodiscard]] u64 length() const { return end > begin ? end - begin : 0; }
};

/// What the loop switch turns the clip into. Looping over a clip with sampler
/// loop points walks those alone; the sampler chunk names the last frame that
/// is played, hence the one added here. Without loop points, or with the
/// switch off, the range is the whole clip.
[[nodiscard]] FrameRange playRange(const audio::AudioClip& clip, bool looping);

/// The same for a clip that is not there: an empty range.
[[nodiscard]] FrameRange playRange(u64 frameCount, const std::optional<audio::AudioLoop>& loop, bool looping);

/// Frames the wrap of that range is smoothed over. The loop points of the
/// game are not brought to zero, so the last frame of a loop and its first
/// stand thousands apart and the wrap is heard as a click; the frames that
/// follow the loop in the clip are what the sound would have gone on with,
/// so they are faded out over the head of the loop as it fades in. Six
/// milliseconds spreads a step of a few thousand into slopes no steeper than
/// the material's own. Zero when there is nothing to fade with: the switch is
/// off, or the range reaches the end of the clip (all but nine of the loops
/// in the game do), or the range is too short for a quarter of it to cover
/// the fade.
[[nodiscard]] u64 wrapCrossfade(const audio::AudioClip& clip, const FrameRange& range, bool looping);

/// Frame a position in seconds lands on, clamped to the clip.
[[nodiscard]] u64 frameOfSeconds(double seconds, u32 sampleRate, u64 frameCount);
[[nodiscard]] double secondsOfFrame(u64 frame, u32 sampleRate);

/// First frame of a column of a `columns` wide waveform, and the column a
/// frame is drawn in. The two are the inverse of each other on the frames a
/// column starts on, which is what a click on the waveform needs.
[[nodiscard]] u64 frameOfColumn(u32 column, u32 columns, u64 frameCount);
[[nodiscard]] u32 columnOfFrame(u64 frame, u32 columns, u64 frameCount);

/// Walks a clip for the audio device: hands out interleaved frames and keeps
/// the position, wrapping at the end of the range while the loop switch is on.
/// Kept free of the device so the boundaries are decided in one place the
/// tests can drive.
class SoundReader
{
public:
    SoundReader() = default;
    SoundReader(const audio::AudioClip* clip, bool looping);

    /// Copies at most `frames` frames into `out` (channels samples each) and
    /// moves the position. Returns how many frames were written; zero means
    /// the clip is over and nothing loops it back.
    [[nodiscard]] u64 read(i16* out, u64 frames);

    [[nodiscard]] u64 position() const { return m_position; }
    /// Moves the position; a frame outside the range is clamped into it.
    void seek(u64 frame);

    [[nodiscard]] bool looping() const { return m_looping; }
    /// Switches looping. The position is kept where it is, so turning the
    /// switch on in the middle of a clip with loop points still plays on.
    void setLooping(bool looping);

    [[nodiscard]] const FrameRange& range() const { return m_range; }
    /// True once the position walked past the range with looping off.
    [[nodiscard]] bool finished() const;

    /// Frames of the crossfade laid over every wrap; see wrapCrossfade().
    [[nodiscard]] u64 crossfadeFrames() const { return m_crossfade; }

private:
    /// Mixes the clip past the loop end into the `count` frames of the head
    /// that start `done` frames into the fade. The count of frames handed out
    /// does not change, so the position and the clock are left alone.
    void blendWrap(i16* out, u64 done, u64 count) const;

    const audio::AudioClip* m_clip = nullptr;
    FrameRange m_range;
    bool m_looping = false;
    u64 m_position = 0;
    u64 m_crossfade = 0; // length of the fade
    u64 m_wrapFade = 0;  // frames of it still to be mixed
};

/// Whether a clip that plays has come to its end: the reader ran out and the
/// output has played every frame it was handed, or the output is gone. A
/// looping reader never runs out, so only a lost output ends it.
[[nodiscard]] bool clipOver(bool readerFinished, u64 heldFrames, bool outputGone);

/// When the output of a clip that played out is let go. The end is signalled
/// at once; the output is stopped a fixed time later, because the frames still
/// held are an estimate and a stop drops what the device has not played. An
/// output started after the end was seen (Play again, the next step of Play
/// all) is a new one, and this release never closes it.
class OutputRelease
{
public:
    explicit OutputRelease(u64 delayMs) : m_delayMs(delayMs) {}

    /// The end was seen at `nowMs`, the output having been started `starts`
    /// times so far.
    void arm(u64 nowMs, u64 starts);
    void disarm() { m_armed = false; }
    [[nodiscard]] bool armed() const { return m_armed; }
    /// Whether the output may be stopped at `nowMs`: armed, the delay passed and
    /// no start since the end.
    [[nodiscard]] bool due(u64 nowMs, u64 starts) const;
    /// Milliseconds until the release is due, 0 when it is or never will be.
    [[nodiscard]] u64 waitMs(u64 nowMs) const;

private:
    u64 m_delayMs = 0;
    u64 m_armedAtMs = 0;
    u64 m_starts = 0;
    bool m_armed = false;
};

} // namespace th::app
