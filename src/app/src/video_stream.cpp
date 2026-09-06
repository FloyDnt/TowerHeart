#include "video_stream.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace th::app {
namespace {

/// The read cursor is only cut off the front of the buffer once it has walked
/// this far, so that a running player moves samples about a few times a second
/// instead of on every pull.
constexpr size_t kCompactFrom = 1 << 16;

} // namespace

size_t FrameQueue::size() const
{
    const std::lock_guard lock(m_mutex);
    return m_frames.size();
}

bool FrameQueue::full() const
{
    const std::lock_guard lock(m_mutex);
    return m_frames.size() >= m_capacity;
}

bool FrameQueue::push(VideoFrameSlot&& frame)
{
    const std::lock_guard lock(m_mutex);
    if (m_frames.size() >= m_capacity) {
        return false;
    }
    m_frames.push_back(std::move(frame));
    return true;
}

bool FrameQueue::pop(VideoFrameSlot& out)
{
    const std::lock_guard lock(m_mutex);
    if (m_frames.empty()) {
        return false;
    }
    out = std::move(m_frames.front());
    m_frames.pop_front();
    return true;
}

size_t FrameQueue::dueCount(double seconds) const
{
    const std::lock_guard lock(m_mutex);
    size_t due = 0;
    for (const VideoFrameSlot& frame : m_frames) {
        if (frame.timeSeconds > seconds) {
            break;
        }
        ++due;
    }
    return due;
}

void FrameQueue::clear()
{
    const std::lock_guard lock(m_mutex);
    for (VideoFrameSlot& frame : m_frames) {
        if (m_spares.size() < m_capacity) {
            m_spares.push_back(std::move(frame.rgba));
        }
    }
    m_frames.clear();
}

Bytes FrameQueue::takeSpare()
{
    const std::lock_guard lock(m_mutex);
    if (m_spares.empty()) {
        return {};
    }
    Bytes buffer = std::move(m_spares.back());
    m_spares.pop_back();
    return buffer;
}

void FrameQueue::recycle(Bytes&& buffer)
{
    const std::lock_guard lock(m_mutex);
    if (m_spares.size() < m_capacity) {
        m_spares.push_back(std::move(buffer));
    }
}

size_t framesDue(const double* times, size_t count, double seconds)
{
    size_t due = 0;
    while (due < count && times[due] <= seconds) {
        ++due;
    }
    return due;
}

void AudioRing::reset(u16 channels, u32 sampleRate, u64 retainFrames)
{
    const std::lock_guard lock(m_mutex);
    m_data.clear();
    m_read = 0;
    m_channels = channels;
    m_sampleRate = sampleRate;
    m_retain = retainFrames;
    m_handed = 0;
    m_underrun = 0;
}

void AudioRing::push(const std::vector<i16>& samples)
{
    if (samples.empty()) {
        return;
    }
    const std::lock_guard lock(m_mutex);
    m_data.insert(m_data.end(), samples.begin(), samples.end());
    compact();
}

u64 AudioRing::read(i16* out, u64 frames)
{
    const std::lock_guard lock(m_mutex);
    if (m_channels == 0 || frames == 0) {
        return 0;
    }
    const size_t wanted = static_cast<size_t>(frames) * m_channels;
    const size_t have = m_data.size() - m_read;
    const size_t real = std::min(wanted, have);
    std::copy_n(m_data.data() + m_read, real, out);
    std::fill(out + real, out + wanted, i16{0});
    m_read += real;
    m_handed += frames;
    m_underrun += (wanted - real) / m_channels;
    compact();
    return real / m_channels;
}

u64 AudioRing::skip(u64 frames)
{
    const std::lock_guard lock(m_mutex);
    if (m_channels == 0) {
        return 0;
    }
    const size_t wanted = static_cast<size_t>(frames) * m_channels;
    const size_t moved = std::min(wanted, m_data.size() - m_read);
    m_read += moved;
    m_handed += frames;
    m_underrun += (wanted - moved) / m_channels;
    compact();
    return moved / m_channels;
}

u64 AudioRing::giveBack(u64 frames)
{
    const std::lock_guard lock(m_mutex);
    if (m_channels == 0) {
        return 0;
    }
    const size_t wanted = std::min(static_cast<size_t>(frames) * m_channels, m_read);
    m_read -= wanted;
    const u64 back = wanted / m_channels;
    m_handed = m_handed > back ? m_handed - back : 0;
    return back;
}

void AudioRing::clear()
{
    const std::lock_guard lock(m_mutex);
    m_data.clear();
    m_read = 0;
    m_handed = 0;
    m_underrun = 0;
}

u64 AudioRing::availableFrames() const
{
    const std::lock_guard lock(m_mutex);
    return m_channels ? (m_data.size() - m_read) / m_channels : 0;
}

u64 AudioRing::handedFrames() const
{
    const std::lock_guard lock(m_mutex);
    return m_handed;
}

u64 AudioRing::underrunFrames() const
{
    const std::lock_guard lock(m_mutex);
    return m_underrun;
}

void AudioRing::compact()
{
    const size_t keep = static_cast<size_t>(m_retain) * m_channels;
    if (m_read < kCompactFrom || m_read <= keep) {
        return;
    }
    const size_t drop = m_read - keep;
    m_data.erase(m_data.begin(), m_data.begin() + static_cast<std::ptrdiff_t>(drop));
    m_read -= drop;
}

double audioClockSeconds(double baseSeconds, u64 handedFrames, u64 pendingFrames, u32 sampleRate)
{
    if (sampleRate == 0) {
        return baseSeconds;
    }
    const u64 played = handedFrames > pendingFrames ? handedFrames - pendingFrames : 0;
    return baseSeconds + static_cast<double>(played) / sampleRate;
}

u32 frameIndexOfSeconds(double seconds, double fps, u32 frameCount)
{
    if (fps <= 0 || frameCount == 0) {
        return 0;
    }
    const double index = std::floor(seconds * fps);
    if (index <= 0) {
        return 0;
    }
    if (index >= frameCount - 1) {
        return frameCount - 1;
    }
    return static_cast<u32>(index);
}

double secondsOfFrameIndex(u32 index, double fps)
{
    return fps > 0 ? index / fps : 0.0;
}

} // namespace th::app
