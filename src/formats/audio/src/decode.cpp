#include "codecs.hpp"

#include <th/core/byte_reader.hpp>

#include <dr_wav.h>
#include <minimp3/minimp3_ex.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string>

namespace th::audio {

namespace {

/// The first loop of the "smpl" chunk: seven u32 of sampler settings, the
/// loop count, the size of the sampler specific data, then six u32 per loop
/// (cue point, type, first sample, last sample, fraction, play count). Read
/// here rather than by the metadata parser of the wave reader, which reads
/// past the buffer on some broken chunks; no file of the game has more than
/// one loop.
std::optional<AudioLoop> samplerLoop(ByteSpan data)
{
    try {
        ByteReader r(data, 12);
        while (r.remaining() >= 8) {
            const std::string chunk = r.fixedString(4);
            const u32 size = r.u32v();
            if (size > r.remaining()) {
                return std::nullopt;
            }
            if (chunk == "smpl") {
                ByteReader body = r.subReader(Span{r.tell(), r.tell() + size});
                body.skip(7 * 4);
                const u32 loops = body.u32v();
                body.skip(4);
                if (loops == 0) {
                    return std::nullopt;
                }
                body.skip(2 * 4);
                const u32 first = body.u32v();
                const u32 last = body.u32v();
                return AudioLoop{first, last};
            }
            r.seek(std::min<u64>(r.size(), r.tell() + size + (size & 1)));
        }
    } catch (const ReadError&) {
        // a chunk cut short holds no loop
    }
    return std::nullopt;
}

} // namespace

Result<AudioClip> decodeWav(ByteSpan data, const std::string& name)
{
    drwav wav;
    if (drwav_init_memory(&wav, data.data(), data.size(), nullptr) == DRWAV_FALSE) {
        return Error("not a readable wave file: " + named(name));
    }
    const std::unique_ptr<drwav, void (*)(drwav*)> closing(&wav, [](drwav* handle) { drwav_uninit(handle); });

    AudioClip clip;
    clip.name = name;
    clip.sampleRate = wav.sampleRate;
    clip.channels = wav.channels;
    clip.codec = codecOfWave(wav.translatedFormatTag, wav.bitsPerSample);
    if (clip.codec == Codec::Unknown) {
        return Error("wave format " + std::to_string(wav.translatedFormatTag) + " at " +
                     std::to_string(wav.bitsPerSample) + " bits is not decoded: " + named(name));
    }
    if (clip.channels == 0 || clip.sampleRate == 0) {
        return Error("wave file without channels or sample rate: " + named(name));
    }

    // The frame count comes from the header; a sample takes at least four
    // bits, so more frames than that cannot be in the bytes there are.
    const drwav_uint64 wanted = std::min<drwav_uint64>(wav.totalPCMFrameCount, data.size() * 2 / clip.channels);
    clip.samples.resize(static_cast<size_t>(wanted) * clip.channels);
    const drwav_uint64 frames = drwav_read_pcm_frames_s16(&wav, wanted, clip.samples.data());
    if (frames == 0) {
        return Error("wave file decoded to no samples: " + named(name));
    }
    clip.samples.resize(static_cast<size_t>(frames) * clip.channels);

    clip.loop = samplerLoop(data);
    return clip;
}

Result<AudioClip> decodeMp3(ByteSpan data, const std::string& name)
{
    mp3dec_t decoder;
    mp3dec_file_info_t decoded;
    std::memset(&decoded, 0, sizeof(decoded));
    const int status = mp3dec_load_buf(&decoder, data.data(), data.size(), &decoded, nullptr, nullptr);
    const std::unique_ptr<mp3d_sample_t, void (*)(void*)> owned(decoded.buffer, std::free);
    if (status != 0) {
        return Error("mp3 stream cannot be decoded (" + std::to_string(status) + "): " + named(name));
    }
    if (decoded.samples == 0 || decoded.channels <= 0 || decoded.hz <= 0) {
        return Error("mp3 stream holds no frames: " + named(name));
    }

    AudioClip clip;
    clip.name = name;
    clip.codec = Codec::Mp3;
    clip.sampleRate = static_cast<u32>(decoded.hz);
    clip.channels = static_cast<u16>(decoded.channels);
    clip.samples.assign(decoded.buffer, decoded.buffer + decoded.samples);
    return clip;
}

} // namespace th::audio
