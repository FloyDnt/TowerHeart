// Stands in for decode_ffmpeg.cpp in a build configured without FFmpeg, so
// that the core libraries, the CLI and the application build without it: video
// files are still listed and their headers still read.

#include <th/core/file.hpp>
#include <th/video/video.hpp>

namespace th::video {

bool videoSupportAvailable()
{
    return false;
}

Result<std::unique_ptr<VideoDecoder>> open(const std::filesystem::path& path)
{
    return Error("video decoding is not built into this binary: " + file::toUtf8(path));
}

} // namespace th::video
