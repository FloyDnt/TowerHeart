#include "video_player.hpp"

#include <th/core/log.hpp>

#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>

namespace th::app {
namespace {

/// Pictures the decoder may run ahead by. A frame of 1280 x 720 in RGBA is
/// 3.5 MB, so this is the memory the player costs; a third of a second is well
/// past what the audio device holds, and the decoder fills it back twenty six
/// times faster than it drains.
constexpr size_t kQueueFrames = 10;

/// Sound kept behind the read cursor, so a pause can put back what the device
/// was given and never played.
constexpr u64 kRetainSeconds = 1;

/// How often the picture, the position line and the slider are refreshed. Half
/// a frame of the thirty the videos run at, so no picture waits a whole tick
/// for its turn.
constexpr int kClockMs = 16;

} // namespace

VideoPlayer::VideoPlayer(QObject* parent) : QObject(parent), m_frames(kQueueFrames)
{
    m_clock = new QTimer(this);
    m_clock->setInterval(kClockMs);
    connect(m_clock, &QTimer::timeout, this, &VideoPlayer::tick);
    m_output.setVolume(static_cast<float>(m_volume) / 100.0f);
}

VideoPlayer::~VideoPlayer()
{
    // the device pulls through m_audio and the worker writes to it, so both
    // let go before the members do
    m_output.stop();
    stopWorker();
}

void VideoPlayer::setSink(FrameSink sink)
{
    m_sink = std::move(sink);
}

void VideoPlayer::setDecoder(std::shared_ptr<video::VideoDecoder> decoder)
{
    m_output.stop();
    m_clock->stop();
    stopWorker();
    m_playing = false;
    m_draining = false;
    m_position = 0;
    m_clockBase = 0;
    m_head = 0;
    m_lastTime = 0;
    m_frames.clear();
    m_scratch = video::VideoFrame();
    m_decoder = std::move(decoder);
    if (!m_decoder) {
        m_info = video::VideoInfo();
        m_audio.reset(0, 0, 0);
        setBusy(false);
        if (m_sink) {
            (void)m_sink(Bytes(), 0, 0);
        }
        emit playingChanged(false);
        emit positionChanged();
        return;
    }
    m_info = m_decoder->info();
    m_audio.reset(m_info.audioChannels, m_info.audioSampleRate,
                  static_cast<u64>(m_info.audioSampleRate) * kRetainSeconds);
    {
        const std::lock_guard lock(m_mutex);
        m_quit = false;
        m_ended = false;
        m_baseSet = false;
        m_baseSeconds = 0;
        m_seekTime = 0;
        m_seekDone = 0;
        m_seekWanted = 1; // the first fill is a seek to the start of the file
        m_seekPending = true;
        m_seekTo = 0;
        m_error.clear();
    }
    m_resumeAfterSeek = false;
    setBusy(true);
    startWorker();
    m_clock->start();
    emit playingChanged(false);
    emit positionChanged();
}

void VideoPlayer::startWorker()
{
    m_worker = std::thread([this] { run(); });
}

void VideoPlayer::wakeWorker()
{
    // notified with the lock held on purpose: the state the worker waits on
    // (a free place in the queue) is kept in the queue's own mutex, so a
    // notify from outside this one could land between its test and its wait
    const std::lock_guard lock(m_mutex);
    m_wake.notify_one();
}

void VideoPlayer::stopWorker()
{
    if (!m_worker.joinable()) {
        return;
    }
    {
        const std::lock_guard lock(m_mutex);
        m_quit = true;
        m_wake.notify_one();
    }
    m_worker.join();
}

void VideoPlayer::run()
{
    for (;;) {
        std::unique_lock lock(m_mutex);
        m_wake.wait(lock, [this] { return m_quit || m_seekPending || (!m_ended && !m_frames.full()); });
        if (m_quit) {
            return;
        }
        if (m_seekPending) {
            const double target = m_seekTo;
            const u64 generation = m_seekWanted;
            m_seekPending = false;
            lock.unlock();
            performSeek(target);
            lock.lock();
            m_seekDone = generation;
            continue;
        }
        lock.unlock();
        (void)decodeOne();
    }
}

bool VideoPlayer::decodeOne()
{
    const Result<bool> more = m_decoder->next(m_scratch);
    if (!more) {
        const std::lock_guard lock(m_mutex);
        m_error = more.error().message;
        m_ended = true;
        return false;
    }
    if (!*more) {
        const std::lock_guard lock(m_mutex);
        m_ended = true;
        return false;
    }
    m_head = m_scratch.index + 1;
    m_lastTime = m_scratch.timeSeconds;
    if (!m_scratch.audio.empty()) {
        {
            const std::lock_guard lock(m_mutex);
            if (!m_baseSet) {
                // where the buffered sound belongs in the file, which is not
                // where the picture it arrived with belongs
                m_baseSeconds = m_scratch.audioStartSeconds;
                m_baseSet = true;
            }
        }
        m_audio.push(m_scratch.audio);
    }
    VideoFrameSlot slot;
    slot.index = m_scratch.index;
    slot.timeSeconds = m_scratch.timeSeconds;
    slot.rgba = std::move(m_scratch.rgba);
    m_scratch.rgba = m_frames.takeSpare();
    (void)m_frames.push(std::move(slot));
    return true;
}

void VideoPlayer::performSeek(double seconds)
{
    const u32 target = frameIndexOfSeconds(seconds, m_info.fps, m_info.frameCount);
    m_frames.clear();
    m_audio.clear();
    {
        const std::lock_guard lock(m_mutex);
        m_ended = false;
        m_baseSet = false;
        m_baseSeconds = 0;
        m_seekTime = 0;
        m_error.clear();
    }
    if (target < m_head) {
        if (const Status back = m_decoder->rewind(); !back) {
            const std::lock_guard lock(m_mutex);
            m_error = back.error().message;
            m_ended = true;
            return;
        }
        m_head = 0;
    }
    // Bink carries no index of its pictures, so the only way to a position is
    // to walk there; what is decoded on the way is thrown out
    while (m_head < target) {
        const Result<bool> more = m_decoder->next(m_scratch);
        if (!more) {
            const std::lock_guard lock(m_mutex);
            m_error = more.error().message;
            m_ended = true;
            return;
        }
        if (!*more) {
            const std::lock_guard lock(m_mutex);
            m_ended = true;
            return;
        }
        m_head = m_scratch.index + 1;
    }
    // the target picture, and enough after it for the sound to say where the
    // buffer now stands: not every picture of a Bink file carries samples
    double first = 0;
    bool any = false;
    for (;;) {
        if (!decodeOne()) {
            break;
        }
        if (!any) {
            first = m_lastTime;
            any = true;
        }
        const std::lock_guard lock(m_mutex);
        if (m_baseSet || m_info.audioTracks == 0 || m_frames.full()) {
            break;
        }
    }
    const std::lock_guard lock(m_mutex);
    m_seekTime = any ? first : secondsOfFrameIndex(target, m_info.fps);
    if (!m_baseSet) {
        // a silent file, or a stretch of pictures without samples: the
        // pictures keep the time themselves
        m_baseSeconds = m_seekTime;
        m_baseSet = true;
    }
}

bool VideoPlayer::startOutput()
{
    if (!hasAudio()) {
        return true;
    }
    const Status started = m_output.start(m_audio.sampleRate(), m_audio.channels(), [this](i16* out, u64 frames) {
        (void)m_audio.read(out, frames);
        return frames; // a gap is played as silence, never as the end of the stream
    });
    if (!started) {
        log::error("video", "{}", started.error().message);
        emit failed(QString::fromStdString(started.error().message));
        return false;
    }
    return true;
}

void VideoPlayer::play()
{
    if (!m_decoder || m_playing || m_busy) {
        return;
    }
    bool ended = false;
    {
        const std::lock_guard lock(m_mutex);
        ended = m_ended;
    }
    if (ended && m_frames.empty()) {
        seekSeconds(0);
        m_resumeAfterSeek = true; // played again from the start once it is there
        return;
    }
    if (!startOutput()) {
        return;
    }
    if (!hasAudio()) {
        m_clockBase = m_position;
        m_wall.restart();
    }
    m_draining = false;
    setPlaying(true);
}

void VideoPlayer::pause()
{
    if (!m_playing) {
        return;
    }
    m_position = clockSeconds();
    // what the device holds was handed out but never heard, so it goes back in
    // front of the read cursor and the sound goes on where it was cut off
    const u64 pending = m_output.pendingFrames();
    m_output.stop();
    if (pending > 0) {
        (void)m_audio.giveBack(pending);
    }
    setPlaying(false);
    emit positionChanged();
}

void VideoPlayer::stop()
{
    if (!m_decoder) {
        return;
    }
    if (m_playing) {
        m_output.stop();
        setPlaying(false);
    }
    seekSeconds(0);
}

void VideoPlayer::seekSeconds(double seconds)
{
    if (!m_decoder) {
        return;
    }
    const double target = std::clamp(seconds, 0.0, durationSeconds());
    const bool wasPlaying = m_playing;
    if (wasPlaying) {
        m_output.stop(); // the device must not read the buffer while it is emptied
        setPlaying(false);
    }
    m_draining = false;
    m_position = target;
    {
        const std::lock_guard lock(m_mutex);
        m_seekTo = target;
        m_seekPending = true;
        ++m_seekWanted;
        m_wake.notify_one();
    }
    m_resumeAfterSeek = wasPlaying;
    setBusy(true);
    emit positionChanged();
}

void VideoPlayer::stepFrame()
{
    if (!m_decoder || m_busy) {
        return;
    }
    if (m_playing) {
        pause();
    }
    VideoFrameSlot slot;
    if (!m_frames.pop(slot)) {
        return; // nothing decoded yet, or the file ended
    }
    showFrame(slot);
    wakeWorker(); // a place in the queue came free
    // the sound moves with the picture, so playing on from here is in step
    if (hasAudio()) {
        const double sound = audioClockSeconds(m_clockBase, m_audio.handedFrames(), 0, m_audio.sampleRate());
        if (m_position > sound) {
            (void)m_audio.skip(static_cast<u64>((m_position - sound) * m_audio.sampleRate()));
        }
    }
    emit positionChanged();
}

void VideoPlayer::setVolume(int percent)
{
    m_volume = std::clamp(percent, 0, 100);
    m_output.setVolume(static_cast<float>(m_volume) / 100.0f);
}

double VideoPlayer::durationSeconds() const
{
    return m_info.durationSeconds;
}

double VideoPlayer::clockSeconds() const
{
    if (!m_playing) {
        return m_position;
    }
    if (hasAudio()) {
        return audioClockSeconds(m_clockBase, m_audio.handedFrames(), m_output.pendingFrames(), m_audio.sampleRate());
    }
    return m_clockBase + static_cast<double>(m_wall.elapsed()) / 1000.0;
}

double VideoPlayer::positionSeconds() const
{
    return clockSeconds();
}

void VideoPlayer::setPlaying(bool playing)
{
    if (m_playing == playing) {
        return;
    }
    m_playing = playing;
    emit playingChanged(playing);
}

void VideoPlayer::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }
    m_busy = busy;
    emit busyChanged(busy);
}

void VideoPlayer::showFrame(VideoFrameSlot& slot)
{
    m_position = slot.timeSeconds;
    if (!m_sink) {
        m_frames.recycle(std::move(slot.rgba));
        return;
    }
    Bytes previous = m_sink(std::move(slot.rgba), static_cast<int>(m_info.width), static_cast<int>(m_info.height));
    m_frames.recycle(std::move(previous));
}

void VideoPlayer::showDue(double seconds)
{
    size_t due = m_frames.dueCount(seconds);
    if (due == 0) {
        return;
    }
    VideoFrameSlot slot;
    // a clock that jumped forward is caught up with in one step: the pictures
    // in between are dropped rather than drawn one after another
    for (; due > 1; --due) {
        if (m_frames.pop(slot)) {
            m_frames.recycle(std::move(slot.rgba));
        }
    }
    if (m_frames.pop(slot)) {
        showFrame(slot);
    }
    wakeWorker();
}

void VideoPlayer::tick()
{
    if (!m_decoder) {
        return;
    }
    bool ended = false;
    u64 seekDone = 0;
    u64 seekWanted = 0;
    double base = 0;
    double seekTime = 0;
    std::string error;
    {
        const std::lock_guard lock(m_mutex);
        ended = m_ended;
        seekDone = m_seekDone;
        seekWanted = m_seekWanted;
        base = m_baseSeconds;
        seekTime = m_seekTime;
        error.swap(m_error);
    }
    if (!error.empty()) {
        log::error("video", "{}", error);
        emit failed(QString::fromStdString(error));
    }
    if (m_busy) {
        if (seekDone != seekWanted) {
            return; // the worker is still walking the file
        }
        m_clockBase = base;
        m_position = seekTime;
        setBusy(false);
        showDue(m_position);
        emit positionChanged();
        if (std::exchange(m_resumeAfterSeek, false)) {
            play();
        }
        return;
    }

    showDue(clockSeconds());

    if (m_playing && ended && m_frames.empty()) {
        // the picture is out; what the device still holds is let out too, and
        // that is over once a whole device buffer of silence has gone through
        bool done = true;
        if (hasAudio()) {
            if (m_draining) {
                done = m_audio.underrunFrames() >= m_drainSilence;
            } else {
                done = false;
                if (m_audio.availableFrames() == 0) {
                    m_draining = true;
                    m_drainSilence = m_audio.underrunFrames() + m_output.pendingFrames();
                }
            }
        }
        if (done) {
            m_output.stop();
            m_draining = false;
            m_position = durationSeconds();
            setPlaying(false);
            emit positionChanged();
            emit finished();
            return;
        }
    }
    if (m_playing && hasAudio() && m_output.stopped()) {
        // the device was lost; the transport does not pretend to play on
        pause();
        return;
    }
    if (m_playing) {
        emit positionChanged();
    }
}

} // namespace th::app
