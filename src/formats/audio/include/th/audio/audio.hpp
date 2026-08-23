#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <string>
#include <vector>

namespace th::audio {

/// Record class of sound effects in the main asset list (SFX).
namespace recordClass {
inline constexpr std::array<u8, 4> kSoundEffect{0, 0, 161, 0};
}

/// Decoded PCM audio, interleaved 16 bit samples.
struct AudioClip
{
    std::string name;
    u32 sampleRate = 0;
    u16 channels = 0;
    std::vector<i16> samples;

    [[nodiscard]] double durationSeconds() const
    {
        return sampleRate && channels ? static_cast<double>(samples.size()) / channels / sampleRate : 0.0;
    }
};

/// Description of an audio blob without decoding it.
struct AudioInfo
{
    std::string name;
    std::string container; // "wav", "mp3", "raw"
    u32 sampleRate = 0;
    u16 channels = 0;
    u16 bitsPerSample = 0;
    u64 byteSize = 0;
};

[[nodiscard]] Result<AudioInfo> probe(ByteSpan data, const std::string& name = {});
[[nodiscard]] Result<AudioClip> decodeWav(ByteSpan data, const std::string& name = {});
[[nodiscard]] Result<AudioClip> decodeMp3(ByteSpan data, const std::string& name = {});

/// Extracts the audio blob of a sound effect record (RIFF/WAVE as stored).
[[nodiscard]] Result<Bytes> soundEffectData(const container::Pack& pack, const container::AssetRecord& record);

/// Minion voice packs (.pvp): RIFF/WAVE files prefixed by their names.
struct VoiceEntry
{
    std::string name;
    Span data;
};
[[nodiscard]] Result<std::vector<VoiceEntry>> listVoicePack(const container::Pack& pack);

} // namespace th::audio
