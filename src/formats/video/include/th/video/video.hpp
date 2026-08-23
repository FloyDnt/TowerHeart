#pragma once

#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <filesystem>
#include <memory>
#include <string>

namespace th::video {

struct VideoInfo
{
    u32 width = 0;
    u32 height = 0;
    double fps = 0;
    u32 frameCount = 0;
    double durationSeconds = 0;
    u32 audioSampleRate = 0;
    u16 audioChannels = 0;
    std::string codec; // "bink"
};

/// One decoded frame (RGBA8, top row first) plus the audio that belongs to it.
struct VideoFrame
{
    u32 index = 0;
    double timeSeconds = 0;
    Bytes rgba;
    std::vector<i16> audio; // interleaved samples decoded since the previous frame
};

/// Frame by frame decoder. The implementation uses FFmpeg when the build has
/// TH_WITH_FFMPEG; without it `open` reports that video is unavailable.
class VideoDecoder
{
public:
    virtual ~VideoDecoder() = default;

    [[nodiscard]] virtual const VideoInfo& info() const = 0;
    /// Decodes the next frame; false at the end of the stream.
    [[nodiscard]] virtual bool next(VideoFrame& frame) = 0;
    virtual void rewind() = 0;
};

[[nodiscard]] Result<std::unique_ptr<VideoDecoder>> open(const std::filesystem::path& path);

/// Reads only the container header (no decoding needed): size, fps, frames.
[[nodiscard]] Result<VideoInfo> probeBink(ByteSpan head);

[[nodiscard]] bool videoSupportAvailable();

} // namespace th::video
