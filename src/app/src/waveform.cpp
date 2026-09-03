#include "waveform.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace th::app {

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
    // a position outside the new range (the loop region shrank around it)
    // starts the region from its beginning rather than ending the clip
    if (m_position < m_range.begin || m_position >= m_range.end) {
        m_position = m_range.begin;
    }
}

void SoundReader::seek(u64 frame)
{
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
        }
        const u64 run = std::min(frames - written, m_range.end - m_position);
        std::memcpy(out + written * stride, m_clip->samples.data() + m_position * stride,
                    static_cast<size_t>(run) * stride * sizeof(i16));
        m_position += run;
        written += run;
    }
    return written;
}

} // namespace th::app
