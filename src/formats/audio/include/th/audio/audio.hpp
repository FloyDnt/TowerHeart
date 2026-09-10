#pragma once

#include <th/container/pack.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace th::audio {

/// Record class of sound effects in the main asset list (SFX).
namespace recordClass {
inline constexpr std::array<u8, 4> kSoundEffect{0, 0, 161, 0};
}

/// Fields of a sound effect record: 20 and 21 are shared with every record
/// class, 100/101/104 belong to this one alone, 19 closes the field list and
/// 1 carries the audio file; 30 and 31 live inside field 1.
namespace soundField {
inline constexpr u32 kPayload = 1;
inline constexpr u32 kMarker = 19;
inline constexpr u32 kChunk = 20;
inline constexpr u32 kName = 21;
inline constexpr u32 kSourceName = 100;
inline constexpr u32 kFormat = 101;
inline constexpr u32 kExtra = 104;
inline constexpr u32 kPayloadSize = 30;
inline constexpr u32 kPayloadData = 31;
/// The audio file starts here in field 1: one type byte and two (id, offset)
/// pairs of the payload list, then the four size bytes of field 30.
inline constexpr u64 kDataOffset = 9;
} // namespace soundField

/// Container an audio blob is wrapped in, told by its first bytes.
enum class Container
{
    Unknown,
    Wave,
    Mp3
};

/// Codec of the samples. A wave file names it in the "fmt " chunk; the game
/// ships only these two tags, next to plain MP3 streams.
enum class Codec
{
    Unknown,
    Pcm16,     // "fmt " tag 1, 16 bits per sample
    ImaAdpcm4, // "fmt " tag 17, 4 bits per sample
    Mp3
};

[[nodiscard]] const char* containerName(Container value);
[[nodiscard]] const char* codecName(Codec value);

/// Container of a blob by its magic: "RIFF"/"WAVE", "ID3" or a frame sync.
[[nodiscard]] Container containerOf(ByteSpan data);

/// Loop of a wave file in frames, as the standard "smpl" chunk stores it.
struct AudioLoop
{
    u64 start = 0;
    u64 end = 0;
};

/// Decoded PCM audio, interleaved 16 bit samples.
struct AudioClip
{
    std::string name;
    Codec codec = Codec::Unknown;
    u32 sampleRate = 0;
    u16 channels = 0;
    std::vector<i16> samples;
    std::optional<AudioLoop> loop; // only wave files carry loop points

    [[nodiscard]] u64 frameCount() const { return channels ? samples.size() / channels : 0; }

    [[nodiscard]] double durationSeconds() const
    {
        return sampleRate && channels ? static_cast<double>(frameCount()) / sampleRate : 0.0;
    }
};

/// Description of an audio blob without decoding it.
struct AudioInfo
{
    std::string name;
    Container container = Container::Unknown;
    Codec codec = Codec::Unknown;
    u16 formatTag = 0; // "fmt " tag as stored, 0 for anything but a wave file
    u32 sampleRate = 0;
    u16 channels = 0;
    u16 bitsPerSample = 0;
    u16 blockAlign = 0;
    u64 byteSize = 0;
    bool hasLoop = false; // a "smpl" chunk is present
};

[[nodiscard]] Result<AudioInfo> probe(ByteSpan data, const std::string& name = {});

[[nodiscard]] Result<AudioClip> decodeWav(ByteSpan data, const std::string& name = {});
[[nodiscard]] Result<AudioClip> decodeMp3(ByteSpan data, const std::string& name = {});

/// Decodes by the container the blob names itself.
[[nodiscard]] Result<AudioClip> decode(ByteSpan data, const std::string& name = {});

/// One clip as a RIFF/WAVE file in memory: 16 bit PCM, and a "smpl" chunk
/// carrying the loop when the clip has one, so that a decoded export keeps the
/// only piece of metadata the game files hold. Written here rather than by the
/// reader's library, which only reads. Needs channels, a sample rate and a
/// whole number of frames.
[[nodiscard]] Result<Bytes> encodeWav(const AudioClip& clip);

/// A sound effect record taken apart. `data` views the pack buffer and stays
/// valid as long as the pack is alive.
struct SoundEffect
{
    std::string chunk;      // field 20
    std::string name;       // field 21
    std::string sourceName; // field 100, the file the sound was imported from
    std::optional<i32> format;
    std::optional<i32> extra;
    Container container = Container::Unknown;
    ByteSpan data;
};

/// Reads a sound effect record: the fields around the payload and the audio
/// file stored in field 1 (field 31 of its payload list).
[[nodiscard]] Result<SoundEffect> soundEffectData(const container::Pack& pack, const container::AssetRecord& record);

/// Voice lines of a minion voice pack (.pvp): sound effect records like the
/// ones of any other pack, one per line.
[[nodiscard]] Result<std::vector<SoundEffect>> listVoicePack(const container::Pack& pack);

} // namespace th::audio
