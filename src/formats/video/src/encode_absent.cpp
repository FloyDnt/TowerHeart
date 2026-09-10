// Stands in for encode_ffmpeg.cpp in a build configured without FFmpeg: there
// is no encoder at all, so an export says which one it would need instead of
// leaving a file nobody could play.

#include <th/core/file.hpp>
#include <th/video/video.hpp>

namespace th::video {

MediaSupport mediaSupport()
{
    MediaSupport support;
    support.missing = "this build carries no media encoder at all";
    return support;
}

Result<std::unique_ptr<MediaWriter>> createMp4(const std::filesystem::path& path, const MediaSettings&)
{
    return Error("writing an MP4 is not built into this binary: " + file::toUtf8(path));
}

} // namespace th::video
