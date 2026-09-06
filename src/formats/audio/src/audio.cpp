#include "codecs.hpp"

#include <th/container/list.hpp>
#include <th/core/byte_reader.hpp>

#include <cstring>

namespace th::audio {

namespace {

bool tagAt(ByteSpan data, u64 offset, const char* tag)
{
    return data.size() >= offset + 4 && std::memcmp(data.data() + offset, tag, 4) == 0;
}

} // namespace

const char* containerName(Container value)
{
    switch (value) {
    case Container::Wave: return "wav";
    case Container::Mp3: return "mp3";
    case Container::Unknown: break;
    }
    return "unknown";
}

const char* codecName(Codec value)
{
    switch (value) {
    case Codec::Pcm16: return "PCM 16 bit";
    case Codec::ImaAdpcm4: return "IMA ADPCM 4 bit";
    case Codec::Mp3: return "MP3";
    case Codec::Unknown: break;
    }
    return "unknown";
}

Container containerOf(ByteSpan data)
{
    if (tagAt(data, 0, "RIFF") && tagAt(data, 8, "WAVE")) {
        return Container::Wave;
    }
    if (data.size() >= 3 && std::memcmp(data.data(), "ID3", 3) == 0) {
        return Container::Mp3;
    }
    if (data.size() >= 2 && data[0] == 0xFF && (data[1] & 0xE0) == 0xE0) {
        return Container::Mp3;
    }
    return Container::Unknown;
}

Result<AudioInfo> probe(ByteSpan data, const std::string& name)
{
    AudioInfo info;
    info.name = name;
    info.byteSize = data.size();
    info.container = containerOf(data);
    if (info.container == Container::Mp3) {
        info.codec = Codec::Mp3;
        return info;
    }
    if (info.container != Container::Wave) {
        return info;
    }
    try {
        ByteReader r(data, 12);
        while (r.remaining() >= 8) {
            const std::string chunk = r.fixedString(4);
            const u32 size = r.u32v();
            const u64 next = r.tell() + size + (size & 1);
            if (chunk == "fmt ") {
                info.formatTag = r.u16v();
                info.channels = r.u16v();
                info.sampleRate = r.u32v();
                r.u32v(); // average bytes per second
                info.blockAlign = r.u16v();
                info.bitsPerSample = r.u16v();
                info.codec = codecOfWave(info.formatTag, info.bitsPerSample);
            } else if (chunk == "smpl") {
                info.hasLoop = true;
            }
            r.seek(next);
        }
    } catch (const ReadError&) {
        // a truncated header still tells the container and whatever was read
    }
    return info;
}

Result<AudioClip> decode(ByteSpan data, const std::string& name)
{
    switch (containerOf(data)) {
    case Container::Wave: return decodeWav(data, name);
    case Container::Mp3: return decodeMp3(data, name);
    case Container::Unknown: break;
    }
    return Error("neither a wave file nor an mp3 stream: " + named(name));
}

Result<SoundEffect> soundEffectData(const container::Pack& pack, const container::AssetRecord& record)
{
    if (record.record.flag != recordClass::kSoundEffect) {
        return Error("not a sound effect record: " + record.chunk + " " + record.record.flagText());
    }
    const ByteSpan bytes = pack.bytes();
    const container::List& fields = record.record.list;

    SoundEffect sound;
    sound.chunk = record.chunk;
    sound.name = record.name;
    try {
        if (const container::Entry* entry = fields.find(soundField::kSourceName)) {
            sound.sourceName = container::readLengthString(bytes, *entry);
        }
        if (const container::Entry* entry = fields.find(soundField::kFormat)) {
            sound.format = container::readI32(bytes, *entry);
        }
        if (const container::Entry* entry = fields.find(soundField::kExtra)) {
            sound.extra = container::readI32(bytes, *entry);
        }

        const container::Entry* payload = fields.find(soundField::kPayload);
        if (payload == nullptr) {
            return Error("sound effect record without the payload field: " + record.chunk);
        }
        const std::optional<container::List> inner = container::parseList(bytes, *payload);
        const container::Entry* size = inner ? inner->find(soundField::kPayloadSize) : nullptr;
        const container::Entry* data = inner ? inner->find(soundField::kPayloadData) : nullptr;
        if (size == nullptr || data == nullptr) {
            return Error("payload of a sound effect record is not {30 size, 31 file}: " + record.chunk);
        }
        // One layout holds for every sound record of the game: the size of the
        // file, then the file itself from the ninth byte of the field on.
        if (data->offset() - payload->offset() != soundField::kDataOffset) {
            return Error("audio data of " + record.chunk + " starts at byte " +
                         std::to_string(data->offset() - payload->offset()) + " of the payload, not " +
                         std::to_string(soundField::kDataOffset));
        }
        const i32 declared = container::readI32(bytes, *size);
        if (declared < 0 || static_cast<u64>(declared) != data->size()) {
            return Error("audio data of " + record.chunk + " is " + std::to_string(data->size()) +
                         " bytes, the record declares " + std::to_string(declared));
        }
        sound.data = bytes.subspan(static_cast<size_t>(data->offset()), static_cast<size_t>(data->size()));
        sound.container = containerOf(sound.data);
    } catch (const ReadError& error) {
        return Error("sound effect record " + record.chunk + " is malformed: " + error.what());
    }
    return sound;
}

Result<std::vector<SoundEffect>> listVoicePack(const container::Pack& pack)
{
    std::vector<SoundEffect> lines;
    for (const container::AssetRecord& record : pack.assetRecords()) {
        if (record.record.flag != recordClass::kSoundEffect) {
            continue;
        }
        Result<SoundEffect> sound = soundEffectData(pack, record);
        if (!sound) {
            return sound.error();
        }
        lines.push_back(std::move(*sound));
    }
    if (lines.empty()) {
        return Error("no sound records in " + pack.path().filename().string());
    }
    return lines;
}

} // namespace th::audio
