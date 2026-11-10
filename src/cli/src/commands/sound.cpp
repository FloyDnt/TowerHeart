#include "commands.hpp"

#include <th/audio/audio.hpp>
#include <th/container/file_kind.hpp>
#include <th/container/pack.hpp>
#include <th/container/packed_pack.hpp>
#include <th/container/tree.hpp>
#include <th/container/writer.hpp>
#include <th/core/file.hpp>
#include <th/core/json.hpp>
#include <th/core/strings.hpp>

#include <filesystem>
#include <utility>

namespace th::cli {

namespace {

/// Field ids of a record in the order it stores them.
std::string fieldList(const container::List& list)
{
    std::string out;
    for (const container::Entry& entry : list.entries) {
        if (!out.empty()) {
            out += ", ";
        }
        out += std::to_string(entry.id);
    }
    return out;
}

/// One report for both sources of a clip: a sound record of a pack (then
/// `record` and `sound` are set) and a loose dialogue file.
struct SoundReport
{
    const std::filesystem::path& path;
    const container::AssetRecord* record;
    const audio::SoundEffect* sound;
    const audio::AudioInfo& info;
    const audio::AudioClip& clip;
};

/// Prints the clip of the report as one JSON object.
void printSoundJson(const SoundReport& report)
{
    const container::AssetRecord* record = report.record;
    const audio::SoundEffect* sound = report.sound;
    const audio::AudioInfo& info = report.info;
    const audio::AudioClip& clip = report.clip;
    json::Value out = json::Value::object();
    out.set("file", file::toUtf8(report.path));
    if (sound != nullptr && record != nullptr) {
        out.set("chunk", sound->chunk);
        out.set("name", sound->name);
        out.set("sourceName", sound->sourceName);
        json::Value ids = json::Value::array();
        for (const container::Entry& entry : record->record.list.entries) {
            ids.push(entry.id);
        }
        out.set("fields", std::move(ids));
        if (sound->format) {
            out.set("format", *sound->format);
        }
        if (sound->extra) {
            out.set("extra", *sound->extra);
        }
    } else {
        out.set("name", clip.name);
    }
    out.set("container", audio::containerName(info.container));
    out.set("codec", audio::codecName(clip.codec));
    out.set("sampleRate", clip.sampleRate);
    out.set("channels", clip.channels);
    out.set("frames", clip.frameCount());
    out.set("duration", clip.durationSeconds());
    out.set("bytes", info.byteSize);
    if (clip.loop) {
        json::Value loop = json::Value::object();
        loop.set("start", clip.loop->start);
        loop.set("end", clip.loop->end);
        out.set("loop", std::move(loop));
    } else {
        out.set("loop", json::Value());
    }
    printJson(out);
}

/// Prints the clip of the report as text.
void printSoundText(const SoundReport& report)
{
    const container::AssetRecord* record = report.record;
    const audio::SoundEffect* sound = report.sound;
    const audio::AudioInfo& info = report.info;
    const audio::AudioClip& clip = report.clip;
    if (sound != nullptr && record != nullptr) {
        line("sound      : {}  ({})", sound->name, sound->chunk);
        line("pack       : {}", file::toUtf8(report.path));
        line("source     : {}", sound->sourceName);
        line("fields     : {}", fieldList(record->record.list));
        if (sound->format) {
            line("field 101  : {}", *sound->format);
        }
        if (sound->extra) {
            line("field 104  : {}", *sound->extra);
        }
    } else {
        line("sound      : {}", clip.name);
        line("file       : {}", file::toUtf8(report.path));
    }
    line("container  : {}", audio::containerName(info.container));
    line("codec      : {}", audio::codecName(clip.codec));
    line("rate       : {} Hz", clip.sampleRate);
    line("channels   : {}{}", clip.channels, clip.channels == 1 ? "  (mono)" : clip.channels == 2 ? "  (stereo)" : "");
    line("frames     : {}", str::groupDigits(clip.frameCount()));
    line("duration   : {} s", clip.durationSeconds());
    line("loop       : {}", clip.loop ? str::format("{} .. {}", clip.loop->start, clip.loop->end) : "none");
    line("bytes      : {}", str::groupDigits(info.byteSize));
}

/// Prints the report as one JSON object, or as text.
void reportSound(bool asJson, const SoundReport& report)
{
    if (asJson) {
        printSoundJson(report);
        return;
    }
    printSoundText(report);
}

constexpr Argument kSoundRecordArguments[] = {
    {.name = "pack", .kind = Kind::File, .meaning = "the resource pack"},
    {.name = "chunk|name", .meaning = "the sound record by its chunk, or a sound effect by its name"},
};
constexpr Argument kSoundFileArguments[] = {
    {.name = "file.mp3", .kind = Kind::File, .meaning = "a loose dialogue file"},
};
constexpr Option kSoundOptions[] = {kJsonOption};
constexpr Form kSoundForms[] = {
    {.id = "sound.record",
     .usage = "thcli sound <pack> <chunk|name> [--json]",
     .description = "sound: record fields, codec, frames, loop",
     .arguments = kSoundRecordArguments,
     .options = kSoundOptions},
    {.id = "sound.file",
     .usage = "thcli sound <file.mp3> [--json]",
     .description = "the same for a loose dialogue file",
     .arguments = kSoundFileArguments,
     .options = kSoundOptions},
};

} // namespace

const Description kSoundDescription{.summary = "sound: record fields, codec, frames, loop", .forms = kSoundForms};

int runSound(const Args& args)
{
    if (args.positional.empty()) {
        return fail("usage: thcli sound <pack> <chunk|name> [--json] | thcli sound <file.mp3> [--json]");
    }
    const std::filesystem::path path = file::fromUtf8(args.positional[0]);
    const bool asJson = args.has("json");

    // one positional: a loose dialogue file, with no record around it
    if (args.positional.size() < 2) {
        Result<Bytes> bytes = file::readAll(path);
        if (!bytes) {
            return fail(bytes.error().message);
        }
        const std::string name = file::toUtf8(path.stem());
        Result<audio::AudioInfo> info = audio::probe(*bytes, name);
        Result<audio::AudioClip> clip = audio::decode(*bytes, name);
        if (!clip) {
            return fail(clip.error().message);
        }
        reportSound(asJson, SoundReport{path, nullptr, nullptr, *info, *clip});
        return 0;
    }

    Result<container::Pack> pack = container::Pack::open(path);
    if (!pack) {
        return fail(pack.error().message);
    }
    const std::string& wanted = args.positional[1];
    const container::AssetRecord* record = pack->findRecord(wanted);
    if (record == nullptr) {
        for (const container::AssetRecord& candidate : pack->assetRecords()) {
            if (candidate.record.flag == audio::recordClass::kSoundEffect && str::iequals(candidate.name, wanted)) {
                record = pack->findRecord(candidate.chunk);
                break;
            }
        }
    }
    if (record == nullptr) {
        return fail("no such record: " + wanted);
    }

    Result<audio::SoundEffect> sound = audio::soundEffectData(*pack, *record);
    if (!sound) {
        return fail(sound.error().message);
    }
    Result<audio::AudioInfo> info = audio::probe(sound->data, sound->name);
    Result<audio::AudioClip> clip = audio::decode(sound->data, sound->name);
    if (!clip) {
        return fail(clip.error().message);
    }
    reportSound(asJson, SoundReport{path, record, &*sound, *info, *clip});
    return 0;
}

} // namespace th::cli
