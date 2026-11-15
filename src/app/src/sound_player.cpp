#include "sound_player.hpp"

#include <th/core/log.hpp>

#include <QTimer>

#include <algorithm>
#include <utility>

namespace th::app {
namespace {

/// How often the position line and the waveform cursor are refreshed while a
/// clip plays. Fast enough to look continuous, slow enough that a 189 second
/// clip does not repaint the window for nothing.
constexpr int kClockMs = 33;

/// The clock once the reader ran out: the end of the clip, and the pause of
/// Play all that counts from it, is seen within this of the last frame heard.
constexpr int kDrainClockMs = 5;

} // namespace

SoundPlayer::SoundPlayer(QObject* parent) : QObject(parent)
{
    m_clock = new QTimer(this);
    m_clock->setInterval(kClockMs);
    connect(m_clock, &QTimer::timeout, this, [this]() {
        bool drained = false;
        {
            const std::lock_guard lock(m_mutex);
            drained = m_reader.finished();
        }
        m_clock->setInterval(drained ? kDrainClockMs : kClockMs);
        if (clipOver(drained, m_output.heldFrames(), m_output.stopped())) {
            // the device is left to run dry rather than stopped: a stop drops
            // what it still holds, and that is an estimate, not a reading; it
            // is let go at the next start, stop, seek or clip
            m_clock->stop();
            setPlaying(false);
        }
        emit positionChanged();
    });
    m_output.setVolume(static_cast<float>(m_volume) / 100.0f);
}

SoundPlayer::~SoundPlayer()
{
    // the device pulls through m_reader, so it lets go before the members do
    m_output.stop();
}

void SoundPlayer::setClip(std::shared_ptr<const audio::AudioClip> clip)
{
    m_output.stop();
    m_clock->stop();
    m_playing = false;
    m_clip = std::move(clip);
    {
        const std::lock_guard lock(m_mutex);
        m_reader = SoundReader(m_clip.get(), m_looping);
    }
    emit playingChanged(false);
    emit positionChanged();
}

u64 SoundPlayer::pull(i16* out, u64 frames)
{
    const std::lock_guard lock(m_mutex);
    return m_reader.read(out, frames);
}

bool SoundPlayer::startOutput()
{
    if (!m_clip) {
        return false;
    }
    const Status started = m_output.start(m_clip->sampleRate, m_clip->channels,
                                          [this](i16* out, u64 frames) { return pull(out, frames); });
    if (!started) {
        log::error("sound", "{}", started.error().message);
        emit failed(QString::fromStdString(started.error().message));
        return false;
    }
    return true;
}

void SoundPlayer::play()
{
    if (!m_clip || m_playing) {
        return;
    }
    {
        const std::lock_guard lock(m_mutex);
        if (m_reader.finished()) {
            m_reader.seek(m_reader.range().begin); // play again from the start
        }
    }
    if (!startOutput()) {
        return;
    }
    m_clock->start();
    setPlaying(true);
}

void SoundPlayer::pause()
{
    if (!m_playing) {
        return;
    }
    // the device is dropped rather than suspended: what it still holds would
    // be played on resume and the position line would jump back
    const u64 frame = positionFrame();
    m_output.stop();
    m_clock->stop();
    {
        const std::lock_guard lock(m_mutex);
        m_reader.seek(frame);
    }
    setPlaying(false);
    emit positionChanged();
}

void SoundPlayer::stop()
{
    m_output.stop();
    m_clock->stop();
    {
        const std::lock_guard lock(m_mutex);
        m_reader.seek(m_reader.range().begin);
    }
    setPlaying(false);
    emit positionChanged();
}

void SoundPlayer::setPlaying(bool playing)
{
    if (m_playing == playing) {
        return;
    }
    m_playing = playing;
    emit playingChanged(playing);
}

void SoundPlayer::setLooping(bool looping)
{
    if (m_looping == looping) {
        return;
    }
    m_looping = looping;
    const bool wasPlaying = m_playing;
    const u64 frame = positionFrame();
    if (wasPlaying) {
        m_output.stop(); // the queued frames belong to the old range
        m_clock->stop();
    }
    {
        const std::lock_guard lock(m_mutex);
        m_reader.setLooping(looping);
        if (frame >= m_reader.range().begin && frame < m_reader.range().end) {
            m_reader.seek(frame);
        }
    }
    if (wasPlaying) {
        if (startOutput()) {
            m_clock->start();
        } else {
            setPlaying(false);
        }
    }
    emit positionChanged();
}

void SoundPlayer::setVolume(int percent)
{
    m_volume = std::clamp(percent, 0, 100);
    m_output.setVolume(static_cast<float>(m_volume) / 100.0f);
}

void SoundPlayer::seekFrame(u64 frame)
{
    if (!m_clip) {
        return;
    }
    const bool wasPlaying = m_playing;
    if (wasPlaying) {
        // whatever the device already holds is of the old position
        m_output.stop();
        m_clock->stop();
    }
    {
        const std::lock_guard lock(m_mutex);
        m_reader.seek(frame);
    }
    if (wasPlaying) {
        if (startOutput()) {
            m_clock->start();
        } else {
            setPlaying(false);
        }
    }
    emit positionChanged();
}

void SoundPlayer::seekSeconds(double seconds)
{
    if (!m_clip) {
        return;
    }
    seekFrame(frameOfSeconds(seconds, m_clip->sampleRate, m_clip->frameCount()));
}

u64 SoundPlayer::positionFrame() const
{
    u64 handed = 0;
    FrameRange range;
    {
        const std::lock_guard lock(m_mutex);
        handed = m_reader.position();
        range = m_reader.range();
    }
    if (!m_playing) {
        return handed;
    }
    // the reader is ahead of the ear by whatever the device still holds
    const u64 held = m_output.heldFrames();
    const u64 length = range.length();
    if (m_looping && length > 0) {
        const u64 walked = handed >= range.begin ? handed - range.begin : 0;
        return range.begin + (walked + length - held % length) % length;
    }
    return handed > range.begin + held ? handed - held : range.begin;
}

FrameRange SoundPlayer::range() const
{
    const std::lock_guard lock(m_mutex);
    return m_reader.range();
}

} // namespace th::app
