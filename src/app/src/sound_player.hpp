#pragma once

#include "sound_output.hpp"
#include "waveform.hpp"

#include <th/audio/audio.hpp>

#include <QElapsedTimer>
#include <QObject>

#include <memory>
#include <mutex>

class QTimer;

namespace th::app {

/// Transport of the sound document: the reader walks the clip, the output
/// plays what it hands out. Everything that decides where the position goes
/// lives in SoundReader, which is why this class is thin and the boundaries
/// are tested without a sound card.
class SoundPlayer : public QObject
{
    Q_OBJECT
public:
    explicit SoundPlayer(QObject* parent = nullptr);
    ~SoundPlayer() override;

    /// Takes the clip the document opened; null clears it. Stops whatever was
    /// playing and rewinds. The clip is shared because the audio thread reads
    /// its samples while the UI thread may already be opening the next one.
    void setClip(std::shared_ptr<const audio::AudioClip> clip);
    [[nodiscard]] const std::shared_ptr<const audio::AudioClip>& clip() const { return m_clip; }

    void play();
    void pause();
    void stop();
    [[nodiscard]] bool playing() const { return m_playing; }

    /// Loop switch, off by default so a clip plays once. On, a clip with
    /// sampler loop points plays its loop region alone, any other clip repeats
    /// from the start.
    void setLooping(bool looping);
    [[nodiscard]] bool looping() const { return m_looping; }

    /// 0..100, the way the document and the settings spell it.
    void setVolume(int percent);
    [[nodiscard]] int volume() const { return m_volume; }

    void seekFrame(u64 frame);
    void seekSeconds(double seconds);

    /// Where the sound is, in frames of the clip: what the reader handed out
    /// less what the device has not played yet.
    [[nodiscard]] u64 positionFrame() const;
    /// Frames the loop switch lets the transport walk.
    [[nodiscard]] FrameRange range() const;

signals:
    /// The position moved: while playing on every tick of the clock, and once
    /// after a seek or a stop.
    void positionChanged();
    /// play() / pause() / stop() or the end of a clip that does not loop.
    void playingChanged(bool playing);
    /// The device could not be opened; the message says why.
    void failed(const QString& message);

private:
    /// Hands frames to the device. Runs on the thread the device pulls from.
    u64 pull(i16* out, u64 frames);
    /// Opens the device for the clip and starts it at the reader's position.
    bool startOutput();
    /// Stops the device and whatever release of it was pending.
    void dropOutput();
    void setPlaying(bool playing);

    std::shared_ptr<const audio::AudioClip> m_clip;
    SoundOutput m_output;
    QTimer* m_clock = nullptr;
    QTimer* m_releaseClock = nullptr; // fires the release of a finished clip
    OutputRelease m_release;
    QElapsedTimer m_since;      // the time line of the release
    u64 m_starts = 0;           // outputs started so far
    mutable std::mutex m_mutex; // guards m_reader against the audio thread
    SoundReader m_reader;
    bool m_playing = false;
    bool m_looping = false;
    int m_volume = 70;
};

} // namespace th::app
