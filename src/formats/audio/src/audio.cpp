#include <th/audio/audio.hpp>
#include <th/core/byte_reader.hpp>

#include <cstring>

namespace th::audio {

namespace {

const Error kNotImplemented("audio decoding is not implemented yet (see the plan: Phase 7)");

} // namespace

Result<AudioInfo> probe(ByteSpan data, const std::string& name)
{
    AudioInfo info;
    info.name = name;
    info.byteSize = data.size();
    if (data.size() >= 12 && std::memcmp(data.data(), "RIFF", 4) == 0 && std::memcmp(data.data() + 8, "WAVE", 4) == 0) {
        info.container = "wav";
        try {
            ByteReader r(data, 12);
            while (r.remaining() >= 8) {
                const std::string chunk = r.fixedString(4);
                const u32 size = r.u32v();
                if (chunk == "fmt ") {
                    r.u16v(); // format tag
                    info.channels = r.u16v();
                    info.sampleRate = r.u32v();
                    r.u32v(); // byte rate
                    r.u16v(); // block align
                    info.bitsPerSample = r.u16v();
                    break;
                }
                r.skip(size + (size & 1));
            }
        } catch (const ReadError&) {
            // header only partially readable: still report the container
        }
        return info;
    }
    if (data.size() >= 3 &&
        (std::memcmp(data.data(), "ID3", 3) == 0 || (data[0] == 0xFF && (data[1] & 0xE0) == 0xE0))) {
        info.container = "mp3";
        return info;
    }
    info.container = "raw";
    return info;
}

Result<AudioClip> decodeWav(ByteSpan data, const std::string& name)
{
    (void)data;
    (void)name;
    return kNotImplemented;
}

Result<AudioClip> decodeMp3(ByteSpan data, const std::string& name)
{
    (void)data;
    (void)name;
    return kNotImplemented;
}

Result<Bytes> soundEffectData(const container::Pack& pack, const container::AssetRecord& record)
{
    (void)pack;
    return Error("sound effect records are not decoded yet: " + record.name + " (see the plan: Phase 7)");
}

Result<std::vector<VoiceEntry>> listVoicePack(const container::Pack& pack)
{
    (void)pack;
    return Error("voice packs are not decoded yet (see the plan: Phase 7)");
}

} // namespace th::audio
