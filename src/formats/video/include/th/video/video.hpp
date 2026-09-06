#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace th::video {

/// What a video file holds. The fields that need a decoder (the audio ones)
/// stay at zero when only the container header was read.
struct VideoInfo
{
    u32 width = 0;
    u32 height = 0;
    double fps = 0;
    u32 frameCount = 0;
    double durationSeconds = 0;
    u32 audioTracks = 0;
    u32 audioSampleRate = 0;
    u16 audioChannels = 0;
    std::string codec;      // signature of the header, "binki" and the like
    std::string audioCodec; // codec of the first audio track, empty without one
};

/// One decoded frame (RGBA8, top row first) plus the audio that belongs to it,
/// interleaved 16 bit samples as an audio clip carries them.
struct VideoFrame
{
    u32 index = 0;
    double timeSeconds = 0;
    Bytes rgba;
    std::vector<i16> audio; // samples decoded since the previous frame
    /// Time of the first sample of `audio` in the file, meaningless when
    /// there is none. A Bink audio packet covers several pictures, so the
    /// sound handed over with a picture does not begin where the picture
    /// does; a player that starts in the middle of a file needs this to know
    /// where the samples it just buffered belong.
    double audioStartSeconds = 0;

    [[nodiscard]] u64 audioFrameCount(u16 channels) const { return channels ? audio.size() / channels : 0; }
};

/// Frame by frame decoder, forward only apart from `rewind`. The implementation
/// uses FFmpeg when the build has TH_WITH_FFMPEG; without it `open` reports
/// that video decoding is not in this binary.
class VideoDecoder
{
public:
    virtual ~VideoDecoder() = default;

    [[nodiscard]] virtual const VideoInfo& info() const = 0;

    /// Decodes the next frame into `frame`, reusing its buffers. False without
    /// an error means the stream ended.
    [[nodiscard]] virtual Result<bool> next(VideoFrame& frame) = 0;

    /// Starts over from the first frame.
    [[nodiscard]] virtual Status rewind() = 0;
};

[[nodiscard]] Result<std::unique_ptr<VideoDecoder>> open(const std::filesystem::path& path);

/// Reads only the container header (no decoding needed): size, fps, frames.
[[nodiscard]] Result<VideoInfo> probeBink(ByteSpan head);

[[nodiscard]] bool videoSupportAvailable();

} // namespace th::video
