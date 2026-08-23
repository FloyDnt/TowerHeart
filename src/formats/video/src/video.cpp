#include <th/core/byte_reader.hpp>
#include <th/video/video.hpp>

#include <cstring>

namespace th::video {

bool videoSupportAvailable()
{
#if defined(TH_WITH_FFMPEG)
    return true;
#else
    return false;
#endif
}

Result<VideoInfo> probeBink(ByteSpan head)
{
    if (head.size() < 44 || std::memcmp(head.data(), "BIK", 3) != 0) {
        return Error("missing Bink signature");
    }
    try {
        ByteReader r(head, 4);
        r.u32v(); // file size without the first 8 bytes
        VideoInfo info;
        info.codec = std::string("bink") + static_cast<char>(head[3]);
        info.frameCount = r.u32v();
        r.u32v(); // largest frame size
        r.u32v(); // frame count again
        info.width = r.u32v();
        info.height = r.u32v();
        const u32 fpsNum = r.u32v();
        const u32 fpsDen = r.u32v();
        info.fps = fpsDen ? static_cast<double>(fpsNum) / fpsDen : 0.0;
        r.u32v(); // video flags
        const u32 audioTracks = r.u32v();
        info.audioChannels = audioTracks ? 2 : 0;
        info.durationSeconds = info.fps > 0 ? info.frameCount / info.fps : 0.0;
        return info;
    } catch (const ReadError& e) {
        return Error(std::string("malformed Bink header: ") + e.what());
    }
}

Result<std::unique_ptr<VideoDecoder>> open(const std::filesystem::path& path)
{
    (void)path;
#if defined(TH_WITH_FFMPEG)
    return Error("the FFmpeg decoder is not implemented yet (see the plan: Phase 7)");
#else
    return Error("video decoding needs a build with TH_WITH_FFMPEG");
#endif
}

} // namespace th::video
