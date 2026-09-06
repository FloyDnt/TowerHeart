#pragma once

#include "sound_output.hpp"
#include "video_stream.hpp"

#include <th/video/video.hpp>

#include <QElapsedTimer>
#include <QObject>

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

class QTimer;

namespace th::app {

/// Transport of the video document. A worker thread runs the decoder ahead of
/// the picture on screen into a bounded queue, the sound it hands over on the
/// way is buffered in a ring and played through the same output the sound
/// document uses, and the frame to show is picked by the clock of that output:
/// the sound is the master whenever the file has a track, which 16 of the 17
/// videos of the game do, and wall time stands in for the seventeenth.
///
/// Everything that decides where the position goes lives in video_stream.hpp,
/// free of Qt and of FFmpeg, which is why the boundaries are tested without a
/// sound card and without the game.
class VideoPlayer : public QObject
{
    Q_OBJECT
public:
    /// Takes a decoded picture and hands back the buffer of the one it
    /// replaces, so nothing is allocated per frame. See VideoView::setFrame().
    using FrameSink = std::function<Bytes(Bytes&&, int width, int height)>;

    explicit VideoPlayer(QObject* parent = nullptr);
    ~VideoPlayer() override;

    void setSink(FrameSink sink);

    /// Takes over the decoder the context opened; null clears the player.
    /// From here on the decoder belongs to the worker thread alone.
    void setDecoder(std::shared_ptr<video::VideoDecoder> decoder);

    void play();
    void pause();
    void stop();
    [[nodiscard]] bool playing() const { return m_playing; }
    /// True while a seek walks the file to its target and the transport is
    /// not to be trusted.
    [[nodiscard]] bool busy() const { return m_busy; }

    void seekSeconds(double seconds);
    /// One picture forward with the transport held. The sound is moved along
    /// with it, so playing on from there is still in step.
    void stepFrame();

    /// 0..100, the way the sound document and the settings spell it.
    void setVolume(int percent);
    [[nodiscard]] int volume() const { return m_volume; }

    [[nodiscard]] double positionSeconds() const;
    [[nodiscard]] double durationSeconds() const;
    /// Silence written into gaps because the decoder fell behind. Zero on a
    /// healthy run; the document keeps it out of sight and the log has it.
    [[nodiscard]] u64 underrunFrames() const { return m_audio.underrunFrames(); }

signals:
    void positionChanged();
    void playingChanged(bool playing);
    void busyChanged(bool busy);
    /// The end of the file was reached and the transport stopped there.
    void finished();
    /// The device or the decoder gave up; the message says why.
    void failed(const QString& message);

private:
    void startWorker();
    void stopWorker();
    /// Tells the worker a place in the queue came free.
    void wakeWorker();
    void run();
    /// Decodes one frame into the queue. False when the file ended or the
    /// decoder failed, both of which stop the worker.
    bool decodeOne();
    /// Walks the file to `seconds` and fills the buffers from there. Bink
    /// carries no index, so this is a rewind plus a scan.
    void performSeek(double seconds);

    void tick();
    /// Shows the pictures the clock has reached, at most one of them drawn.
    void showDue(double seconds);
    void showFrame(VideoFrameSlot& slot);
    bool startOutput();
    void setPlaying(bool playing);
    void setBusy(bool busy);
    [[nodiscard]] bool hasAudio() const { return m_audio.sampleRate() != 0; }
    /// Position the clock reports right now, whether it is the sound or the
    /// wall that keeps it.
    [[nodiscard]] double clockSeconds() const;

    FrameSink m_sink;
    std::shared_ptr<video::VideoDecoder> m_decoder;
    video::VideoInfo m_info;
    FrameQueue m_frames;
    AudioRing m_audio;
    SoundOutput m_output;
    QTimer* m_clock = nullptr;
    QElapsedTimer m_wall; // stands in for the sound clock on a silent file

    std::thread m_worker;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_quit = false;
    bool m_seekPending = false;
    double m_seekTo = 0;
    u64 m_seekWanted = 0; // bumped by the transport, echoed by the worker
    u64 m_seekDone = 0;
    bool m_ended = false; // the decoder reached the end of the file
    bool m_baseSet = false;
    double m_baseSeconds = 0; // time in the file the buffers were filled from
    double m_seekTime = 0;    // time of the first picture after the seek
    std::string m_error;

    u32 m_head = 0; // index of the picture the decoder reads next
    video::VideoFrame m_scratch;
    double m_lastTime = 0;

    double m_clockBase = 0; // m_baseSeconds, taken over once a seek is done
    double m_position = 0;  // where the transport stands while it is not playing
    u64 m_drainSilence = 0; // silence to be played out before the file is over
    bool m_draining = false;
    bool m_resumeAfterSeek = false;
    bool m_playing = false;
    bool m_busy = false;
    int m_volume = 70;
};

} // namespace th::app
