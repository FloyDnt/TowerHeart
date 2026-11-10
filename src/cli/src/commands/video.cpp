#include "commands.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/video/video.hpp>

#include <filesystem>
#include <memory>

namespace th::cli {

namespace {

void reportVideo(bool asJson, const std::filesystem::path& path, const video::VideoInfo& info)
{
    if (asJson) {
        json::Value out = json::Value::object();
        out.set("file", file::toUtf8(path));
        out.set("codec", info.codec);
        out.set("width", info.width);
        out.set("height", info.height);
        out.set("fps", info.fps);
        out.set("frames", info.frameCount);
        out.set("duration", info.durationSeconds);
        out.set("audioTracks", info.audioTracks);
        if (info.audioTracks != 0) {
            out.set("audioCodec", info.audioCodec);
            out.set("sampleRate", info.audioSampleRate);
            out.set("channels", info.audioChannels);
        }
        printJson(out);
        return;
    }
    line("video      : {}", file::toUtf8(path));
    line("codec      : {}", info.codec);
    line("size       : {} x {}", info.width, info.height);
    line("fps        : {}", info.fps);
    line("frames     : {}", str::groupDigits(info.frameCount));
    line("duration   : {} s", info.durationSeconds);
    if (info.audioTracks == 0) {
        line("audio      : none");
        return;
    }
    line("audio      : {} track(s), {}", info.audioTracks, info.audioCodec);
    line("rate       : {} Hz", info.audioSampleRate);
    line("channels   : {}{}", info.audioChannels,
         info.audioChannels == 1   ? "  (mono)"
         : info.audioChannels == 2 ? "  (stereo)"
                                   : "");
}

} // namespace

/// The lines of `thcli help` about this command.
void helpVideo()
{
    line("  thcli video <file.bik> [--json]              video: size, fps, frames, audio track");
    line("              [--frame N <out.tga>]             --frame writes one decoded frame");
}

int runVideo(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli video <file.bik> [--json] | thcli video <file.bik> --frame N <out.tga>");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const bool asJson = args.has("json");

    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
    if (!decoder) {
        return fail(decoder.error().message);
    }
    const video::VideoInfo& info = (*decoder)->info();
    reportVideo(asJson, path, info);

    if (!args.has("frame")) {
        return 0;
    }
    if (args.positional.size() < 2) {
        return fail("usage: thcli video <file.bik> --frame N <out.tga>");
    }
    const long long wanted = args.getInt("frame", 0);
    if (wanted < 0) {
        return fail("frame numbers start at zero");
    }

    // Bink has no keyframe index worth seeking with, so the wanted frame is
    // reached the way the player will reach it: by decoding up to it.
    video::VideoFrame frame;
    u64 decoded = 0;
    for (;;) {
        Result<bool> more = (*decoder)->next(frame);
        if (!more) {
            return fail(more.error().message);
        }
        if (!*more) {
            return fail("the file ends after " + std::to_string(decoded) + " frames, no frame " +
                        std::to_string(wanted));
        }
        ++decoded;
        if (frame.index == static_cast<u32>(wanted)) {
            break;
        }
    }

    const std::filesystem::path out = file::fromUtf8(args.positional[1]);
    if (const Status status = writeTga(out, info.width, info.height, frame.rgba); !status) {
        return fail(status.error().message);
    }
    if (!asJson) {
        line("wrote      : frame {} at {} s  ->  {}", frame.index, frame.timeSeconds, file::toUtf8(out));
    }
    return 0;
}

} // namespace th::cli
