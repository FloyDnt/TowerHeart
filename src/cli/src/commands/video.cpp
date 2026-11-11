#include "commands.hpp"

#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>
#include <th/video/video.hpp>

#include <filesystem>
#include <memory>

namespace th::cli {

namespace {

json::Value videoJson(const std::filesystem::path& path, const video::VideoInfo& info)
{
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
    return out;
}

void printVideoText(const std::filesystem::path& path, const video::VideoInfo& info)
{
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

constexpr Argument kVideoInfoArguments[] = {
    {.name = "file.bik", .kind = Kind::File, .meaning = "the Bink video"},
};
constexpr Argument kVideoFrameArguments[] = {
    {.name = "file.bik", .kind = Kind::File, .meaning = "the Bink video"},
    {.name = "out.tga", .kind = Kind::OutFile, .meaning = "the frame written as a TGA picture"},
};
constexpr Option kVideoInfoOptions[] = {kJsonOption};
constexpr Option kVideoFrameOptions[] = {
    {.name = "frame",
     .kind = Kind::Number,
     .placeholder = "N",
     .required = true,
     .meaning = "frame to decode and write, the first one 0"},
    kJsonOption,
};
constexpr Form kVideoForms[] = {
    {.id = "video.info",
     .usage = "thcli video <file.bik> [--json]",
     .description = "video: size, fps, frames, audio track",
     .arguments = kVideoInfoArguments,
     .options = kVideoInfoOptions},
    {.id = "video.frame",
     .usage = "thcli video <file.bik> --frame N <out.tga> [--json]",
     .description = "--frame writes one decoded frame",
     .arguments = kVideoFrameArguments,
     .options = kVideoFrameOptions,
     .writes = true},
};

} // namespace

const Description kVideoDescription{.summary = "video: size, fps, frames, audio track", .forms = kVideoForms};

namespace {

/// The frame of --frame decoded and written to the file the second argument
/// names, added to `written`, with a line of what was written unless the line
/// holds --json; the exit code.
int writeFrame(const Args& args, video::VideoDecoder& decoder, const video::VideoInfo& info, json::Value& written)
{
    const long long wanted = args.getInt("frame", 0);
    if (wanted < 0) {
        return fail("frame numbers start at zero");
    }
    // Bink has no keyframe index worth seeking with, so the wanted frame is
    // reached the way the player will reach it: by decoding up to it.
    video::VideoFrame frame;
    u64 decoded = 0;
    for (;;) {
        Result<bool> more = decoder.next(frame);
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
    json::Value item = writtenFile(out);
    item.set("frame", frame.index);
    item.set("time", frame.timeSeconds);
    written.push(std::move(item));
    if (!args.has("json")) {
        line("wrote      : frame {} at {} s  ->  {}", frame.index, frame.timeSeconds, file::toUtf8(out));
    }
    return 0;
}

} // namespace

int runVideo(const Args& args)
{
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const bool asJson = args.has("json");

    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(path);
    if (!decoder) {
        return fail(decoder.error().message);
    }
    const video::VideoInfo& info = (*decoder)->info();
    if (!asJson) {
        printVideoText(path, info);
    }
    json::Value written = json::Value::array();
    if (args.fits("video.frame")) {
        if (const int code = writeFrame(args, **decoder, info, written); code != 0) {
            return code;
        }
    }
    // the document goes out once the frame is written
    if (asJson) {
        json::Value out = videoJson(path, info);
        if (args.fits("video.frame")) {
            out.set("written", std::move(written));
        }
        printJson(out);
    }
    return 0;
}

} // namespace th::cli
