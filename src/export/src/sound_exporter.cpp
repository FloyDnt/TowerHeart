#include <th/audio/audio.hpp>
#include <th/container/pack.hpp>
#include <th/core/file.hpp>
#include <th/core/strings.hpp>
#include <th/export/export_job.hpp>
#include <th/export/sound_exporter.hpp>

namespace th::exporter {

namespace {

/// The two ways out, spelled the way ExportOptions::audioFormat takes them.
/// Vorbis is not among them: no build of this project carries an encoder for
/// it, and a format nobody can write is not an option worth offering.
enum class SoundFormat
{
    Wav,   // decoded to 16 bit PCM
    Stored // the payload of the record as it lies
};

bool soundFormatOf(std::string_view name, SoundFormat& format)
{
    if (name == "wav") {
        format = SoundFormat::Wav;
    } else if (name == "stored") {
        format = SoundFormat::Stored;
    } else {
        return false;
    }
    return true;
}

/// Extension a stored payload gets: the one its own first bytes call for, not
/// the one the record remembers importing it from. `sourceName` is field 100
/// and only answers for a blob whose magic says nothing.
std::string storedExtension(audio::Container container, const std::string& sourceName)
{
    switch (container) {
    case audio::Container::Wave: return "wav";
    case audio::Container::Mp3: return "mp3";
    case audio::Container::Unknown: break;
    }
    const std::string fromName = file::extension(file::fromUtf8(sourceName));
    return fromName.empty() ? "bin" : fromName;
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

/// Decodes a blob and writes it as a wave file, loop points and all.
Status writeDecoded(ByteSpan data, const std::string& name, const std::filesystem::path& out,
                    const ExportOptions& options, ExportOutput& output)
{
    const Result<audio::AudioClip> clip = audio::decode(data, name);
    if (!clip) {
        return clip.error();
    }
    const Result<Bytes> wave = audio::encodeWav(*clip);
    if (!wave) {
        return wave.error();
    }
    return writeFile(out, ByteSpan(*wave), options, output);
}

} // namespace

bool SoundExporter::accepts(AssetKind kind) const
{
    // sound effects, the voice lines of a voice pack (the same record class in
    // a pack of their own) and the loose dialogue files
    return kind == AssetKind::Sound || kind == AssetKind::Voice || kind == AssetKind::Speech;
}

Result<ExportOutput> SoundExporter::run(const AssetRef& asset, const ExportTarget& target, const ExportOptions& options,
                                        const ExportContext& context, const ProgressCallback& progress,
                                        const CancelToken& cancel)
{
    SoundFormat format = SoundFormat::Wav;
    if (!soundFormatOf(str::toLower(options.audioFormat), format)) {
        return Error("unknown audio format: " + options.audioFormat);
    }
    const std::filesystem::path source = context.resolve(asset);
    ExportOutput output;

    progress({0.1f, "reading"});
    if (asset.chunk.empty()) {
        // a loose dialogue file: an MP3 of its own, so storing it is a copy
        const Result<Bytes> data = file::readAll(source);
        if (!data) {
            return data.error();
        }
        if (cancel.cancelled()) {
            return Error(kCancelledMessage);
        }
        const std::string name = asset.name.empty() ? file::toUtf8(source.filename()) : asset.name;
        progress({0.6f, "writing"});
        if (format == SoundFormat::Stored) {
            const std::string extension = storedExtension(audio::containerOf(*data), file::toUtf8(source.filename()));
            if (const Status status = writeFile(target.file(extension), ByteSpan(*data), options, output); !status) {
                return status.error();
            }
            return output;
        }
        if (const Status status = writeDecoded(ByteSpan(*data), name, target.file("wav"), options, output); !status) {
            return status.error();
        }
        return output;
    }

    const Result<std::shared_ptr<const container::Pack>> pack = context.openPack(source);
    if (!pack) {
        return pack.error();
    }
    // every sound record sits in the main asset list, which is the list
    // findRecord knows
    const container::AssetRecord* record = (*pack)->findRecord(asset.chunk);
    if (record == nullptr) {
        return Error("no record " + asset.chunk + " in " + file::toUtf8(source));
    }
    const Result<audio::SoundEffect> sound = audio::soundEffectData(**pack, *record);
    if (!sound) {
        return sound.error();
    }
    if (cancel.cancelled()) {
        return Error(kCancelledMessage);
    }

    progress({0.6f, "writing"});
    if (format == SoundFormat::Stored) {
        const std::string extension = storedExtension(sound->container, sound->sourceName);
        if (const Status status = writeFile(target.file(extension), sound->data, options, output); !status) {
            return status.error();
        }
        return output;
    }
    const std::string name = sound->name.empty() ? sound->chunk : sound->name;
    if (const Status status = writeDecoded(sound->data, name, target.file("wav"), options, output); !status) {
        return status.error();
    }
    return output;
}

} // namespace th::exporter
