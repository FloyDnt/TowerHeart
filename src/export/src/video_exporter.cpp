#include <th/audio/audio.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/video_exporter.hpp>
#include <th/image/png.hpp>
#include <th/video/video.hpp>

#include <cmath>
#include <string>
#include <vector>

namespace th::exporter {

namespace {

/// The two ways out, spelled the way ExportOptions::videoFormat takes them.
enum class MovieFormat
{
    PngSequence,
    Mp4
};

bool movieFormatOf(std::string_view name, MovieFormat& format)
{
    if (name == "png-sequence") {
        format = MovieFormat::PngSequence;
    } else if (name == "mp4") {
        format = MovieFormat::Mp4;
    } else {
        return false;
    }
    return true;
}

Status writeFile(const std::filesystem::path& out, ByteSpan data, const ExportOptions& options, ExportOutput& output)
{
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return {};
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status;
    }
    if (const Status status = file::writeAll(out, data); !status) {
        return status;
    }
    output.written.push_back(out);
    output.bytes += data.size();
    return {};
}

/// Frames of silence to lay down before samples that begin at `startSeconds`.
/// A Bink audio packet covers several pictures, so the sound handed over with
/// a picture does not begin where the picture does; taking the packets as they
/// come would pull the whole track towards the start of the file.
u64 silenceBefore(double startSeconds, u32 sampleRate, u64 written)
{
    if (sampleRate == 0 || startSeconds <= 0) {
        return 0;
    }
    const auto at = static_cast<u64>(std::llround(startSeconds * sampleRate));
    return at > written ? at - written : 0;
}

/// Progress of one frame inside the share the pipeline gave this asset:
/// decoding and writing the pictures is all of the work there is.
float frameProgress(u32 done, u32 total)
{
    if (total == 0) {
        return 0.5f;
    }
    return 0.05f + 0.9f * (static_cast<float>(done) / static_cast<float>(total));
}

Result<ExportOutput> writePngSequence(video::VideoDecoder& decoder, const ExportTarget& target,
                                      const ExportOptions& options, const ProgressCallback& progress,
                                      const CancelToken& cancel)
{
    const video::VideoInfo& info = decoder.info();
    ExportOutput output;
    if (!image::pngWriterAvailable()) {
        return Error("the PNG writer is not built into this binary");
    }
    const u32 digits = frameIndexDigits(info.frameCount);
    std::vector<i16> track;
    video::VideoFrame frame;
    u32 written = 0;
    for (;;) {
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }
        const Result<bool> more = decoder.next(frame);
        if (!more) {
            return more.error();
        }
        if (!*more) {
            break;
        }
        const Result<Bytes> png = image::encodePng(info.width, info.height, ByteSpan(frame.rgba));
        if (!png) {
            return png.error();
        }
        const std::string name = frameFileName(target.baseName, frame.index, digits);
        if (const Status status = writeFile(target.directory / file::fromUtf8(name), ByteSpan(*png), options, output);
            !status) {
            return status.error();
        }
        if (!frame.audio.empty() && info.audioChannels > 0) {
            const u64 have = track.size() / info.audioChannels;
            const u64 silence = silenceBefore(frame.audioStartSeconds, info.audioSampleRate, have);
            track.insert(track.end(), static_cast<size_t>(silence) * info.audioChannels, i16{0});
            track.insert(track.end(), frame.audio.begin(), frame.audio.end());
        }
        ++written;
        progress({frameProgress(written, info.frameCount), "frame " + std::to_string(written)});
    }

    if (track.empty()) {
        // one file of the game carries no audio track at all, and a wave file
        // of nothing would be a file that says the sound was lost
        output.warnings.push_back("no audio track in this file, so no wave file beside the pictures");
        return output;
    }
    audio::AudioClip clip;
    clip.name = target.baseName;
    clip.codec = audio::Codec::Pcm16;
    clip.sampleRate = info.audioSampleRate;
    clip.channels = info.audioChannels;
    clip.samples = std::move(track);
    const Result<Bytes> wave = audio::encodeWav(clip);
    if (!wave) {
        return wave.error();
    }
    if (const Status status = writeFile(target.file("wav"), ByteSpan(*wave), options, output); !status) {
        return status.error();
    }
    return output;
}

Result<ExportOutput> writeMp4(video::VideoDecoder& decoder, const ExportTarget& target, const ExportOptions& options,
                              const ProgressCallback& progress, const CancelToken& cancel)
{
    const video::VideoInfo& info = decoder.info();
    ExportOutput output;
    const video::MediaSupport support = video::mediaSupport();
    if (!support.mp4) {
        return Error("writing an MP4 is not built into this binary: " + support.missing +
                     " (the vcpkg feature would have to carry the encoders); the PNG sequence needs none");
    }
    const std::filesystem::path out = target.file("mp4");
    if (!options.overwrite && std::filesystem::exists(out)) {
        output.warnings.push_back("kept the file already there: " + file::toUtf8(out));
        return output;
    }
    if (const Status status = file::ensureDirectory(out.parent_path()); !status) {
        return status.error();
    }

    video::MediaSettings settings;
    settings.width = info.width;
    settings.height = info.height;
    settings.fps = info.fps;
    settings.audioSampleRate = info.audioSampleRate;
    settings.audioChannels = info.audioChannels;
    Result<std::unique_ptr<video::MediaWriter>> writer = video::createMp4(out, settings);
    if (!writer) {
        return writer.error();
    }

    std::vector<i16> silence;
    video::VideoFrame frame;
    u64 audioWritten = 0;
    u32 written = 0;
    for (;;) {
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }
        const Result<bool> more = decoder.next(frame);
        if (!more) {
            return more.error();
        }
        if (!*more) {
            break;
        }
        if (const Status status = (*writer)->writeFrame(ByteSpan(frame.rgba)); !status) {
            return status.error();
        }
        if (!frame.audio.empty() && info.audioChannels > 0) {
            const u64 gap = silenceBefore(frame.audioStartSeconds, info.audioSampleRate, audioWritten);
            if (gap > 0) {
                silence.assign(static_cast<size_t>(gap) * info.audioChannels, i16{0});
                if (const Status status = (*writer)->writeAudio(silence.data(), gap); !status) {
                    return status.error();
                }
                audioWritten += gap;
            }
            const u64 frames = frame.audio.size() / info.audioChannels;
            if (const Status status = (*writer)->writeAudio(frame.audio.data(), frames); !status) {
                return status.error();
            }
            audioWritten += frames;
        }
        ++written;
        progress({frameProgress(written, info.frameCount), "frame " + std::to_string(written)});
    }
    if (const Status status = (*writer)->finish(); !status) {
        return status.error();
    }
    if (info.audioTracks == 0) {
        output.warnings.push_back("no audio track in this file, so the MP4 carries pictures only");
    }
    output.written.push_back(out);
    std::error_code error;
    output.bytes += std::filesystem::file_size(out, error);
    return output;
}

} // namespace

u32 frameIndexDigits(u32 frameCount)
{
    u32 digits = 1;
    for (u32 last = frameCount > 0 ? frameCount - 1 : 0; last >= 10; last /= 10) {
        ++digits;
    }
    return digits < 4 ? 4 : digits;
}

std::string frameFileName(const std::string& baseName, u32 index, u32 digits)
{
    std::string number = std::to_string(index);
    if (number.size() < digits) {
        number.insert(0, digits - number.size(), '0');
    }
    return baseName + "_" + number + ".png";
}

bool VideoExporter::accepts(AssetKind kind) const
{
    return kind == AssetKind::Video;
}

Result<ExportOutput> VideoExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                        const ExportContext& context, const ProgressCallback& progress,
                                        const CancelToken& cancel)
{
    MovieFormat format = MovieFormat::PngSequence;
    if (!movieFormatOf(str::toLower(options.videoFormat), format)) {
        return Error("unknown video format: " + options.videoFormat);
    }
    progress({0.02f, "opening"});
    Result<std::unique_ptr<video::VideoDecoder>> decoder = video::open(context.resolve(asset));
    if (!decoder) {
        return decoder.error();
    }
    return format == MovieFormat::Mp4 ? writeMp4(**decoder, target, options, progress, cancel)
                                      : writePngSequence(**decoder, target, options, progress, cancel);
}

} // namespace th::exporter
