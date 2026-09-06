// Bink decoding through FFmpeg: libavformat demuxes the file, libavcodec
// decodes the Bink video and Bink audio streams, libswscale turns the planar
// YUV pictures into RGBA8 and libswresample the planar float samples into the
// interleaved 16 bit ones the rest of the tool works with.

#include <th/core/file.hpp>
#include <th/core/log.hpp>
#include <th/video/video.hpp>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace th::video {

namespace {

std::string errorText(int code)
{
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    if (av_strerror(code, text, sizeof(text)) < 0) {
        std::snprintf(text, sizeof(text), "FFmpeg error %d", code);
    }
    return text;
}

Error failed(const std::string& what, int code)
{
    return Error(what + ": " + errorText(code));
}

/// FFmpeg writes to stderr of its own accord; its messages go to the log
/// instead, so that the CLI and the tests keep their output to themselves.
void logCallback(void* context, int level, const char* format, va_list args)
{
    if (level > av_log_get_level()) {
        return;
    }
    char text[1024] = {};
    int prefix = 1;
    if (av_log_format_line2(context, level, format, args, text, static_cast<int>(sizeof(text)), &prefix) < 0) {
        return;
    }
    std::string message(text);
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
        message.pop_back();
    }
    if (message.empty()) {
        return;
    }
    log::write(level <= AV_LOG_ERROR ? log::Level::Warning : log::Level::Debug, "video", std::move(message));
}

void installLogCallback()
{
    static std::once_flag once;
    std::call_once(once, [] {
        av_log_set_level(AV_LOG_WARNING);
        av_log_set_callback(logCallback);
    });
}

/// Opens the decoder of one stream into `codec`.
[[nodiscard]] Status openStream(const AVStream& stream, AVCodecContext*& codec)
{
    const AVCodec* implementation = avcodec_find_decoder(stream.codecpar->codec_id);
    if (implementation == nullptr) {
        return Error(std::string("no decoder for ") + avcodec_get_name(stream.codecpar->codec_id));
    }
    codec = avcodec_alloc_context3(implementation);
    if (codec == nullptr) {
        return Error("out of memory allocating a decoder");
    }
    if (const int code = avcodec_parameters_to_context(codec, stream.codecpar); code < 0) {
        return failed("cannot set up the decoder", code);
    }
    codec->pkt_timebase = stream.time_base;
    if (const int code = avcodec_open2(codec, implementation, nullptr); code < 0) {
        return failed(std::string("cannot open the ") + implementation->name + " decoder", code);
    }
    return Status::success();
}

class FFmpegDecoder final : public VideoDecoder
{
public:
    ~FFmpegDecoder() override
    {
        sws_freeContext(m_scaler);
        swr_free(&m_resampler);
        av_frame_free(&m_videoFrame);
        av_frame_free(&m_audioFrame);
        av_packet_free(&m_packet);
        avcodec_free_context(&m_videoCodec);
        avcodec_free_context(&m_audioCodec);
        avformat_close_input(&m_format);
    }

    [[nodiscard]] const VideoInfo& info() const override { return m_info; }

    [[nodiscard]] Result<bool> next(VideoFrame& frame) override
    {
        for (;;) {
            const int received = avcodec_receive_frame(m_videoCodec, m_videoFrame);
            if (received == 0) {
                const Status status = emit(frame);
                av_frame_unref(m_videoFrame);
                if (!status) {
                    return status.error();
                }
                return true;
            }
            if (received == AVERROR_EOF) {
                return false;
            }
            if (received != AVERROR(EAGAIN)) {
                return failed("cannot decode a video frame", received);
            }
            if (m_drained) {
                return false; // flushed, and the decoder handed out everything
            }
            if (const Status status = feed(); !status) {
                return status.error();
            }
        }
    }

    [[nodiscard]] Status rewind() override
    {
        if (const int code = av_seek_frame(m_format, m_videoStream, 0, AVSEEK_FLAG_BACKWARD); code < 0) {
            return failed("cannot seek to the first frame", code);
        }
        avcodec_flush_buffers(m_videoCodec);
        if (m_audioCodec != nullptr) {
            avcodec_flush_buffers(m_audioCodec);
        }
        if (m_resampler != nullptr) {
            if (const int code = swr_init(m_resampler); code < 0) {
                return failed("cannot reset the audio conversion", code);
            }
        }
        m_pendingAudio.clear();
        m_pendingAudioStart = 0;
        m_audioPosition = 0;
        m_nextIndex = 0;
        m_drained = false;
        return Status::success();
    }

    [[nodiscard]] static Result<std::unique_ptr<VideoDecoder>> make(const std::filesystem::path& path);

private:
    /// Reads one packet and hands it to the decoder it belongs to; at the end
    /// of the file both decoders are flushed, once.
    [[nodiscard]] Status feed()
    {
        const int code = av_read_frame(m_format, m_packet);
        if (code == AVERROR_EOF) {
            if (m_audioCodec != nullptr) {
                if (const Status status = decodeAudio(nullptr); !status) {
                    return status;
                }
            }
            if (const int sent = avcodec_send_packet(m_videoCodec, nullptr); sent < 0 && sent != AVERROR_EOF) {
                return failed("cannot flush the video decoder", sent);
            }
            m_drained = true;
            return Status::success();
        }
        if (code < 0) {
            return failed("cannot read the file", code);
        }
        Status status = Status::success();
        if (m_packet->stream_index == m_videoStream) {
            if (const int sent = avcodec_send_packet(m_videoCodec, m_packet); sent < 0) {
                status = failed("cannot decode a video packet", sent);
            }
        } else if (m_audioCodec != nullptr && m_packet->stream_index == m_audioStream) {
            status = decodeAudio(m_packet);
        }
        av_packet_unref(m_packet);
        return status;
    }

    /// Decodes one audio packet (null flushes the decoder) and appends the
    /// samples to the ones waiting for the next video frame.
    [[nodiscard]] Status decodeAudio(const AVPacket* packet)
    {
        const int sent = avcodec_send_packet(m_audioCodec, packet);
        if (sent < 0 && sent != AVERROR_EOF) {
            return failed("cannot decode an audio packet", sent);
        }
        for (;;) {
            const int received = avcodec_receive_frame(m_audioCodec, m_audioFrame);
            if (received == AVERROR(EAGAIN) || received == AVERROR_EOF) {
                return Status::success();
            }
            if (received < 0) {
                return failed("cannot decode an audio frame", received);
            }
            const Status status = resample(*m_audioFrame);
            av_frame_unref(m_audioFrame);
            if (!status) {
                return status;
            }
        }
    }

    [[nodiscard]] Status resample(const AVFrame& source)
    {
        const int capacity = swr_get_out_samples(m_resampler, source.nb_samples);
        if (capacity < 0) {
            return failed("cannot size the converted audio", capacity);
        }
        const size_t channels = m_info.audioChannels;
        const size_t start = m_pendingAudio.size();
        if (start == 0) {
            // a Bink audio packet covers several pictures, so the time the
            // buffer starts at is not the time of the picture it rides with
            m_pendingAudioStart =
                source.pts != AV_NOPTS_VALUE
                    ? static_cast<double>(source.pts) * av_q2d(m_audioTimeBase)
                    : (m_info.audioSampleRate > 0 ? static_cast<double>(m_audioPosition) / m_info.audioSampleRate
                                                  : 0.0);
        }
        m_pendingAudio.resize(start + static_cast<size_t>(capacity) * channels);
        auto* out = reinterpret_cast<u8*>(m_pendingAudio.data() + start);
        auto** in = const_cast<const u8**>(source.extended_data);
        const int written = swr_convert(m_resampler, &out, capacity, in, source.nb_samples);
        if (written < 0) {
            m_pendingAudio.resize(start);
            return failed("cannot convert the audio", written);
        }
        m_pendingAudio.resize(start + static_cast<size_t>(written) * channels);
        m_audioPosition += static_cast<u64>(written);
        return Status::success();
    }

    /// Turns the decoded picture into RGBA8 and takes over the audio collected
    /// since the previous frame.
    [[nodiscard]] Status emit(VideoFrame& frame)
    {
        const int width = m_videoFrame->width;
        const int height = m_videoFrame->height;
        m_scaler = sws_getCachedContext(m_scaler, width, height, static_cast<AVPixelFormat>(m_videoFrame->format),
                                        width, height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (m_scaler == nullptr) {
            return Error("cannot convert the picture to RGBA");
        }
        // Bink stores full range luma; left unsaid, the conversion would
        // stretch the levels a second time.
        const int* coefficients = sws_getCoefficients(SWS_CS_ITU601);
        const int sourceIsFullRange = m_videoFrame->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
        sws_setColorspaceDetails(m_scaler, coefficients, sourceIsFullRange, coefficients, 1, 0, 1 << 16, 1 << 16);

        const size_t stride = static_cast<size_t>(width) * 4;
        frame.rgba.resize(stride * static_cast<size_t>(height));
        u8* planes[4] = {frame.rgba.data(), nullptr, nullptr, nullptr};
        const int strides[4] = {static_cast<int>(stride), 0, 0, 0};
        const int rows = sws_scale(m_scaler, m_videoFrame->data, m_videoFrame->linesize, 0, height, planes, strides);
        if (rows != height) {
            return Error("the picture converter returned " + std::to_string(rows) + " of " + std::to_string(height) +
                         " rows");
        }

        frame.index = m_nextIndex++;
        frame.timeSeconds = m_videoFrame->pts != AV_NOPTS_VALUE
                                ? static_cast<double>(m_videoFrame->pts) * av_q2d(m_timeBase)
                                : (m_info.fps > 0 ? frame.index / m_info.fps : 0.0);
        frame.audio.swap(m_pendingAudio);
        frame.audioStartSeconds = m_pendingAudioStart;
        m_pendingAudio.clear();
        return Status::success();
    }

    AVFormatContext* m_format = nullptr;
    AVCodecContext* m_videoCodec = nullptr;
    AVCodecContext* m_audioCodec = nullptr;
    AVFrame* m_videoFrame = nullptr;
    AVFrame* m_audioFrame = nullptr;
    AVPacket* m_packet = nullptr;
    SwsContext* m_scaler = nullptr;
    SwrContext* m_resampler = nullptr;
    AVRational m_timeBase{1, 1};
    AVRational m_audioTimeBase{1, 1};
    int m_videoStream = -1;
    int m_audioStream = -1;
    u32 m_nextIndex = 0;
    bool m_drained = false;
    std::vector<i16> m_pendingAudio;
    double m_pendingAudioStart = 0; // time of the first sample of m_pendingAudio
    u64 m_audioPosition = 0;        // samples converted, for a track without timestamps
    VideoInfo m_info;
};

Result<std::unique_ptr<VideoDecoder>> FFmpegDecoder::make(const std::filesystem::path& path)
{
    installLogCallback();
    auto decoder = std::make_unique<FFmpegDecoder>();

    const std::string name = file::toUtf8(path);
    if (const int code = avformat_open_input(&decoder->m_format, name.c_str(), nullptr, nullptr); code < 0) {
        return failed("cannot open " + name, code);
    }
    if (const int code = avformat_find_stream_info(decoder->m_format, nullptr); code < 0) {
        return failed("cannot read the streams of " + name, code);
    }

    decoder->m_videoStream = av_find_best_stream(decoder->m_format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (decoder->m_videoStream < 0) {
        return Error(name + " has no video stream");
    }
    decoder->m_audioStream = av_find_best_stream(decoder->m_format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);

    const AVStream& video = *decoder->m_format->streams[decoder->m_videoStream];
    if (const Status status = openStream(video, decoder->m_videoCodec); !status) {
        return status.error();
    }
    decoder->m_timeBase = video.time_base;

    VideoInfo& info = decoder->m_info;
    info.width = static_cast<u32>(decoder->m_videoCodec->width);
    info.height = static_cast<u32>(decoder->m_videoCodec->height);
    const AVRational rate =
        video.avg_frame_rate.num > 0 && video.avg_frame_rate.den > 0 ? video.avg_frame_rate : video.r_frame_rate;
    info.fps = rate.den > 0 ? av_q2d(rate) : 0.0;
    info.frameCount = video.nb_frames > 0 ? static_cast<u32>(video.nb_frames) : 0;

    for (unsigned i = 0; i < decoder->m_format->nb_streams; ++i) {
        if (decoder->m_format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            ++info.audioTracks;
        }
    }

    if (decoder->m_audioStream >= 0) {
        const AVStream& audio = *decoder->m_format->streams[decoder->m_audioStream];
        if (const Status status = openStream(audio, decoder->m_audioCodec); !status) {
            return status.error();
        }
        AVCodecContext& codec = *decoder->m_audioCodec;
        decoder->m_audioTimeBase = audio.time_base;
        info.audioSampleRate = static_cast<u32>(codec.sample_rate);
        info.audioChannels = static_cast<u16>(codec.ch_layout.nb_channels);
        info.audioCodec = avcodec_get_name(codec.codec_id);
        const int code =
            swr_alloc_set_opts2(&decoder->m_resampler, &codec.ch_layout, AV_SAMPLE_FMT_S16, codec.sample_rate,
                                &codec.ch_layout, codec.sample_fmt, codec.sample_rate, 0, nullptr);
        if (code < 0) {
            return failed("cannot set up the audio conversion", code);
        }
        if (const int started = swr_init(decoder->m_resampler); started < 0) {
            return failed("cannot start the audio conversion", started);
        }
    }

    // The signature of the header names the container flavour ("binki"); the
    // name of the codec stands in for anything that is not a Bink file.
    if (const Result<Bytes> head = file::readHead(path, 64); head) {
        if (const Result<VideoInfo> probed = probeBink(*head); probed) {
            info.codec = probed->codec;
            if (info.frameCount == 0) {
                info.frameCount = probed->frameCount;
            }
            if (info.fps <= 0) {
                info.fps = probed->fps;
            }
        }
    }
    if (info.codec.empty()) {
        info.codec = avcodec_get_name(decoder->m_videoCodec->codec_id);
    }
    info.durationSeconds = info.fps > 0 ? info.frameCount / info.fps : 0.0;

    decoder->m_videoFrame = av_frame_alloc();
    decoder->m_audioFrame = av_frame_alloc();
    decoder->m_packet = av_packet_alloc();
    if (decoder->m_videoFrame == nullptr || decoder->m_audioFrame == nullptr || decoder->m_packet == nullptr) {
        return Error("out of memory setting up the decoder of " + name);
    }
    return std::unique_ptr<VideoDecoder>(std::move(decoder));
}

} // namespace

bool videoSupportAvailable()
{
    return true;
}

Result<std::unique_ptr<VideoDecoder>> open(const std::filesystem::path& path)
{
    return FFmpegDecoder::make(path);
}

} // namespace th::video
