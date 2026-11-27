// Writing an MP4 through FFmpeg: libswscale turns the RGBA pictures into the
// planar YUV the picture encoder wants, libswresample the interleaved 16 bit
// samples into the planar floats the sound encoder wants, and libavformat
// interleaves the two streams into the file.
//
// Only the encoders FFmpeg carries itself are used - MPEG-4 part 2 for the
// pictures, AAC for the sound. Which of them a build has depends on how the
// package was configured, so each is looked up at run time and its absence is
// reported rather than assumed away.

#include "ffmpeg.hpp"

#include <th/core/fence.hpp>
#include <th/core/file.hpp>
#include <th/video/video.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/mathematics.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace th::video {

namespace {

/// Picture encoders tried in order. Both come with FFmpeg itself; MJPEG stands
/// in where the MPEG-4 one was configured out.
constexpr AVCodecID kVideoEncoders[] = {AV_CODEC_ID_MPEG4, AV_CODEC_ID_MJPEG};

const AVCodec* findVideoEncoder()
{
    for (const AVCodecID id : kVideoEncoders) {
        if (const AVCodec* codec = avcodec_find_encoder(id); codec != nullptr) {
            return codec;
        }
    }
    return nullptr;
}

/// First entry of a codec's supported list, or `fallback` when the codec takes
/// anything. The lists end in a terminator the caller need not know about:
/// reading one element is enough.
template <typename T>
T firstSupported(const AVCodec& codec, AVCodecConfig config, T fallback)
{
    const void* values = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, &codec, config, 0, &values, &count) < 0 || values == nullptr ||
        count <= 0) {
        return fallback;
    }
    return *static_cast<const T*>(values);
}

/// Sample rate the sound encoder accepts closest to the one asked for. AAC
/// takes every rate a game file carries, so this only matters to a build whose
/// encoder is pickier.
int nearestSampleRate(const AVCodec& codec, int wanted)
{
    const void* values = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, &codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &values, &count) < 0 ||
        values == nullptr || count <= 0) {
        return wanted;
    }
    const int* rates = static_cast<const int*>(values);
    int best = rates[0];
    for (int i = 0; i < count; ++i) {
        if (rates[i] == wanted) {
            return wanted;
        }
        if (std::abs(rates[i] - wanted) < std::abs(best - wanted)) {
            best = rates[i];
        }
    }
    return best;
}

class Mp4Writer final : public MediaWriter
{
public:
    ~Mp4Writer() override
    {
        sws_freeContext(m_scaler);
        swr_free(&m_resampler);
        av_frame_free(&m_picture);
        av_frame_free(&m_samples);
        av_packet_free(&m_packet);
        avcodec_free_context(&m_videoCodec);
        avcodec_free_context(&m_audioCodec);
        if (m_format != nullptr) {
            if (m_format->pb != nullptr) {
                avio_closep(&m_format->pb);
            }
            avformat_free_context(m_format);
        }
    }

    [[nodiscard]] Status writeFrame(ByteSpan rgba) override
    {
        const size_t expected = static_cast<size_t>(m_videoCodec->width) * m_videoCodec->height * 4;
        if (rgba.size() != expected) {
            return Error("the picture is " + std::to_string(rgba.size()) + " bytes where the file takes " +
                         std::to_string(expected));
        }
        if (const int code = av_frame_make_writable(m_picture); code < 0) {
            return failed("cannot take over the picture buffer", code);
        }
        const u8* planes[4] = {rgba.data(), nullptr, nullptr, nullptr};
        const int strides[4] = {m_videoCodec->width * 4, 0, 0, 0};
        const int rows =
            sws_scale(m_scaler, planes, strides, 0, m_videoCodec->height, m_picture->data, m_picture->linesize);
        if (rows != m_videoCodec->height) {
            return Error("the picture converter returned " + std::to_string(rows) + " of " +
                         std::to_string(m_videoCodec->height) + " rows");
        }
        m_picture->pts = m_videoPosition++;
        return encode(*m_videoCodec, *m_videoStream, m_picture);
    }

    [[nodiscard]] Status writeAudio(const i16* samples, u64 frames) override
    {
        if (m_audioCodec == nullptr) {
            return Error("this file has no audio track");
        }
        const size_t channels = static_cast<size_t>(m_audioCodec->ch_layout.nb_channels);
        m_pending.insert(m_pending.end(), samples, samples + frames * channels);
        return drainPending(false);
    }

    [[nodiscard]] Status finish() override
    {
        if (m_finished) {
            return Status::success();
        }
        m_finished = true;
        if (m_audioCodec != nullptr) {
            if (const Status status = drainPending(true); !status) {
                return status;
            }
            if (const Status status = encode(*m_audioCodec, *m_audioStream, nullptr); !status) {
                return status;
            }
        }
        if (const Status status = encode(*m_videoCodec, *m_videoStream, nullptr); !status) {
            return status;
        }
        if (const int code = av_write_trailer(m_format); code < 0) {
            return failed("cannot close the file", code);
        }
        if (const int code = avio_closep(&m_format->pb); code < 0) {
            return failed("cannot flush the file", code);
        }
        return Status::success();
    }

    [[nodiscard]] static Result<std::unique_ptr<MediaWriter>> make(const std::filesystem::path& path,
                                                                   const MediaSettings& settings);

private:
    /// Hands one frame to an encoder and writes out every packet it gives
    /// back. A null frame flushes it.
    [[nodiscard]] Status encode(AVCodecContext& codec, const AVStream& stream, const AVFrame* frame)
    {
        const int sent = avcodec_send_frame(&codec, frame);
        if (sent < 0 && sent != AVERROR_EOF) {
            return failed("cannot encode", sent);
        }
        for (;;) {
            const int received = avcodec_receive_packet(&codec, m_packet);
            if (received == AVERROR(EAGAIN) || received == AVERROR_EOF) {
                return Status::success();
            }
            if (received < 0) {
                return failed("cannot take a packet from the encoder", received);
            }
            if (m_packet->duration == 0) {
                // one tick of the codec time base: unsaid by the picture
                // encoder, and a muxer left guessing writes a file one frame
                // short of its own length
                m_packet->duration = 1;
            }
            av_packet_rescale_ts(m_packet, codec.time_base, stream.time_base);
            m_packet->stream_index = stream.index;
            const int written = av_interleaved_write_frame(m_format, m_packet);
            av_packet_unref(m_packet);
            if (written < 0) {
                return failed("cannot write a packet", written);
            }
        }
    }

    /// Encodes whole frames out of the samples waiting; `flush` also sends the
    /// last, short one, which is the only place a short frame is legal.
    [[nodiscard]] Status drainPending(bool flush)
    {
        const size_t channels = static_cast<size_t>(m_audioCodec->ch_layout.nb_channels);
        const size_t frameSize = static_cast<size_t>(m_audioFrameSize);
        size_t taken = 0;
        for (;;) {
            const size_t left = (m_pending.size() - taken) / channels;
            if (left == 0 || (left < frameSize && !flush)) {
                break;
            }
            const size_t available = std::min(frameSize, left);
            if (const Status status = sendSamples(m_pending.data() + taken, available); !status) {
                return status;
            }
            taken += available * channels;
        }
        m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(taken));
        return Status::success();
    }

    [[nodiscard]] Status sendSamples(const i16* samples, size_t frames)
    {
        if (const int code = av_frame_make_writable(m_samples); code < 0) {
            return failed("cannot take over the sample buffer", code);
        }
        const auto* in = reinterpret_cast<const u8*>(samples);
        const int written =
            swr_convert(m_resampler, m_samples->extended_data, m_audioFrameSize, &in, static_cast<int>(frames));
        if (written < 0) {
            return failed("cannot convert the audio", written);
        }
        m_samples->nb_samples = written;
        m_samples->pts = m_audioPosition;
        m_audioPosition += written;
        const Status status = encode(*m_audioCodec, *m_audioStream, m_samples);
        m_samples->nb_samples = m_audioFrameSize;
        return status;
    }

    AVFormatContext* m_format = nullptr;
    AVCodecContext* m_videoCodec = nullptr;
    AVCodecContext* m_audioCodec = nullptr;
    AVStream* m_videoStream = nullptr;
    AVStream* m_audioStream = nullptr;
    AVFrame* m_picture = nullptr;
    AVFrame* m_samples = nullptr;
    AVPacket* m_packet = nullptr;
    SwsContext* m_scaler = nullptr;
    SwrContext* m_resampler = nullptr;
    std::vector<i16> m_pending; // samples not yet a whole encoder frame
    i64 m_videoPosition = 0;
    i64 m_audioPosition = 0;
    int m_audioFrameSize = 0;
    bool m_finished = false;
};

Result<std::unique_ptr<MediaWriter>> Mp4Writer::make(const std::filesystem::path& path, const MediaSettings& settings)
{
    installLogCallback();
    if (settings.width == 0 || settings.height == 0 || settings.fps <= 0) {
        return Error("an MP4 needs a frame size and a frame rate");
    }
    const MediaSupport support = mediaSupport();
    if (!support.mp4) {
        return Error("writing an MP4 is not built into this binary: " + support.missing);
    }

    auto writer = std::make_unique<Mp4Writer>();
    const std::string name = file::toUtf8(path);
    if (const int code = avformat_alloc_output_context2(&writer->m_format, nullptr, "mp4", nullptr); code < 0) {
        return failed("cannot set up an MP4 for " + name, code);
    }

    const AVCodec* videoEncoder = findVideoEncoder();
    writer->m_videoStream = avformat_new_stream(writer->m_format, nullptr);
    if (writer->m_videoStream == nullptr) {
        return Error("cannot add the picture track");
    }
    writer->m_videoCodec = avcodec_alloc_context3(videoEncoder);
    if (writer->m_videoCodec == nullptr) {
        return Error("out of memory allocating the picture encoder");
    }
    AVCodecContext& video = *writer->m_videoCodec;
    // MPEG-4 part 2 takes even dimensions only; every file of the game is
    // 1280 x 720, so this only guards an odd source
    video.width = static_cast<int>(settings.width & ~1u);
    video.height = static_cast<int>(settings.height & ~1u);
    // The frame rate of a Bink file is no round number of frames per second
    // (30.00003 for most of them), so it goes in as a ratio - but MPEG-4 part
    // 2 writes the time resolution in sixteen bits, and the exact ratio of
    // 30.00003 has a numerator of 999 991, which the encoder refuses. Rounded
    // to a thousandth first, the same rate reduces to 30/1 and drifts by a
    // millisecond over a whole cutscene.
    AVRational rate{};
    av_reduce(&rate.num, &rate.den, std::llround(settings.fps * 1000.0), 1000, 65535);
    video.time_base = AVRational{rate.den, rate.num};
    video.framerate = rate;
    video.pix_fmt = firstSupported(*videoEncoder, AV_CODEC_CONFIG_PIX_FORMAT, AV_PIX_FMT_YUV420P);
    video.gop_size = 12;
    video.max_b_frames = 0;
    // about four bits a pixel a frame, which keeps a 1280 x 720 cutscene close
    // to the size of the Bink file it came from
    video.bit_rate =
        settings.videoBitRate > 0 ? settings.videoBitRate : static_cast<i64>(video.width) * video.height * 4;
    if ((writer->m_format->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
        video.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    if (const int code = avcodec_open2(&video, videoEncoder, nullptr); code < 0) {
        return failed(std::string("cannot open the ") + videoEncoder->name + " encoder", code);
    }
    if (const int code = avcodec_parameters_from_context(writer->m_videoStream->codecpar, &video); code < 0) {
        return failed("cannot describe the picture track", code);
    }
    writer->m_videoStream->time_base = video.time_base;

    writer->m_picture = av_frame_alloc();
    writer->m_packet = av_packet_alloc();
    if (writer->m_picture == nullptr || writer->m_packet == nullptr) {
        return Error("out of memory setting up the writer of " + name);
    }
    writer->m_picture->format = video.pix_fmt;
    writer->m_picture->width = video.width;
    writer->m_picture->height = video.height;
    if (const int code = av_frame_get_buffer(writer->m_picture, 0); code < 0) {
        return failed("cannot allocate the picture buffer", code);
    }
    writer->m_scaler = sws_getContext(video.width, video.height, AV_PIX_FMT_RGBA, video.width, video.height,
                                      video.pix_fmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (writer->m_scaler == nullptr) {
        return Error("cannot convert the pictures to " + std::string(av_get_pix_fmt_name(video.pix_fmt)));
    }

    if (settings.audioSampleRate > 0 && settings.audioChannels > 0) {
        const AVCodec* audioEncoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
        writer->m_audioStream = avformat_new_stream(writer->m_format, nullptr);
        if (writer->m_audioStream == nullptr) {
            return Error("cannot add the sound track");
        }
        writer->m_audioCodec = avcodec_alloc_context3(audioEncoder);
        if (writer->m_audioCodec == nullptr) {
            return Error("out of memory allocating the sound encoder");
        }
        AVCodecContext& audio = *writer->m_audioCodec;
        audio.sample_fmt = firstSupported(*audioEncoder, AV_CODEC_CONFIG_SAMPLE_FORMAT, AV_SAMPLE_FMT_FLTP);
        audio.sample_rate = nearestSampleRate(*audioEncoder, static_cast<int>(settings.audioSampleRate));
        av_channel_layout_default(&audio.ch_layout, settings.audioChannels);
        audio.bit_rate = settings.audioBitRate > 0 ? settings.audioBitRate : 64000LL * settings.audioChannels;
        audio.time_base = AVRational{1, audio.sample_rate};
        if ((writer->m_format->oformat->flags & AVFMT_GLOBALHEADER) != 0) {
            audio.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (const int code = avcodec_open2(&audio, audioEncoder, nullptr); code < 0) {
            return failed(std::string("cannot open the ") + audioEncoder->name + " encoder", code);
        }
        if (const int code = avcodec_parameters_from_context(writer->m_audioStream->codecpar, &audio); code < 0) {
            return failed("cannot describe the sound track", code);
        }
        writer->m_audioStream->time_base = audio.time_base;

        AVChannelLayout source{};
        av_channel_layout_default(&source, settings.audioChannels);
        const int code =
            swr_alloc_set_opts2(&writer->m_resampler, &audio.ch_layout, audio.sample_fmt, audio.sample_rate, &source,
                                AV_SAMPLE_FMT_S16, static_cast<int>(settings.audioSampleRate), 0, nullptr);
        if (code < 0) {
            return failed("cannot set up the audio conversion", code);
        }
        if (const int started = swr_init(writer->m_resampler); started < 0) {
            return failed("cannot start the audio conversion", started);
        }

        // an encoder without a fixed frame size takes whatever it is handed,
        // and a fifth of a second interleaves well against the pictures
        writer->m_audioFrameSize = audio.frame_size > 0 ? audio.frame_size : std::max(1024, audio.sample_rate / 5);
        writer->m_samples = av_frame_alloc();
        if (writer->m_samples == nullptr) {
            return Error("out of memory setting up the writer of " + name);
        }
        writer->m_samples->format = audio.sample_fmt;
        writer->m_samples->nb_samples = writer->m_audioFrameSize;
        writer->m_samples->sample_rate = audio.sample_rate;
        if (const int copied = av_channel_layout_copy(&writer->m_samples->ch_layout, &audio.ch_layout); copied < 0) {
            return failed("cannot set the channel layout", copied);
        }
        if (const int allocated = av_frame_get_buffer(writer->m_samples, 0); allocated < 0) {
            return failed("cannot allocate the sample buffer", allocated);
        }
    }

    if (const int code = avio_open(&writer->m_format->pb, name.c_str(), AVIO_FLAG_WRITE); code < 0) {
        return failed("cannot create " + name, code);
    }
    if (const int code = avformat_write_header(writer->m_format, nullptr); code < 0) {
        return failed("cannot write the header of " + name, code);
    }
    return std::unique_ptr<MediaWriter>(std::move(writer));
}

} // namespace

MediaSupport mediaSupport()
{
    MediaSupport support;
    const AVCodec* video = findVideoEncoder();
    const AVCodec* audio = avcodec_find_encoder(AV_CODEC_ID_AAC);
    const AVOutputFormat* container = av_guess_format("mp4", nullptr, nullptr);
    if (video != nullptr) {
        support.videoCodec = video->name;
    }
    if (audio != nullptr) {
        support.audioCodec = audio->name;
    }
    std::vector<std::string> absent;
    if (container == nullptr) {
        absent.emplace_back("the MP4 muxer");
    }
    if (video == nullptr) {
        absent.emplace_back("an MPEG-4 part 2 or MJPEG encoder");
    }
    if (audio == nullptr) {
        absent.emplace_back("the AAC encoder");
    }
    support.mp4 = absent.empty();
    for (const std::string& item : absent) {
        support.missing += support.missing.empty() ? item : ", " + item;
    }
    return support;
}

Result<std::unique_ptr<MediaWriter>> createMp4(const std::filesystem::path& path, const MediaSettings& settings)
{
    if (Status fenced = file::mayWrite(path); !fenced) {
        return fenced.error();
    }
    return Mp4Writer::make(path, settings);
}

} // namespace th::video
