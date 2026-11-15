#include "waveform.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace th::app {
namespace {

/// Length of the fade over a wrap. Long enough to bring the step of a loop
/// point down to the slope of the material around it, short enough that the
/// seam is not heard as a swell.
constexpr double kCrossfadeSeconds = 0.006;

} // namespace

Waveform reduceWaveform(const audio::AudioClip& clip, u32 columns)
{
    Waveform out;
    const u64 frames = clip.frameCount();
    if (columns == 0 || frames == 0 || clip.channels == 0) {
        return out;
    }
    out.channels = clip.channels;
    out.columns = columns;
    out.peaks.assign(static_cast<size_t>(out.channels) * columns, WaveformColumn{});

    const size_t stride = clip.channels;
    for (u32 column = 0; column < columns; ++column) {
        const u64 first = frameOfColumn(column, columns, frames);
        u64 last = frameOfColumn(column + 1, columns, frames);
        if (last <= first) {
            last = first + 1; // more columns than frames: one frame per column
        }
        for (u16 channel = 0; channel < out.channels; ++channel) {
            const i16* sample = clip.samples.data() + static_cast<size_t>(first) * stride + channel;
            i16 low = *sample;
            i16 high = low;
            for (u64 frame = first + 1; frame < last; ++frame) {
                sample += stride;
                low = std::min(low, *sample);
                high = std::max(high, *sample);
            }
            out.peaks[static_cast<size_t>(channel) * columns + column] = WaveformColumn{low, high};
        }
    }
    return out;
}

FrameRange playRange(u64 frameCount, const std::optional<audio::AudioLoop>& loop, bool looping)
{
    if (frameCount == 0) {
        return FrameRange{};
    }
    if (!looping || !loop) {
        return FrameRange{0, frameCount};
    }
    // the sampler chunk stores the last frame that is played, not the one
    // after it (a clip looping over its whole length ends at frames - 1)
    const u64 begin = std::min(loop->start, frameCount - 1);
    const u64 end = std::min(loop->end + 1, frameCount);
    return end > begin ? FrameRange{begin, end} : FrameRange{0, frameCount};
}

FrameRange playRange(const audio::AudioClip& clip, bool looping)
{
    return playRange(clip.frameCount(), clip.loop, looping);
}

u64 wrapCrossfade(const audio::AudioClip& clip, const FrameRange& range, bool looping)
{
    const u64 frames = clip.frameCount();
    if (!looping || range.length() == 0 || range.end >= frames) {
        return 0;
    }
    const u64 fade = static_cast<u64>(kCrossfadeSeconds * clip.sampleRate + 0.5);
    return std::min({fade, range.length() / 4, frames - range.end});
}

u64 frameOfSeconds(double seconds, u32 sampleRate, u64 frameCount)
{
    if (sampleRate == 0 || frameCount == 0 || !(seconds > 0.0)) {
        return 0;
    }
    const double frame = seconds * static_cast<double>(sampleRate);
    if (frame >= static_cast<double>(frameCount - 1)) {
        return frameCount - 1;
    }
    return static_cast<u64>(frame);
}

double secondsOfFrame(u64 frame, u32 sampleRate)
{
    return sampleRate ? static_cast<double>(frame) / sampleRate : 0.0;
}

u64 frameOfColumn(u32 column, u32 columns, u64 frameCount)
{
    if (columns == 0 || frameCount == 0) {
        return 0;
    }
    if (column >= columns) {
        return frameCount;
    }
    return static_cast<u64>(column) * frameCount / columns;
}

u32 columnOfFrame(u64 frame, u32 columns, u64 frameCount)
{
    if (columns == 0 || frameCount == 0) {
        return 0;
    }
    if (frame >= frameCount) {
        return columns - 1;
    }
    return static_cast<u32>(frame * columns / frameCount);
}

SoundReader::SoundReader(const audio::AudioClip* clip, bool looping) : m_clip(clip), m_looping(looping)
{
    if (m_clip != nullptr) {
        m_range = playRange(*m_clip, looping);
        m_crossfade = wrapCrossfade(*m_clip, m_range, looping);
        m_position = m_range.begin;
    }
}

void SoundReader::setLooping(bool looping)
{
    if (m_looping == looping || m_clip == nullptr) {
        m_looping = looping;
        return;
    }
    m_looping = looping;
    m_range = playRange(*m_clip, looping);
    m_crossfade = wrapCrossfade(*m_clip, m_range, looping);
    m_wrapFade = 0;
    // a position outside the new range (the loop region shrank around it)
    // starts the region from its beginning rather than ending the clip
    if (m_position < m_range.begin || m_position >= m_range.end) {
        m_position = m_range.begin;
    }
}

void SoundReader::seek(u64 frame)
{
    m_wrapFade = 0; // the seam the fade belonged to is not the one played next
    if (m_clip == nullptr || m_range.length() == 0) {
        m_position = 0;
        return;
    }
    m_position = std::clamp(frame, m_range.begin, m_range.end - 1);
}

bool SoundReader::finished() const
{
    return m_clip == nullptr || m_position >= m_range.end;
}

bool clipOver(bool readerFinished, u64 heldFrames, bool outputGone)
{
    return outputGone || (readerFinished && heldFrames == 0);
}

void OutputRelease::arm(u64 nowMs, u64 starts)
{
    m_armedAtMs = nowMs;
    m_starts = starts;
    m_armed = true;
}

bool OutputRelease::due(u64 nowMs, u64 starts) const
{
    return m_armed && starts == m_starts && nowMs >= m_armedAtMs + m_delayMs;
}

u64 OutputRelease::waitMs(u64 nowMs) const
{
    const u64 at = m_armedAtMs + m_delayMs;
    return m_armed && nowMs < at ? at - nowMs : 0;
}

void SoundReader::blendWrap(i16* out, u64 done, u64 count) const
{
    const u64 length = m_crossfade;
    const size_t stride = m_clip->channels;
    // what the clip goes on with past the loop end, frame for frame against
    // the head of the loop that is being handed out
    const i16* tail = m_clip->samples.data() + (m_range.end + done) * stride;
    for (u64 frame = 0; frame < count; ++frame) {
        const i64 rise = static_cast<i64>(done + frame + 1);
        const i64 fall = static_cast<i64>(length) - rise; // the two add up to the length
        for (size_t channel = 0; channel < stride; ++channel) {
            const size_t sample = frame * stride + channel;
            const i64 mixed = (static_cast<i64>(out[sample]) * rise + static_cast<i64>(tail[sample]) * fall) /
                              static_cast<i64>(length);
            out[sample] = static_cast<i16>(mixed);
        }
    }
}

u64 SoundReader::read(i16* out, u64 frames)
{
    if (m_clip == nullptr || out == nullptr || frames == 0 || m_range.length() == 0) {
        return 0;
    }
    const size_t stride = m_clip->channels;
    u64 written = 0;
    while (written < frames) {
        if (m_position >= m_range.end) {
            if (!m_looping) {
                break;
            }
            m_position = m_range.begin;
            m_wrapFade = m_crossfade;
        }
        const u64 run = std::min(frames - written, m_range.end - m_position);
        std::memcpy(out + written * stride, m_clip->samples.data() + m_position * stride,
                    static_cast<size_t>(run) * stride * sizeof(i16));
        if (m_wrapFade > 0) {
            const u64 count = std::min(run, m_wrapFade);
            blendWrap(out + written * stride, m_crossfade - m_wrapFade, count);
            m_wrapFade -= count;
        }
        m_position += run;
        written += run;
    }
    return written;
}

} // namespace th::app
