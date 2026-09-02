#include "codecs.hpp"

#include <dr_wav.h>
#include <minimp3/minimp3_ex.h>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace th::audio {

Result<AudioClip> decodeWav(ByteSpan data, const std::string& name)
{
    drwav wav;
    if (drwav_init_memory_with_metadata(&wav, data.data(), data.size(), 0, nullptr) == DRWAV_FALSE) {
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

    clip.samples.resize(static_cast<size_t>(wav.totalPCMFrameCount) * clip.channels);
    const drwav_uint64 frames = drwav_read_pcm_frames_s16(&wav, wav.totalPCMFrameCount, clip.samples.data());
    if (frames == 0) {
        return Error("wave file decoded to no samples: " + named(name));
    }
    clip.samples.resize(static_cast<size_t>(frames) * clip.channels);

    // The loop points sit in the standard sampler chunk; no file of the game
    // carries more than one loop.
    for (drwav_uint32 i = 0; i < wav.metadataCount; ++i) {
        const drwav_metadata& item = wav.pMetadata[i];
        if (item.type != drwav_metadata_type_smpl || item.data.smpl.sampleLoopCount == 0 ||
            item.data.smpl.pLoops == nullptr) {
            continue;
        }
        clip.loop = AudioLoop{item.data.smpl.pLoops[0].firstSampleOffset, item.data.smpl.pLoops[0].lastSampleOffset};
        break;
    }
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
