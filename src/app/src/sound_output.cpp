#include "sound_output.hpp"

#include <QAudio>
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QIODevice>
#include <QMediaDevices>

#include <algorithm>
#include <utility>

namespace th::app {
namespace {

/// What the device claims is ready while the clip is still running. A
/// sequential QIODevice is at its end as soon as it reports nothing
/// available, and the sink stops pulling then; a looping clip has to keep
/// saying it has more.
constexpr qint64 kReadyBytes = 64 * 1024;

/// The slider is read as loudness, the sink wants amplitude: half way down
/// the slider is a quarter of the amplitude, not half of it. Qt keeps the
/// curve, and both ends stay where they are (0 is silence, 1 is full).
float deviceVolume(float slider)
{
    return static_cast<float>(QAudio::convertVolume(slider, QAudio::LogarithmicVolumeScale, QAudio::LinearVolumeScale));
}

/// Pull side of the sink: the device asks for bytes, the callback hands out
/// frames. Only whole frames are copied, so a request that ends mid frame
/// leaves the tail for the next call.
class PullDevice : public QIODevice
{
public:
    PullDevice(SoundOutput::Pull pull, u16 channels) : m_pull(std::move(pull)), m_channels(channels) {}

    [[nodiscard]] bool isSequential() const override { return true; }

    [[nodiscard]] qint64 bytesAvailable() const override
    {
        return (m_ended ? 0 : kReadyBytes) + QIODevice::bytesAvailable();
    }

protected:
    qint64 readData(char* data, qint64 maxSize) override
    {
        const qint64 frameBytes = static_cast<qint64>(m_channels) * static_cast<qint64>(sizeof(i16));
        const qint64 frames = maxSize / frameBytes;
        if (frames <= 0 || !m_pull) {
            return 0;
        }
        const u64 written = m_pull(reinterpret_cast<i16*>(data), static_cast<u64>(frames));
        if (written == 0) {
            m_ended = true; // the clip is over and nothing loops it back
        }
        return static_cast<qint64>(written) * frameBytes;
    }

    qint64 writeData(const char*, qint64) override { return 0; }

private:
    SoundOutput::Pull m_pull;
    u16 m_channels = 0;
    bool m_ended = false;
};

} // namespace

struct SoundOutput::Impl
{
    std::unique_ptr<QAudioSink> sink;
    std::unique_ptr<PullDevice> device;
    float volume = 1.0f;
    u32 sampleRate = 0;
    u16 channels = 0;
};

SoundOutput::SoundOutput() : m_impl(std::make_unique<Impl>()) {}

SoundOutput::~SoundOutput()
{
    stop();
}

bool SoundOutput::available()
{
    return !QMediaDevices::defaultAudioOutput().isNull();
}

Status SoundOutput::start(u32 sampleRate, u16 channels, Pull pull)
{
    stop();
    if (sampleRate == 0 || channels == 0 || !pull) {
        return Error("no format to play");
    }
    const QAudioDevice device = QMediaDevices::defaultAudioOutput();
    if (device.isNull()) {
        return Error("no audio output device");
    }

    QAudioFormat format;
    format.setSampleRate(static_cast<int>(sampleRate));
    format.setChannelCount(channels);
    format.setSampleFormat(QAudioFormat::Int16);
    if (!device.isFormatSupported(format)) {
        // the mixer resamples what it accepts, so this is only reached when
        // the device refuses 16 bit integer frames altogether
        return Error("the audio device does not take 16 bit frames at " + std::to_string(sampleRate) + " Hz");
    }

    m_impl->sampleRate = sampleRate;
    m_impl->channels = channels;
    m_impl->device = std::make_unique<PullDevice>(std::move(pull), channels);
    if (!m_impl->device->open(QIODevice::ReadOnly)) {
        m_impl->device.reset();
        return Error("the playback stream cannot be opened");
    }
    m_impl->sink = std::make_unique<QAudioSink>(device, format);
    m_impl->sink->setVolume(deviceVolume(m_impl->volume));
    m_impl->sink->start(m_impl->device.get());
    if (m_impl->sink->error() != QAudio::NoError) {
        const int code = static_cast<int>(m_impl->sink->error());
        stop();
        return Error("the audio device refused the stream (" + std::to_string(code) + ")");
    }
    return Status::success();
}

void SoundOutput::stop()
{
    if (m_impl->sink) {
        m_impl->sink->stop();
        m_impl->sink.reset();
    }
    m_impl->device.reset();
    m_impl->sampleRate = 0;
    m_impl->channels = 0;
}

void SoundOutput::suspend()
{
    if (m_impl->sink) {
        m_impl->sink->suspend();
    }
}

void SoundOutput::resume()
{
    if (m_impl->sink) {
        m_impl->sink->resume();
    }
}

void SoundOutput::setVolume(float volume)
{
    m_impl->volume = std::clamp(volume, 0.0f, 1.0f);
    if (m_impl->sink) {
        m_impl->sink->setVolume(deviceVolume(m_impl->volume));
    }
}

u64 SoundOutput::pendingFrames() const
{
    if (!m_impl->sink || m_impl->channels == 0) {
        return 0;
    }
    const qsizetype buffered = m_impl->sink->bufferSize() - m_impl->sink->bytesFree();
    if (buffered <= 0) {
        return 0;
    }
    return static_cast<u64>(buffered) / (m_impl->channels * sizeof(i16));
}

u64 SoundOutput::heldFrames() const
{
    if (!m_impl->sink || m_impl->sampleRate == 0) {
        return 0;
    }
    // processed counts what the sink wrote into the device, elapsed the wall
    // time since the start: the difference is what the device still has to play
    const qint64 ahead = m_impl->sink->processedUSecs() - m_impl->sink->elapsedUSecs();
    const u64 device = ahead > 0 ? static_cast<u64>(ahead) * m_impl->sampleRate / 1'000'000 : 0;
    return pendingFrames() + device;
}

bool SoundOutput::stopped() const
{
    // IdleState is not the end: it only says the device has nothing to play
    // this instant, which happens while the pull side is being seeked
    return !m_impl->sink || m_impl->sink->state() == QAudio::StoppedState;
}

} // namespace th::app
